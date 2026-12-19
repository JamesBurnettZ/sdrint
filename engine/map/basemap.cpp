// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "map/basemap.h"

#include "map/coords.h"

#include <QFile>
#include <QtEndian>
#include <cstring>

namespace sdrint::map {

namespace {

class Reader {
public:
    explicit Reader(const QByteArray& d) : m_p(reinterpret_cast<const uint8_t*>(d.constData())), m_end(m_p + d.size()) {}
    bool ok() const { return m_ok; }
    uint8_t u8()
    {
        if (!need(1))
            return 0;
        return *m_p++;
    }
    quint32 u32()
    {
        if (!need(4))
            return 0;
        const quint32 v = qFromLittleEndian<quint32>(m_p);
        m_p += 4;
        return v;
    }
    float f32()
    {
        const quint32 b = u32();
        float f;
        std::memcpy(&f, &b, 4);
        return f;
    }
    QString str()
    {
        const int n = u8();
        if (!need(size_t(n)))
            return {};
        const QString s = QString::fromUtf8(reinterpret_cast<const char*>(m_p), n);
        m_p += n;
        return s;
    }
    qint64 varint()
    {
        quint64 z = 0;
        int shift = 0;
        for (;;) {
            if (!need(1) || shift > 63)
                return 0;
            const uint8_t b = *m_p++;
            z |= quint64(b & 0x7F) << shift;
            if (!(b & 0x80))
                break;
            shift += 7;
        }
        return qint64(z >> 1) ^ -qint64(z & 1);
    }
    bool skip(size_t n)
    {
        if (!need(n))
            return false;
        m_p += n;
        return true;
    }
    size_t left() const { return size_t(m_end - m_p); }

private:
    bool need(size_t n)
    {
        if (!m_ok || size_t(m_end - m_p) < n) {
            m_ok = false;
            return false;
        }
        return true;
    }
    const uint8_t* m_p;
    const uint8_t* m_end;
    bool m_ok = true;
};

} // namespace

bool BaseMap::load(const QByteArray& data, QString* error)
{
    m_layers.clear();
    auto fail = [&](const QString& why) {
        m_layers.clear();
        if (error)
            *error = why;
        return false;
    };
    if (data.size() < 12 || !data.startsWith("SDRMAP03"))
        return fail(QStringLiteral("not an SDRInt map file"));
    Reader r(data);
    r.skip(8);
    const quint32 layerCount = r.u32();
    if (layerCount > 64)
        return fail(QStringLiteral("bad layer count"));
    for (quint32 li = 0; li < layerCount && r.ok(); ++li) {
        MapLayer layer;
        layer.kind = MapLayer::Kind(r.u8());
        layer.name = r.str();
        const quint32 nf = r.u32();
        if (size_t(nf) > r.left())
            return fail(QStringLiteral("bad feature count"));
        layer.features.reserve(qsizetype(nf));
        for (quint32 fi = 0; fi < nf && r.ok(); ++fi) {
            MapFeature f;
            if (layer.kind == MapLayer::Point) {   // compact point: class, label, lon, lat
                f.minZoom = r.u8() / 10.0;
                f.label = r.str();
                const double lon = double(r.varint()) * 1e-4;
                const double lat = double(r.varint()) * 1e-4;
                f.point = QPointF(lon, mercatorY(lat));
                f.bounds = QRectF(f.point, QSizeF(0, 0));
                layer.features.append(f);
                continue;
            }
            f.minZoom = r.u8() / 10.0;
            f.label = r.str();
            r.f32(); r.f32(); r.f32(); r.f32();   // lon/lat bounds (recomputed below, projected)
            const quint32 np = r.u32();
            if (size_t(np) > r.left())
                return fail(QStringLiteral("bad part count"));
            double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
            for (quint32 pi = 0; pi < np && r.ok(); ++pi) {
                const quint32 n = r.u32();
                if (size_t(n) > r.left())
                    return fail(QStringLiteral("bad point count"));
                QPolygonF poly;
                poly.reserve(qsizetype(n));
                qint64 x = 0, y = 0;
                for (quint32 k = 0; k < n && r.ok(); ++k) {
                    x += r.varint();
                    y += r.varint();
                    const double lon = double(x) * 1e-4;
                    const double my = mercatorY(double(y) * 1e-4);
                    poly.append(QPointF(lon, my));
                    x0 = std::min(x0, lon);
                    x1 = std::max(x1, lon);
                    y0 = std::min(y0, my);
                    y1 = std::max(y1, my);
                }
                f.parts.append(poly);
            }
            f.bounds = QRectF(QPointF(x0, y0), QPointF(x1, y1));
            layer.features.append(f);
        }
        m_layers.append(layer);
    }
    if (!r.ok())
        return fail(QStringLiteral("truncated map file"));
    return true;
}

const MapLayer* BaseMap::layer(const QString& name) const
{
    for (const MapLayer& l : m_layers)
        if (l.name == name)
            return &l;
    return nullptr;
}

const BaseMap& BaseMap::builtin()
{
    static const BaseMap map = [] {
        BaseMap m;
        QFile f(QStringLiteral(":/map/basemap.bin"));
        if (f.open(QIODevice::ReadOnly))
            m.load(f.readAll());
        return m;
    }();
    return map;
}

} // namespace sdrint::map
