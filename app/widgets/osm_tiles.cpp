// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "widgets/osm_tiles.h"

#include "core/app_paths.h"
#include "core/version.h"

#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace sdrint::ui {

namespace {

quint64 keyOf(int z, int x, int y) { return quint64(z) << 56 | quint64(x) << 28 | quint64(y); }

// Keeps every tile for at least a week, whatever the server says.
class TileDiskCache : public QNetworkDiskCache {
public:
    using QNetworkDiskCache::QNetworkDiskCache;
    QIODevice* prepare(const QNetworkCacheMetaData& meta) override
    {
        QNetworkCacheMetaData m = meta;
        m.setSaveToDisk(true);
        const QDateTime week = QDateTime::currentDateTimeUtc().addDays(7);
        if (m.expirationDate() < week)
            m.setExpirationDate(week);
        return QNetworkDiskCache::prepare(m);
    }
};

} // namespace

OsmTiles::OsmTiles(QObject* parent) : QObject(parent), m_net(new QNetworkAccessManager(this)), m_tiles(400)
{
    auto* disk = new TileDiskCache(this);
    disk->setCacheDirectory(AppPaths::dataDir() + QStringLiteral("/map-tiles"));
    disk->setMaximumCacheSize(200LL * 1024 * 1024);
    m_net->setCache(disk);
    m_net->setTransferTimeout(15000);
}

const QPixmap* OsmTiles::cached(quint64 key) { return m_tiles.object(key); }

void OsmTiles::request(int z, int x, int y)
{
    const quint64 key = keyOf(z, x, y);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_pending.contains(key) || m_pending.size() >= 24 || m_failed.value(key, 0) > now)
        return;
    QNetworkRequest r(QUrl(QStringLiteral("https://tile.openstreetmap.org/%1/%2/%3.png").arg(z).arg(x).arg(y)));
    r.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("sdrint/%1 (desktop radio receiver)").arg(QString::fromLatin1(appVersion())));
    r.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferCache);
    m_pending.insert(key);
    QNetworkReply* reply = m_net->get(r);
    connect(reply, &QNetworkReply::finished, this, [this, reply, key] {
        reply->deleteLater();
        m_pending.remove(key);
        auto* pm = new QPixmap;
        if (reply->error() == QNetworkReply::NoError && pm->loadFromData(reply->readAll())) {
            m_failed.remove(key);
            m_tiles.insert(key, pm);
            emit loaded();
            return;
        }
        delete pm;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        m_failed.insert(key, now + 30000);
        if (m_failed.size() > 5000)
            m_failed.clear();
        if (now - m_lastWarned > 60000) {
            m_lastWarned = now;
            emit unreachable();
        }
    });
}

void OsmTiles::draw(QPainter& p, const QRectF& view, double cx, double cy, double zoom, bool fetch, double dim)
{
    const int z = std::clamp(int(std::lround(zoom)), 0, kMaxZ);
    const int n = 1 << z;
    const double size = 256.0 * std::pow(2.0, zoom - z);   // of one tile on screen
    const double x0 = cx * n - view.width() / 2 / size, y0 = cy * n - view.height() / 2 / size;
    const int xa = int(std::floor(x0)), xb = int(std::floor(x0 + view.width() / size));
    const int ya = std::max(0, int(std::floor(y0))), yb = std::min(n - 1, int(std::floor(y0 + view.height() / size)));
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, std::abs(size - 256) > 0.01);
    struct Want {
        double d;
        int x, y;
    };
    std::vector<Want> missing;
    for (int y = ya; y <= yb; ++y) {
        for (int x = xa; x <= xb; ++x) {
            const int wx = ((x % n) + n) % n;   // round the world
            const double l = std::round(view.left() + (x - x0) * size), t = std::round(view.top() + (y - y0) * size);
            const QRectF to(l, t, std::round(view.left() + (x + 1 - x0) * size) - l, std::round(view.top() + (y + 1 - y0) * size) - t);
            bool drawn = false;
            if (const QPixmap* pm = cached(keyOf(z, wx, y))) {
                p.drawPixmap(to, *pm, QRectF(pm->rect()));
                drawn = true;
            } else {
                missing.push_back({std::hypot(x + 0.5 - cx * n, y + 0.5 - cy * n), wx, y});
                // meanwhile, a part of a coarser one
                for (int up = 1; up <= 5 && up <= z && !drawn; ++up) {
                    if (const QPixmap* pm = cached(keyOf(z - up, wx >> up, y >> up))) {
                        const double part = 256.0 / (1 << up);
                        p.drawPixmap(to, *pm, QRectF((wx & ((1 << up) - 1)) * part, (y & ((1 << up) - 1)) * part, part, part));
                        drawn = true;
                    }
                }
            }
            if (drawn && dim > 0)
                p.fillRect(to, QColor(0, 0, 0, int(dim * 255)));
        }
    }
    p.restore();
    if (!fetch)
        return;
    // from the middle outwards
    std::sort(missing.begin(), missing.end(), [](const Want& a, const Want& b) { return a.d < b.d; });
    for (const Want& w : missing)
        request(z, w.x, w.y);
}

} // namespace sdrint::ui
