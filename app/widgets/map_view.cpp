// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "widgets/map_view.h"

#include "app_context.h"
#include "core/app_paths.h"
#include "helpers.h"
#include "map/basemap.h"
#include "map/coords.h"
#include "map/geometry.h"
#include "services/airports.h"
#include "theme.h"
#include "widgets/osm_tiles.h"

#include <QApplication>
#include <QCache>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFrame>
#include <QGestureEvent>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QMutex>
#include <QPinchGesture>
#include <QScreen>
#include <QSet>
#include <QThread>
#include <QThreadPool>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <array>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace sdrint::ui {

namespace {

constexpr double kMinZoom = 2;
constexpr double kMaxZoom = 14;         // of the built-in map
constexpr double kMaxZoomOnline = 18;
constexpr int kMaxTileZ = 11;
constexpr double kExtent = 4096;   // tile units
constexpr double kPi = 3.14159265358979323846;

double mercY(double lat) { return map::mercatorY(lat); }
double latOf(double y) { return map::latitudeFromMercatorY(y); }

// ------------------------------------------------------------------ tiles
// Base map geometry of one tile, clipped (with a small buffer) and simplified
// for its zoom, in tile units (0..4096). Independent of the theme. Tiles are
// built on worker threads (TileStore) and drawn on worker threads (the base
// map image of each view), so a tile is immutable once built, except for the
// combined paths, which are made on demand under a lock.
struct TileLayer {
    int kind = 0;
    std::vector<float> minZoom;           // per feature, ascending
    std::vector<QPainterPath> paths;      // per feature
    mutable std::mutex lock;
    mutable std::unordered_map<size_t, QPainterPath> prefix;   // first n features combined
    QPainterPath upTo(double zoom, bool area) const
    {
        const size_t n = size_t(std::upper_bound(minZoom.begin(), minZoom.end(), float(zoom)) - minZoom.begin());
        std::lock_guard<std::mutex> guard(lock);
        auto it = prefix.find(n);
        if (it != prefix.end())
            return it->second;
        QPainterPath all;
        if (area)
            all.setFillRule(Qt::OddEvenFill);
        for (size_t i = 0; i < n; ++i)
            all.addPath(paths[i]);
        return prefix.emplace(n, std::move(all)).first->second;
    }
};

struct TilePoint {
    float minZoom;
    QString label;
    double x, y;   // projected
};

struct Tile {
    int z = 0, x = 0, y = 0;
    std::unordered_map<QString, TileLayer> layers;
    QHash<QString, std::vector<TilePoint>> points;
};
using TilePtr = std::shared_ptr<const Tile>;

quint64 tileKey(int z, int x, int y) { return (quint64(z) << 48) | (quint64(x) << 24) | quint64(y); }

Tile* buildTile(int z, int tx, int ty)
{
    const map::BaseMap& bm = map::BaseMap::builtin();
    auto* t = new Tile;
    t->z = z;
    t->x = tx;
    t->y = ty;
    const double size = 360.0 / double(1 << z);
    const double x0 = -180.0 + tx * size;
    const double yTop = 180.0 - ty * size;
    const double sc = kExtent / size;
    const double buf = 64;
    const double tol = 6;
    const double padDeg = buf / sc;
    const QRectF bounds(x0 - padDeg, yTop - size - padDeg, size + 2 * padDeg, size + 2 * padDeg);
    for (const map::MapLayer& layer : bm.layers()) {
        if (layer.kind == map::MapLayer::Point) {
            std::vector<TilePoint>& pts = t->points[layer.name];
            for (const map::MapFeature& f : layer.features) {
                if (f.minZoom > z + 1.0)
                    continue;
                const double px = (f.point.x() - x0) * sc, py = (yTop - f.point.y()) * sc;
                if (px < 0 || px >= kExtent || py < 0 || py >= kExtent)
                    continue;
                pts.push_back({float(f.minZoom), f.label, f.point.x(), f.point.y()});
            }
            std::sort(pts.begin(), pts.end(), [](const TilePoint& a, const TilePoint& b) { return a.minZoom < b.minZoom; });
            continue;
        }
        const bool area = layer.kind == map::MapLayer::Area;
        std::vector<std::pair<float, QPainterPath>> feats;
        for (const map::MapFeature& f : layer.features) {
            if (f.minZoom > z + 1.0)
                continue;
            const QRectF fb = f.bounds.normalized().adjusted(-1e-9, -1e-9, 1e-9, 1e-9);
            if (!fb.intersects(bounds))
                continue;
            QPainterPath path;
            for (const QPolygonF& part : f.parts) {
                std::vector<map::GPoint> pts;
                pts.reserve(size_t(part.size()));
                for (const QPointF& q : part)
                    pts.push_back({(q.x() - x0) * sc, (yTop - q.y()) * sc});
                std::vector<std::vector<map::GPoint>> pieces;
                if (area) {
                    auto r = map::clipRing(pts, -buf, -buf, kExtent + buf, kExtent + buf);
                    if (r.size() >= 3) {
                        r.push_back(r.front());
                        pieces.push_back(std::move(r));
                    }
                } else {
                    pieces = map::clipLine(pts, -buf, -buf, kExtent + buf, kExtent + buf);
                }
                for (const auto& piece : pieces) {
                    const std::vector<int> keep = map::simplify(piece, tol, area);
                    if (keep.size() < (area ? 4u : 2u))
                        continue;
                    bool first = true;
                    for (int i : keep) {
                        const QPointF pt(piece[size_t(i)].x, piece[size_t(i)].y);
                        if (first)
                            path.moveTo(pt);
                        else
                            path.lineTo(pt);
                        first = false;
                    }
                    if (area)
                        path.closeSubpath();
                }
            }
            if (!path.isEmpty())
                feats.emplace_back(float(f.minZoom), std::move(path));
        }
        if (feats.empty())
            continue;
        std::stable_sort(feats.begin(), feats.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        TileLayer& tl = t->layers[layer.name];
        tl.kind = int(layer.kind);
        for (auto& [mz, path] : feats) {
            tl.minZoom.push_back(mz);
            tl.paths.push_back(std::move(path));
        }
    }
    return t;
}

int tileCost(const Tile* t)
{
    int n = 1;
    for (const auto& [name, l] : t->layers)
        for (const QPainterPath& p : l.paths)
            n += p.elementCount();
    return n / 64 + 1;
}

// The tiles of every map view: a cache (GUI thread) and worker threads that
// build the missing ones, nearest to the centre of the view first.
class TileStore : public QObject {
public:
    static TileStore* instance()
    {
        static TileStore* store = new TileStore;   // parented to the application
        return store;
    }

    TilePtr get(quint64 key)
    {
        auto* ref = m_cache.object(key);
        return ref ? *ref : TilePtr();
    }

    // Puts these tiles (best first) at the head of the queue.
    void request(const std::vector<std::array<int, 3>>& tiles)
    {
        QMutexLocker locker(&m_mutex);
        std::deque<std::array<int, 3>> queue;
        QSet<quint64> queued;
        for (const auto& t : tiles) {
            const quint64 key = tileKey(t[0], t[1], t[2]);
            if (m_building.contains(key) || queued.contains(key) || m_cache.contains(key))
                continue;
            queued.insert(key);
            queue.push_back(t);
        }
        for (const auto& t : m_queue)   // older requests after, a limited number
            if (queue.size() < 256 && !queued.contains(tileKey(t[0], t[1], t[2]))) {
                queued.insert(tileKey(t[0], t[1], t[2]));
                queue.push_back(t);
            }
        m_queue.swap(queue);
        while (m_workers < m_pool.maxThreadCount() && !m_queue.empty()) {
            ++m_workers;
            m_pool.start([this] { work(); });
        }
    }

    // fn runs (GUI thread) when built tiles have arrived
    void onArrived(QObject* receiver, std::function<void()> fn)
    {
        m_listeners.append({receiver, std::move(fn)});
        connect(receiver, &QObject::destroyed, this, [this](QObject* o) {
            m_listeners.erase(std::remove_if(m_listeners.begin(), m_listeners.end(),
                                             [o](const auto& l) { return l.first == o; }),
                              m_listeners.end());
        });
    }

private:
    TileStore() : QObject(qApp), m_cache(60000)
    {
        m_pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() - 1, 1, 4));
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
            {
                QMutexLocker locker(&m_mutex);
                m_queue.clear();
            }
            m_pool.waitForDone();
        });
    }

    void work()
    {
        for (;;) {
            std::array<int, 3> t;
            {
                QMutexLocker locker(&m_mutex);
                if (m_queue.empty()) {
                    --m_workers;
                    return;
                }
                t = m_queue.front();
                m_queue.pop_front();
                m_building.insert(tileKey(t[0], t[1], t[2]));
            }
            Tile* tile = buildTile(t[0], t[1], t[2]);
            QMetaObject::invokeMethod(this, [this, tile] { arrived(tile); }, Qt::QueuedConnection);
        }
    }

    void arrived(Tile* tile)
    {
        const quint64 key = tileKey(tile->z, tile->x, tile->y);
        {
            QMutexLocker locker(&m_mutex);
            m_building.remove(key);
        }
        const int cost = tileCost(tile);
        m_cache.insert(key, new TilePtr(tile), cost);
        if (!m_notify) {   // one notification for the tiles arriving together
            m_notify = true;
            QTimer::singleShot(30, this, [this] {
                m_notify = false;
                const auto listeners = m_listeners;
                for (const auto& l : listeners)
                    l.second();
            });
        }
    }

    QCache<quint64, TilePtr> m_cache;   // GUI thread
    QThreadPool m_pool;
    QMutex m_mutex;
    std::deque<std::array<int, 3>> m_queue;   // z, x, y
    QSet<quint64> m_building;
    int m_workers = 0;
    bool m_notify = false;
    QList<std::pair<QObject*, std::function<void()>>> m_listeners;
};

// Which tiles cover a view, nearest the centre first; missing tiles are
// requested and stood in for by the nearest ancestor already built.
struct TileSet {
    std::vector<TilePtr> tiles;
    bool missing = false;
};

int tileZoomFor(double zoom) { return std::clamp(int(std::floor(zoom + 0.3)), 0, kMaxTileZ); }

TileSet tilesFor(double cx, double cy, double zoom, double w, double h)
{
    const double s = 256.0 * std::pow(2.0, zoom) / 360.0;
    const int tz = tileZoomFor(zoom);
    const double size = 360.0 / double(1 << tz);
    const double xa = cx - w / 2 / s, xb = cx + w / 2 / s;
    const double ya = cy + h / 2 / s, yb = cy - h / 2 / s;
    const int n = 1 << tz;
    const int tx0 = std::max(0, int(std::floor((xa + 180) / size))), tx1 = std::min(n - 1, int(std::floor((xb + 180) / size)));
    const int ty0 = std::max(0, int(std::floor((180 - ya) / size))), ty1 = std::min(n - 1, int(std::floor((180 - yb) / size)));
    const double ctx = (cx + 180) / size - 0.5, cty = (180 - cy) / size - 0.5;

    TileStore* store = TileStore::instance();
    TileSet out;
    std::vector<std::array<int, 3>> want;
    QSet<const Tile*> seen;
    for (int ty = ty0; ty <= ty1; ++ty) {
        for (int tx = tx0; tx <= tx1; ++tx) {
            TilePtr tile = store->get(tileKey(tz, tx, ty));
            if (!tile) {
                out.missing = true;
                want.push_back({tz, tx, ty});
                for (int z = tz - 1, x = tx >> 1, y = ty >> 1; z >= 0 && !tile; --z, x >>= 1, y >>= 1)
                    tile = store->get(tileKey(z, x, y));
            }
            if (tile && !seen.contains(tile.get())) {
                seen.insert(tile.get());
                out.tiles.push_back(std::move(tile));
            }
        }
    }
    if (!want.empty()) {
        std::sort(want.begin(), want.end(), [&](const auto& a, const auto& b) {
            return std::hypot(a[1] - ctx, a[2] - cty) < std::hypot(b[1] - ctx, b[2] - cty);
        });
        store->request(want);
    }
    return out;
}

// What the base map image depends on besides the view.
struct BaseStyle {
    QColor water, land, lake, lakeEdge, state, border, road, usRoute, majorRoad, halo;
    bool states = true, roads = true;
    bool operator==(const BaseStyle& o) const
    {
        return water == o.water && land == o.land && lake == o.lake && lakeEdge == o.lakeEdge && state == o.state
               && border == o.border && road == o.road && usRoute == o.usRoute && majorRoad == o.majorRoad
               && halo == o.halo && states == o.states && roads == o.roads;
    }
    bool operator!=(const BaseStyle& o) const { return !(*this == o); }
};

// Draws land, lakes, borders and roads of a view (centre cx/cy, zoom) into
// an image of w x h logical pixels. Thread-safe (no fonts involved).
QImage renderBase(const std::vector<TilePtr>& tiles, const BaseStyle& st, double cx, double cy, double zoom, int w, int h,
                  qreal dpr)
{
    QImage img(QSize(int(std::ceil(w * dpr)), int(std::ceil(h * dpr))), QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(dpr);
    img.fill(st.water);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    const double s = 256.0 * std::pow(2.0, zoom) / 360.0;
    const double slack = 0.5;
    auto inTiles = [&](const char* layer, bool area, const QBrush& brush, const QPen& pen) {
        const QString name = QString::fromLatin1(layer);
        for (const TilePtr& tile : tiles) {
            auto it = tile->layers.find(name);
            if (it == tile->layers.end())
                continue;
            const QPainterPath path = it->second.upTo(zoom + slack, area);
            if (path.isEmpty())
                continue;
            const double tsize = 360.0 / double(1 << tile->z);
            const double k = tsize * s / kExtent;
            const double ox = (-180.0 + tile->x * tsize - cx) * s + w / 2.0;
            const double oy = (cy - (180.0 - tile->y * tsize)) * s + h / 2.0;
            p.setTransform(QTransform(k, 0, 0, k, ox, oy));
            p.setClipRect(QRectF(0, 0, kExtent, kExtent));
            p.setBrush(brush);
            p.setPen(pen);
            p.drawPath(path);
        }
    };
    auto linePen = [](const QColor& c, double width) {
        QPen pen(c, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        pen.setCosmetic(true);
        return pen;
    };
    inTiles("land", true, st.land, Qt::NoPen);
    inTiles("lakes", true, st.lake, linePen(st.lakeEdge, 0.8));
    if (st.states && zoom >= 3) {
        QPen sp = linePen(st.state, 1);
        sp.setDashPattern({4, 3});
        inTiles("states", false, Qt::NoBrush, sp);
    }
    inTiles("borders", false, Qt::NoBrush, linePen(st.border, 1.3));
    if (st.roads) {
        const double roadW = std::clamp(0.6 + (zoom - 4) * 0.35, 0.8, 3.2);
        if (zoom >= 5)
            inTiles("highways", false, Qt::NoBrush, linePen(st.road, roadW * 0.7));
        if (zoom >= 7)
            inTiles("usroutes", false, Qt::NoBrush, linePen(st.usRoute, roadW * 0.6));
        if (zoom >= 3.5) {
            if (zoom >= 7)
                inTiles("interstates", false, Qt::NoBrush, linePen(st.halo, roadW + 1.6));
            inTiles("interstates", false, Qt::NoBrush, linePen(st.majorRoad, roadW));
        }
    }
    return img;
}

QThreadPool& renderPool()
{
    static QThreadPool* pool = [] {
        auto* tp = new QThreadPool(qApp);
        tp->setMaxThreadCount(2);
        QObject::connect(qApp, &QCoreApplication::aboutToQuit, tp, [tp] { tp->waitForDone(); });
        return tp;
    }();
    return *pool;
}

// ------------------------------------------------------------------ icons
// Map icons on a 20-unit grid centred on the station (size 1 = 20 px).
struct IconShape {
    QPainterPath body, links, detail;
    bool rotates = false;
};

const IconShape& iconShape(const QString& kind)
{
    static QHash<QString, IconShape> cache;
    auto it = cache.find(kind);
    if (it != cache.end())
        return *it;
    IconShape s;
    QPainterPath& p = s.body;
    if (kind == QLatin1String("adsb")) {
        const double pts[][2] = {{0, -9},   {1.6, -3},  {8, 1},     {8, 3},    {1.6, 1},   {1.2, 6},    {3.5, 8},  {3.5, 9.3},
                                 {0, 8.3},  {-3.5, 9.3}, {-3.5, 8}, {-1.2, 6}, {-1.6, 1}, {-8, 3},     {-8, 1},   {-1.6, -3}};
        p.moveTo(pts[0][0], pts[0][1]);
        for (size_t i = 1; i < std::size(pts); ++i)
            p.lineTo(pts[i][0], pts[i][1]);
        p.closeSubpath();
        s.rotates = true;
    } else if (kind == QLatin1String("adsbheli") || kind == QLatin1String("adsbmilheli")) {
        p.addEllipse(QPointF(0, -1.5), 3.4, 5.2);
        p.addRoundedRect(QRectF(-0.9, 2.5, 1.8, 7.5), 0.8, 0.8);
        s.links.moveTo(-7.2, -8.7);
        s.links.lineTo(7.2, 5.7);
        s.links.moveTo(7.2, -8.7);
        s.links.lineTo(-7.2, 5.7);
        s.links.moveTo(-2.6, 9.6);
        s.links.lineTo(2.6, 9.6);
        s.rotates = true;
    } else if (kind == QLatin1String("adsbmil")) {
        const double half[][2] = {{0, -10}, {1.3, -5.5}, {1.6, -1.5}, {8.6, 4.6}, {8.6, 6.4},
                                  {1.8, 5}, {1.6, 6.8},  {4.2, 9.4},  {4.2, 10.4}, {0, 9.4}};
        const size_t n = std::size(half);
        p.moveTo(half[0][0], half[0][1]);
        for (size_t i = 1; i < n; ++i)
            p.lineTo(half[i][0], half[i][1]);
        for (size_t i = n - 2; i >= 1; --i)
            p.lineTo(-half[i][0], half[i][1]);
        p.closeSubpath();
        s.rotates = true;
    } else if (kind == QLatin1String("aprswx")) {
        p.addEllipse(QPointF(-4.6, 1.4), 4.2, 4.2);
        p.addEllipse(QPointF(0.6, -1.6), 5.6, 5.6);
        p.addEllipse(QPointF(5.2, 2), 4.2, 4.2);
        p.addRoundedRect(QRectF(-9, 1.4, 18, 6.6), 3.3, 3.3);
        p = p.simplified();
    } else if (kind == QLatin1String("meshcore")) {
        for (int i = 0; i < 6; ++i) {
            const double a = kPi / 6 + i * kPi / 3;
            const QPointF pt(8.6 * std::cos(a), 8.6 * std::sin(a));
            if (i == 0)
                p.moveTo(pt);
            else
                p.lineTo(pt);
        }
        p.closeSubpath();
        s.detail.addEllipse(QPointF(0, 0), 2.2, 2.2);
        for (int i = 0; i < 3; ++i) {
            const double a = -kPi / 2 + i * 2 * kPi / 3;
            const double c = std::cos(a), sn = std::sin(a);
            QPolygonF poly{QPointF(1.5 * c - 0.6 * sn, 1.5 * sn + 0.6 * c), QPointF(6.2 * c - 0.6 * sn, 6.2 * sn + 0.6 * c),
                           QPointF(6.2 * c + 0.6 * sn, 6.2 * sn - 0.6 * c), QPointF(1.5 * c + 0.6 * sn, 1.5 * sn - 0.6 * c)};
            s.detail.addPolygon(poly);
            s.detail.closeSubpath();
        }
    } else if (kind == QLatin1String("mesh")) {
        const QPointF nodes[] = {{0, -7.5}, {-7, 4.5}, {7, 4.5}, {0, 0.8}};
        const int links[][2] = {{0, 1}, {1, 2}, {2, 0}, {0, 3}, {1, 3}, {2, 3}};
        for (const auto& l : links) {
            s.links.moveTo(nodes[l[0]]);
            s.links.lineTo(nodes[l[1]]);
        }
        for (int i = 0; i < 4; ++i) {
            const double r = i == 3 ? 2.2 : 2.8;
            p.addEllipse(nodes[i], r, r);
        }
    } else {   // aprs: walkie-talkie
        p.addRoundedRect(QRectF(-2.6, -10, 1.9, 6.5), 0.9, 0.9);
        p.addRoundedRect(QRectF(-4.6, -4.5, 9.2, 14), 2, 2);
        p.addRoundedRect(QRectF(1.4, -6.2, 2, 2.2), 0.6, 0.6);
        p = p.simplified();
        s.detail.addRoundedRect(QRectF(-3, -2.6, 6, 3.2), 0.7, 0.7);
        for (double y : {2.6, 4.6, 6.6})
            s.detail.addRoundedRect(QRectF(-2.6, y - 0.45, 5.2, 0.9), 0.45, 0.45);
    }
    return *cache.insert(kind, s);
}

const QColor kIconEdge(0x04, 0x08, 0x0d);

void drawIcon(QPainter& p, const QString& kind, const QPointF& at, const QColor& color, double size,
              std::optional<double> heading)
{
    const IconShape& ic = iconShape(kind);
    p.save();
    p.translate(at);
    if (ic.rotates)
        p.rotate(heading.value_or(0));
    p.scale(size, size);
    if (!ic.links.isEmpty()) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(kIconEdge, 3.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(ic.links);
        p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(ic.links);
    }
    // soft glow, then a dark casing under the fill
    QColor glow = color;
    glow.setAlpha(60);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(glow, 4.0 / size + 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(ic.body);
    p.setPen(QPen(kIconEdge, 2.4 / size, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(ic.body);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPath(ic.body);
    if (!ic.detail.isEmpty()) {
        p.setBrush(kIconEdge);
        p.drawPath(ic.detail);
    }
    p.restore();
}

QString iconKind(const MapMarker& m)
{
    if (m.source == kSourceAprs && m.wx)
        return QStringLiteral("aprswx");
    if (m.source != kSourceAdsb)
        return m.source;
    return QStringLiteral("adsb") + (m.mil ? QStringLiteral("mil") : QString()) + (m.heli ? QStringLiteral("heli") : QString());
}

// colour and size of a marker's icon, from Settings
std::pair<QColor, double> iconStyle(const AppSettings& s, const QString& kind)
{
    QString key = kind;
    if (kind == QLatin1String("adsbheli"))
        key = kSourceAdsb;
    else if (kind == QLatin1String("adsbmilheli") || kind == QLatin1String("adsbmil"))
        key = QStringLiteral("adsbmil");
    else if (kind == QLatin1String("aprswx"))
        key = kSourceAprs;
    const AppSettings::MapIcon* icon = key == QLatin1String("adsbmil") ? &s.adsbMilIcon : s.mapIcon(key);
    if (!icon)
        return {theme().accent, 1.3};
    QColor c(icon->color);
    if (!c.isValid())
        c = theme().source(key);
    return {c, std::clamp(icon->size, AppSettings::kMinIconSize, AppSettings::kMaxIconSize)};
}

bool isHeliSummary(const QString& s) { return s.split(QStringLiteral(" · ")).contains(QStringLiteral("Helicopter")); }
bool isMilSummary(const QString& s) { return s == QLatin1String("MIL") || s.startsWith(QLatin1String("MIL ·")); }

bool hasWeather(const Event& e)
{
    return !e.payload.value(QStringLiteral("weather")).toObject().isEmpty();
}

QString weatherLine(const QJsonObject& w)
{
    QStringList parts;
    auto n = [&](const char* k) { return w.value(QLatin1String(k)).isDouble(); };
    auto v = [&](const char* k) { return w.value(QLatin1String(k)).toDouble(); };
    if (n("temp_f"))
        parts << QStringLiteral("%1°F").arg(std::lround(v("temp_f")));
    if (n("wind_speed_mph"))
        parts << QStringLiteral("%1 mph").arg(std::lround(v("wind_speed_mph")));
    for (const char* k : {"rain_1h_in", "rain_24h_in", "rain_midnight_in"}) {
        if (n(k)) {
            parts << QStringLiteral("rain %1 in").arg(v(k), 0, 'f', 2);
            break;
        }
    }
    return parts.join(QStringLiteral(" · "));
}

// a readable label colour on the map background (white icons on a light map)
QColor labelColor(const QColor& c)
{
    const ThemeColors& t = theme();
    if (!t.dark && c.lightness() > 170)
        return t.text;
    if (t.dark && c.lightness() < 60)
        return t.text;
    return c;
}

// Text with a halo in the map background colour. Each label is drawn once
// into a small image and reused (drawing text outlines is slow).
void haloText(QPainter& p, const QPointF& at, const QString& text, const QFont& font, const QColor& color, double halo = 3)
{
    static auto& cache = *new QCache<QString, QPixmap>(16 * 1024);   // KiB; kept until exit
    const QColor haloColor = theme().mapHalo;
    const qreal dpr = p.device() ? p.device()->devicePixelRatioF() : 1.0;
    const QString key = text + QLatin1Char('\x1f') + font.key() + QLatin1Char('\x1f')
                        + QString::number(color.rgba(), 16) + QLatin1Char(':') + QString::number(haloColor.rgba(), 16)
                        + QLatin1Char(':') + QString::number(halo) + QLatin1Char(':') + QString::number(dpr);
    const QFontMetricsF fm(font);
    const double pad = std::ceil(halo / 2 + 1);
    QPixmap* pm = cache.object(key);
    if (!pm) {
        const QSizeF size(fm.horizontalAdvance(text) + 2 * pad + 2, fm.height() + 2 * pad);
        auto* img = new QPixmap((size * dpr).toSize());
        img->setDevicePixelRatio(dpr);
        img->fill(Qt::transparent);
        QPainter ip(img);
        ip.setRenderHint(QPainter::Antialiasing);
        QPainterPath path;
        path.addText(QPointF(pad, pad + fm.ascent()), font, text);
        ip.setBrush(Qt::NoBrush);
        ip.setPen(QPen(haloColor, halo, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        ip.drawPath(path);
        ip.setPen(Qt::NoPen);
        ip.setBrush(color);
        ip.drawPath(path);
        ip.end();
        const int cost = std::max(1, int(qint64(img->width()) * img->height() * 4 / 1024));
        if (!cache.insert(key, img, cost))
            return;
        pm = cache.object(key);
    }
    p.drawPixmap(QPointF(std::round(at.x() - pad), std::round(at.y() - pad - fm.ascent())), *pm);
}

bool collides(const QList<QRectF>& boxes, const QRectF& b)
{
    for (const QRectF& o : boxes)
        if (o.intersects(b))
            return true;
    return false;
}

QString agoText(qint64 ms) { return fmtAgo(ms, nowUtcMs()); }

} // namespace

// ================================================================== MapModel

MapModel* MapModel::of(AppContext* ctx)
{
    if (auto* m = ctx->findChild<MapModel*>(QString(), Qt::FindDirectChildrenOnly))
        return m;
    return new MapModel(ctx);
}

MapModel::MapModel(AppContext* ctx) : QObject(ctx), m_ctx(ctx)
{
    {
        auto s = AppPaths::settings();
        m_showAirports = s->value(QStringLiteral("map/showAirports"), false).toBool();
        m_showMilitary = s->value(QStringLiteral("map/showMilitary"), false).toBool();
    }
    Engine* e = ctx->engine();
    connect(e, &Engine::eventDecoded, this, &MapModel::onEvent);
    connect(e->db, &DatabaseService::opened, this, [this](bool ok, const QString&) {
        if (ok)
            reload();
    });
    connect(e->db, &DatabaseService::entitiesResult, this, [this](int id, const QList<EntityState>& list) {
        if (id != m_entitiesReq)
            return;
        m_entitiesReq = -1;
        m_entities = list;
        m_haveEntities = true;
        if (m_haveEvents)
            reload();   // both arrived: apply (see below)
    });
    connect(e->db, &DatabaseService::eventsResult, this, [this](int id, const QList<Event>& list) {
        if (id != m_eventsReq)
            return;
        m_eventsReq = -1;
        m_trackEvents = list;
        m_haveEvents = true;
        if (m_haveEntities)
            reload();
    });
    connect(ctx->airports(), &services::AirportsStore::updateFinished, this, [this](bool ok, const QString&) {
        if (ok)
            loadAirports();
    });
    auto* periodic = new QTimer(this);
    connect(periodic, &QTimer::timeout, this, &MapModel::reload);
    periodic->start(5 * 60 * 1000);
    QTimer::singleShot(1500, this, &MapModel::reload);
    loadAirports();
}

qint64 MapModel::windowMs() const
{
    return qint64(m_ctx->settings().mapWindowMin) * 60000;
}

void MapModel::setWindowMinutes(int min)
{
    m_clearedMs = 0;
    m_ctx->settings().mapWindowMin = std::max(0, min);
    saveSettings();
    reload();
    emit windowChanged(m_ctx->settings().mapWindowMin);
}

void MapModel::clear()
{
    m_clearedMs = QDateTime::currentMSecsSinceEpoch();
    m_markers.clear();
    m_tracks.clear();
    emit changed();
}

void MapModel::saveSettings()
{
    m_ctx->engine()->saveSettings();
    auto s = AppPaths::settings();
    s->setValue(QStringLiteral("map/showAirports"), m_showAirports);
    s->setValue(QStringLiteral("map/showMilitary"), m_showMilitary);
}

bool MapModel::layerShown(const QString& layer) const
{
    if (layer == QLatin1String("airports"))
        return m_showAirports;
    if (layer == QLatin1String("military"))
        return m_showMilitary;
    const QStringList& hidden = m_ctx->settings().mapHiddenLayers;
    if (layer == QLatin1String("roads"))
        return !hidden.contains(QStringLiteral("interstates"));
    return !hidden.contains(layer);
}

void MapModel::setLayerShown(const QString& layer, bool on)
{
    if (layer == QLatin1String("airports")) {
        m_showAirports = on;
    } else if (layer == QLatin1String("military")) {
        m_showMilitary = on;
    } else {
        QStringList names{layer};
        if (layer == QLatin1String("roads"))
            names = {QStringLiteral("interstates"), QStringLiteral("usroutes"), QStringLiteral("highways")};
        else if (layer == QLatin1String("places"))
            names = {QStringLiteral("places"), QStringLiteral("towns")};
        QStringList& hidden = m_ctx->settings().mapHiddenLayers;
        for (const QString& n : names) {
            hidden.removeAll(n);
            if (!on)
                hidden.append(n);
        }
    }
    saveSettings();
    emit changed();
}

bool MapModel::sourceShown(const QString& source) const
{
    return !m_ctx->settings().mapHiddenSources.contains(source);
}

void MapModel::setSourceShown(const QString& source, bool on)
{
    QStringList& hidden = m_ctx->settings().mapHiddenSources;
    hidden.removeAll(source);
    if (!on)
        hidden.append(source);
    saveSettings();
    emit changed();
}

QList<MapPin> MapModel::pins() const
{
    QList<MapPin> out;
    for (const QString& s : m_ctx->settings().mapPins) {
        const QStringList f = s.split(QLatin1Char('|'));
        if (f.size() < 2)
            continue;
        bool okA = false, okB = false;
        MapPin p;
        p.lat = f[0].toDouble(&okA);
        p.lon = f[1].toDouble(&okB);
        if (!okA || !okB)
            continue;
        p.icon = f.value(2, QStringLiteral("pin"));
        p.label = f.mid(3).join(QLatin1Char('|'));
        out.append(p);
    }
    return out;
}

void MapModel::setPins(const QList<MapPin>& pins)
{
    QStringList list;
    for (const MapPin& p : pins)
        list << QStringLiteral("%1|%2|%3|%4").arg(p.lat, 0, 'f', 6).arg(p.lon, 0, 'f', 6).arg(p.icon, p.label);
    m_ctx->settings().mapPins = list;
    saveSettings();
    emit changed();
}

void MapModel::reload()
{
    // Phase 2: both answers are in -> rebuild markers and tracks.
    if (m_haveEntities && m_haveEvents) {
        m_haveEntities = m_haveEvents = false;
        m_markers.clear();
        m_tracks.clear();
        for (const EntityState& e : std::as_const(m_entities)) {
            if (!e.lat || !e.lon || e.lastSeenMs < m_clearedMs)
                continue;
            MapMarker m;
            m.source = e.source;
            m.id = e.sourceId;
            m.key = e.source + QLatin1Char('|') + e.sourceId;
            m.name = e.name;
            m.lat = *e.lat;
            m.lon = *e.lon;
            m.heading = e.headingDeg;
            m.altM = e.altitudeM;
            m.speedKmh = e.speedKmh;
            m.lastMs = e.lastSeenMs;
            m.summary = e.lastSummary;
            if (e.source == kSourceAdsb) {
                m.mil = isMilSummary(e.lastSummary);
                m.heli = isHeliSummary(e.lastSummary);
            }
            if (!e.weather.isEmpty()) {
                m.wx = true;
                m.wxData = e.weather;
                m.wxMs = e.weatherMs;
            }
            m_markers.insert(m.key, m);
        }
        QList<Event> evs = m_trackEvents;
        std::sort(evs.begin(), evs.end(), [](const Event& a, const Event& b) { return a.tsMs < b.tsMs; });
        for (const Event& e : std::as_const(evs))
            if (e.hasPosition() && e.tsMs >= m_clearedMs)
                addTrackPoint(e.source + QLatin1Char('|') + e.sourceId, *e.lat, *e.lon, e.tsMs);
        m_entities.clear();
        m_trackEvents.clear();
        emit changed();
        return;
    }
    // Phase 1: ask the database (unless a request is already out).
    if (m_entitiesReq >= 0 || m_eventsReq >= 0)
        return;
    DatabaseService* db = m_ctx->engine()->db;
    const qint64 win = windowMs();
    m_entitiesReq = db->requestEntities(win);
    EventFilter f;
    f.onlyWithPosition = true;
    f.windowMs = win;
    f.limit = 5000;
    m_eventsReq = db->requestEvents(f);
}

void MapModel::addTrackPoint(const QString& key, double lat, double lon, qint64 t)
{
    QVector<TrackPoint>& tr = m_tracks[key];
    const double y = mercY(lat);
    if (!tr.isEmpty()) {
        TrackPoint& last = tr.last();
        if (last.t > t)
            return;
        if (std::abs(last.x - lon) < 1e-7 && std::abs(last.y - y) < 1e-7) {
            last.t = t;
            return;
        }
    }
    bool brk = false;
    if (!tr.isEmpty()) {
        const TrackPoint& last = tr.last();
        const double dt = (t - last.t) / 1000.0;
        const double lat0 = latOf(last.y);
        const double km = std::hypot((lon - last.x) * std::cos(lat * kPi / 180), lat - lat0) * 111.2;
        const double maxKmh = key.startsWith(QLatin1String("adsb|")) ? 1200 : 300;
        brk = dt > 1800 || (km > 2 && km / std::max(dt, 1.0) * 3600 > maxKmh);
    }
    tr.append({lon, y, t, brk});
    if (tr.size() > 2000)
        tr.remove(0, tr.size() - 2000);
}

void MapModel::onEvent(const Event& e)
{
    const QString key = e.source + QLatin1Char('|') + e.sourceId;
    auto prevIt = m_markers.find(key);
    const bool hadPrev = prevIt != m_markers.end();
    if (!e.hasPosition()) {
        if (hadPrev && e.source == kSourceAprs && hasWeather(e)) {
            prevIt->wx = true;
            prevIt->wxData = e.payload.value(QStringLiteral("weather")).toObject();
            prevIt->wxMs = e.tsMs;
            emit changed();
        }
        return;
    }
    if (e.tsMs < m_clearedMs)
        return;
    MapMarker prev = hadPrev ? *prevIt : MapMarker();
    MapMarker m;
    m.key = key;
    m.source = e.source;
    m.id = e.sourceId;
    m.name = !e.name.isEmpty() ? e.name : prev.name;
    m.lat = *e.lat;
    m.lon = *e.lon;
    m.heading = e.headingDeg ? e.headingDeg : prev.heading;
    m.altM = e.altitudeM;
    m.speedKmh = e.speedKmh;
    m.lastMs = e.tsMs;
    m.summary = e.summary;
    if (e.source == kSourceAprs) {
        if (hasWeather(e)) {
            m.wx = true;
            m.wxData = e.payload.value(QStringLiteral("weather")).toObject();
            m.wxMs = e.tsMs;
        } else if (prev.wx) {
            m.wx = true;
            m.wxData = prev.wxData;
            m.wxMs = prev.wxMs;
        }
    }
    if (e.source == kSourceAdsb) {
        m.mil = e.payload.value(QStringLiteral("military")).toBool() || isMilSummary(e.summary) || prev.mil;
        m.milReason = e.payload.value(QStringLiteral("military_reason")).toString();
        if (m.milReason.isEmpty())
            m.milReason = prev.milReason;
        m.heli = e.payload.value(QStringLiteral("rotorcraft")).toBool() || isHeliSummary(e.summary) || prev.heli;
    }
    m_markers.insert(key, m);
    addTrackPoint(key, m.lat, m.lon, m.lastMs);
    emit changed();
}

void MapModel::loadAirports()
{
    m_airports.clear();
    const QJsonObject root = QJsonDocument::fromJson(m_ctx->airports()->json()).object();
    for (const QJsonValue& v : root.value(QStringLiteral("airports")).toArray()) {
        const QJsonArray r = v.toArray();
        if (r.size() < 9)
            continue;
        MapAirport a;
        a.code = r[0].toString();
        a.iata = r[1].toString();
        a.name = r[2].toString();
        a.lat = r[3].toDouble();
        a.lon = r[4].toDouble();
        a.y = mercY(a.lat);
        a.size = r[5].toInt();
        a.mil = r[6].toInt() != 0 || r[6].toBool();
        if (r[7].isDouble())
            a.elevFt = r[7].toInt();
        double longest = 0;
        for (const QJsonValue& rv : r[8].toArray()) {
            const QJsonArray w = rv.toArray();
            if (w.size() < 5)
                continue;
            const double a1 = w[0].toDouble(), o1 = w[1].toDouble(), a2 = w[2].toDouble(), o2 = w[3].toDouble();
            const double dy = (a2 - a1) * 111320, dx = (o2 - o1) * 111320 * std::cos(a.lat * kPi / 180);
            const double len = std::hypot(dx, dy);
            if (len > longest) {
                longest = len;
                a.headingRad = std::atan2(dx, dy);
            }
            a.runways.append({o1, mercY(a1), o2, mercY(a2), w[4].toDouble()});
        }
        a.longestFt = int(std::lround(longest / 0.3048));
        m_airports.append(a);
    }
    emit airportsChanged();
}

// ================================================================== MapView

MapView::MapView(AppContext* ctx, bool compact, QWidget* parent)
    : QWidget(parent), m_ctx(ctx), m_model(MapModel::of(ctx)), m_compact(compact)
{
    setMinimumSize(200, 160);
    setMouseTracking(true);
    setFocusPolicy(compact ? Qt::NoFocus : Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_AcceptTouchEvents);
    grabGesture(Qt::PinchGesture);
    setCursor(Qt::OpenHandCursor);

    const AppSettings& s = ctx->settings();
    m_cy = mercY(39.5);
    if (!compact && s.mapHasView) {
        m_cx = s.mapCenterLon;
        m_cy = mercY(s.mapCenterLat);
        m_zoom = std::clamp(s.mapZoom, kMinZoom, maxZoom());
    } else if (s.homeLat && s.homeLon) {
        m_cx = *s.homeLon;
        m_cy = mercY(*s.homeLat);
        m_zoom = compact ? 7 : 8;
    } else if (compact) {
        m_zoom = 3;
    } else {
        m_autoFit = true;
    }
    m_targetZoom = m_zoom;

    // zoom animation and fling: one step per screen frame
    m_anim.setTimerType(Qt::PreciseTimer);
    m_anim.setInterval(10);
    connect(&m_anim, &QTimer::timeout, this, &MapView::stepAnimation);
    m_settle.setSingleShot(true);
    m_settle.setInterval(150);
    connect(&m_settle, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    TileStore::instance()->onArrived(this, [this] {
        if (m_base.partial || m_baseBusy) {
            m_baseDirty = true;
            update();
        } else if (m_model->layerShown(QStringLiteral("places"))) {
            update();   // town names of the new tiles
        }
    });

    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(1500);
    connect(&m_saveTimer, &QTimer::timeout, this, [this] {
        AppSettings& st = m_ctx->settings();
        st.mapHasView = true;
        st.mapCenterLon = m_cx;
        st.mapCenterLat = latOf(m_cy);
        st.mapZoom = m_zoom;
        m_ctx->engine()->saveSettings();
    });
    m_repaintTimer.setSingleShot(true);
    m_repaintTimer.setInterval(80);
    connect(&m_repaintTimer, &QTimer::timeout, this, qOverload<>(&QWidget::update));

    connect(m_model, &MapModel::changed, this, [this] {
        if (m_compact)
            fitCompact();
        if (m_autoFit && !m_model->markers().isEmpty() && width() > 100) {
            m_autoFit = false;
            fitAll();
        }
        updatePopup();
        scheduleRepaint();
    });
    connect(m_model, &MapModel::airportsChanged, this, &MapView::scheduleRepaint);
    connect(ThemeManager::instance(), &ThemeManager::changed, this, [this] {
        updatePopup();
        update();
    });
    connect(ctx, &AppContext::settingsApplied, this, &MapView::scheduleRepaint);
    auto* age = new QTimer(this);
    connect(age, &QTimer::timeout, this, [this] {
        if (isVisible())
            update();
    });
    age->start(5000);

    // on-map buttons (top right)
    auto* bar = new QWidget(this);
    auto* bv = new QVBoxLayout(bar);
    bv->setContentsMargins(0, 0, 0, 0);
    bv->setSpacing(4);
    auto addBtn = [&](const QString& text, const QString& tip, auto fn) {
        auto* b = new QToolButton(bar);
        b->setText(text);
        b->setToolTip(tip);
        b->setFixedSize(compact ? 24 : 30, compact ? 24 : 30);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, fn);
        bv->addWidget(b);
        m_buttons.append(b);
    };
    addBtn(QStringLiteral("+"), tr("Zoom in"), [this] {
        m_userView = true;
        zoomBy(1);
    });
    addBtn(QStringLiteral("−"), tr("Zoom out"), [this] {
        m_userView = true;
        zoomBy(-1);
    });
    if (!compact)
        addBtn(QStringLiteral("⌂"), tr("Home"), [this] { goHome(); });
    addBtn(QStringLiteral("⤢"), compact ? tr("Show all stations") : tr("Show all stations"), [this] {
        m_userView = false;
        if (m_compact)
            fitCompact();
        else
            fitAll();
    });
    bar->adjustSize();
    bar->setObjectName(QStringLiteral("mapButtons"));

    if (compact) {
        m_empty = mutedLabel(tr("No stations with a position yet."), this);
        m_empty->setAlignment(Qt::AlignCenter);
        m_empty->setAttribute(Qt::WA_TransparentForMouseEvents);
    } else {
        m_popup = new QFrame(this);
        m_popup->setProperty("card", true);
        m_popup->setAutoFillBackground(true);
        auto* pv = new QVBoxLayout(m_popup);
        pv->setContentsMargins(10, 8, 10, 8);
        m_popupText = new QLabel(m_popup);
        m_popupText->setTextFormat(Qt::RichText);
        m_popupText->setWordWrap(true);
        m_popupText->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_popupText->setMaximumWidth(300);
        pv->addWidget(m_popupText);
        m_popup->hide();
    }
}

MapView::~MapView()
{
    renderPool().waitForDone();   // a base map image may still be on its way here
}

// ------------------------------------------------------------------ view

double MapView::maxZoom() const { return online() ? kMaxZoomOnline : kMaxZoom; }

bool MapView::online() const { return m_ctx->settings().mapOnline; }

void MapView::setOnline(bool on)
{
    if (on == online())
        return;
    m_ctx->settings().mapOnline = on;
    m_model->saveSettings();
    stopMotion();
    m_zoom = m_targetZoom = std::min(m_zoom, maxZoom());
    viewChanged();
    update();
}

double MapView::scale() const { return 256.0 * std::pow(2.0, m_zoom) / 360.0; }

QPointF MapView::toScreen(double x, double y) const
{
    const double s = scale();
    return {(x - m_cx) * s + width() / 2.0, (m_cy - y) * s + height() / 2.0};
}

QPointF MapView::fromScreen(const QPointF& p) const
{
    const double s = scale();
    return {m_cx + (p.x() - width() / 2.0) / s, m_cy - (p.y() - height() / 2.0) / s};
}

void MapView::clampView()
{
    m_cx = std::clamp(m_cx, -180.0, 180.0);
    m_cy = std::clamp(m_cy, -180.0, 180.0);
}

void MapView::viewChanged()
{
    clampView();
    if (!m_compact)
        m_saveTimer.start();
    placePopup();
    update();
}

void MapView::setView(double lat, double lon, std::optional<double> zoom)
{
    stopMotion();
    m_cx = lon;
    m_cy = mercY(lat);
    if (zoom)
        m_zoom = m_targetZoom = std::clamp(*zoom, kMinZoom, maxZoom());
    viewChanged();
}

void MapView::zoomAt(double delta, const QPointF& pos)
{
    const QPointF before = fromScreen(pos);
    const double z = std::clamp(m_zoom + delta, kMinZoom, maxZoom());
    if (z == m_zoom)
        return;
    m_zoom = z;
    const QPointF after = fromScreen(pos);
    m_cx += before.x() - after.x();
    m_cy += before.y() - after.y();
    viewChanged();
}

void MapView::animateZoom(double target, const QPointF& anchor)
{
    m_targetZoom = std::clamp(target, kMinZoom, maxZoom());
    m_zoomAnchor = anchor;
    m_zooming = true;
    if (!m_anim.isActive()) {
        if (QScreen* sc = screen(); sc && sc->refreshRate() > 1)
            m_anim.setInterval(std::clamp(int(1000 / sc->refreshRate()), 6, 16));
        m_animClock.start();
        m_anim.start();
    }
}

// One frame of the zoom animation (eases towards the target zoom) and of the
// fling (keeps moving after a drag, slowing down).
void MapView::stepAnimation()
{
    const double dt = std::clamp(m_animClock.restart() / 1000.0, 0.001, 0.05);
    bool moved = false;
    if (m_zooming) {
        const double d = m_targetZoom - m_zoom;
        if (std::abs(d) < 0.004) {
            m_zooming = false;
            zoomAt(d, m_zoomAnchor);
        } else {
            zoomAt(d * (1 - std::exp(-dt / 0.07)), m_zoomAnchor);
        }
        moved = true;
    }
    if (!m_flingVel.isNull()) {
        const double s = scale();
        m_cx -= m_flingVel.x() * dt / s;
        m_cy += m_flingVel.y() * dt / s;
        m_flingVel *= std::exp(-dt / 0.3);
        if (std::hypot(m_flingVel.x(), m_flingVel.y()) < 20)
            m_flingVel = QPointF();
        moved = true;
        viewChanged();
    }
    if (!m_zooming && m_flingVel.isNull()) {
        m_anim.stop();
        update();   // settled: the base map is drawn sharp again
    } else if (!moved) {
        update();
    }
}

void MapView::stopMotion()
{
    m_zooming = false;
    m_targetZoom = m_zoom;
    m_flingVel = QPointF();
    m_anim.stop();
}

bool MapView::interacting() const
{
    return m_dragging || m_zooming || !m_flingVel.isNull() || m_settle.isActive();
}

void MapView::zoomBy(double delta)
{
    animateZoom((m_zooming ? m_targetZoom : m_zoom) + delta, QPointF(width() / 2.0, height() / 2.0));
}

void MapView::goHome()
{
    const AppSettings& s = m_ctx->settings();
    if (s.homeLat && s.homeLon)
        setView(*s.homeLat, *s.homeLon, 9);
    else
        emit message(tr("Set your home location in Settings."));
}

bool MapView::fitPoints(const QList<QPointF>& pts)
{
    if (pts.isEmpty())
        return false;
    double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
    for (const QPointF& p : pts) {
        const double y = mercY(p.x());
        x0 = std::min(x0, p.y());
        x1 = std::max(x1, p.y());
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    }
    m_cx = (x0 + x1) / 2;
    m_cy = (y0 + y1) / 2;
    const double w = std::max(100, width()), h = std::max(100, height());
    const double s = std::min(w * 0.8 / std::max(1e-6, x1 - x0), h * 0.8 / std::max(1e-6, y1 - y0));
    stopMotion();
    m_zoom = m_targetZoom = std::clamp(std::log2(s * 360 / 256), kMinZoom, 11.0);
    viewChanged();
    return true;
}

void MapView::fitAll()
{
    QList<QPointF> pts;
    const qint64 now = nowUtcMs(), win = m_model->windowMs();
    for (const MapMarker& m : m_model->markers())
        if (m_model->sourceShown(m.source) && (win == 0 || now - m.lastMs <= win))
            pts.append(QPointF(m.lat, m.lon));
    const AppSettings& s = m_ctx->settings();
    if (s.homeLat && s.homeLon)
        pts.append(QPointF(*s.homeLat, *s.homeLon));
    if (pts.size() == 1)
        setView(pts[0].x(), pts[0].y(), 8);
    else if (!fitPoints(pts))
        emit message(tr("No stations with a position yet."));
}

// Dashboard map: frames home and the stations heard recently (or the US).
void MapView::fitCompact()
{
    QList<QPointF> pts;
    const qint64 now = nowUtcMs(), win = m_model->windowMs();
    for (const MapMarker& m : m_model->markers())
        if (win == 0 || now - m.lastMs <= win)
            pts.append(QPointF(m.lat, m.lon));
    if (m_empty)
        m_empty->setVisible(pts.isEmpty());
    if (m_userView)
        return;
    const AppSettings& s = m_ctx->settings();
    if (s.homeLat && s.homeLon)
        pts.append(QPointF(*s.homeLat, *s.homeLon));
    if (pts.size() == 1)
        setView(pts[0].x(), pts[0].y(), 8);
    else if (!fitPoints(pts))
        setView(39.5, -98.35, 3);
}

void MapView::focusOn(const QString& source, const QString& sourceId, double lat, double lon)
{
    setView(lat, lon, std::max(m_zoom, 10.0));
    const QString key = source + QLatin1Char('|') + sourceId;
    m_selAirport = -1;
    m_selKey = m_model->markers().contains(key) ? key : QString();
    updatePopup();
    update();
}

bool MapView::layerShown(const QString& layer) const { return m_model->layerShown(layer); }
void MapView::setLayerShown(const QString& layer, bool on) { m_model->setLayerShown(layer, on); }
bool MapView::sourceShown(const QString& source) const { return m_model->sourceShown(source); }
void MapView::setSourceShown(const QString& source, bool on) { m_model->setSourceShown(source, on); }

void MapView::setPinMode(bool on)
{
    if (m_pinMode == on)
        return;
    m_pinMode = on;
    setCursor(on ? Qt::CrossCursor : Qt::OpenHandCursor);
    emit pinModeChanged(on);
}

void MapView::scheduleRepaint()
{
    if (!m_repaintTimer.isActive())
        m_repaintTimer.start();
}

// ------------------------------------------------------------------ input

void MapView::resizeEvent(QResizeEvent*)
{
    for (QObject* o : children())
        if (auto* w = qobject_cast<QWidget*>(o); w && w->objectName() == QLatin1String("mapButtons"))
            w->move(width() - w->width() - 8, 8);
    if (m_empty)
        m_empty->setGeometry(rect());
    if (m_compact)
        fitCompact();
    updatePopup();
}

void MapView::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    m_flingVel = QPointF();   // a press catches the map
    m_pressed = true;
    m_dragging = false;
    m_pressPos = m_lastPos = e->position();
    m_dragTrail.clear();
    m_dragClock.start();
}

void MapView::mouseMoveEvent(QMouseEvent* e)
{
    const QPointF pos = e->position();
    if (m_pressed && !m_compact) {
        const QPointF d = pos - m_lastPos;
        if (!m_dragging && (pos - m_pressPos).manhattanLength() > 3) {
            m_dragging = true;
            setCursor(Qt::ClosedHandCursor);
        }
        if (m_dragging) {
            const double s = scale();
            m_cx -= d.x() / s;
            m_cy += d.y() / s;
            m_lastPos = pos;
            const qint64 now = m_dragClock.elapsed();
            m_dragTrail.append({now, pos});
            while (m_dragTrail.size() > 2 && now - m_dragTrail.first().first > 100)
                m_dragTrail.removeFirst();
            viewChanged();
        }
        const QPointF proj = fromScreen(pos);
        emit cursorMoved(latOf(proj.y()), proj.x(), true);
        return;
    }
    const QPointF proj = fromScreen(pos);
    emit cursorMoved(latOf(proj.y()), proj.x(), true);
    if (!m_pressed)
        setCursor(m_pinMode ? Qt::CrossCursor : hitAt(pos) ? Qt::PointingHandCursor : Qt::OpenHandCursor);
}

void MapView::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || !m_pressed)
        return;
    m_pressed = false;
    if (m_dragging) {
        m_dragging = false;
        setCursor(m_pinMode ? Qt::CrossCursor : Qt::OpenHandCursor);
        // fling: keep the speed of the last 100 ms of the drag, if the mouse was still moving
        const qint64 now = m_dragClock.elapsed();
        if (m_dragTrail.size() >= 2 && now - m_dragTrail.last().first < 50) {
            const auto& a = m_dragTrail.first();
            const double dt = std::max<qint64>(1, now - a.first) / 1000.0;
            QPointF v = (e->position() - a.second) / dt;
            const double speed = std::hypot(v.x(), v.y());
            if (speed > 4000)
                v *= 4000 / speed;
            if (speed > 250) {
                m_flingVel = v;
                if (!m_anim.isActive()) {
                    m_animClock.start();
                    m_anim.start();
                }
                return;
            }
        }
        update();   // settled: the base map is drawn sharp again
        return;
    }
    if (m_pinMode) {
        addPinAt(e->position());
        setPinMode(false);
        return;
    }
    const Hit* h = hitAt(e->position());
    if (m_compact) {
        if (h && !h->markerKey.isEmpty()) {
            const MapMarker m = m_model->markers().value(h->markerKey);
            emit markerActivated(m.source, m.id, m.lat, m.lon);
        }
        return;
    }
    select(h);
}

void MapView::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (m_compact)
        return;
    if (const Hit* h = hitAt(e->position()); h && !h->markerKey.isEmpty()) {
        const MapMarker m = m_model->markers().value(h->markerKey);
        emit markerActivated(m.source, m.id, m.lat, m.lon);
        return;
    }
    animateZoom((m_zooming ? m_targetZoom : m_zoom) + 1, e->position());
}

void MapView::wheelEvent(QWheelEvent* e)
{
    if (m_compact) {
        e->ignore();   // let the dashboard scroll
        return;
    }
    e->accept();
    // touchpads scroll in pixels, smoothly: follow them directly
    if (!e->pixelDelta().isNull() && e->phase() != Qt::NoScrollPhase) {
        m_flingVel = QPointF();
        zoomAt(e->pixelDelta().y() / 250.0, e->position());
        m_settle.start();
        return;
    }
    const double steps = e->angleDelta().y() / 120.0 * 0.5;   // half a zoom level per wheel notch
    if (steps != 0)
        animateZoom((m_zooming ? m_targetZoom : m_zoom) + steps, e->position());
}

void MapView::leaveEvent(QEvent*)
{
    emit cursorMoved(0, 0, false);
}

void MapView::keyPressEvent(QKeyEvent* e)
{
    const double step = 80 / scale();
    switch (e->key()) {
    case Qt::Key_Plus:
    case Qt::Key_Equal: zoomBy(1); break;
    case Qt::Key_Minus: zoomBy(-1); break;
    case Qt::Key_Left: m_cx -= step; viewChanged(); break;
    case Qt::Key_Right: m_cx += step; viewChanged(); break;
    case Qt::Key_Up: m_cy += step; viewChanged(); break;
    case Qt::Key_Down: m_cy -= step; viewChanged(); break;
    case Qt::Key_Escape:
        if (m_pinMode) {
            setPinMode(false);
        } else if (!m_selKey.isEmpty() || m_selAirport >= 0) {
            select(nullptr);
        } else {
            e->ignore();
        }
        break;
    default: QWidget::keyPressEvent(e);
    }
}

bool MapView::event(QEvent* e)
{
    if (e->type() == QEvent::NativeGesture && !m_compact) {
        auto* g = static_cast<QNativeGestureEvent*>(e);
        if (g->gestureType() == Qt::ZoomNativeGesture) {
            stopMotion();
            zoomAt(std::log2(std::max(0.1, 1.0 + g->value())), g->position());
            m_settle.start();
            return true;
        }
    }
    if (e->type() == QEvent::Gesture && !m_compact) {
        auto* ge = static_cast<QGestureEvent*>(e);
        if (auto* pinch = static_cast<QPinchGesture*>(ge->gesture(Qt::PinchGesture))) {
            if (pinch->state() == Qt::GestureStarted)
                m_pinchStart = 1;
            const double f = pinch->scaleFactor();
            if (f > 0) {
                stopMotion();
                zoomAt(std::log2(f), mapFromGlobal(pinch->centerPoint().toPoint()));
                m_settle.start();
            }
            ge->accept(pinch);
            return true;
        }
    }
    return QWidget::event(e);
}

void MapView::contextMenuEvent(QContextMenuEvent* e)
{
    if (m_compact)
        return;
    QMenu menu(this);
    const QPointF pos = e->pos();
    const Hit* h = hitAt(pos);
    if (h && h->pin >= 0) {
        const int idx = h->pin;
        menu.addAction(tr("Remove pin"), this, [this, idx] {
            QList<MapPin> pins = m_model->pins();
            if (idx < pins.size()) {
                pins.removeAt(idx);
                m_model->setPins(pins);
            }
        });
    }
    menu.addAction(tr("Add pin here…"), this, [this, pos] { addPinAt(pos); });
    const QPointF proj = fromScreen(pos);
    const double lat = latOf(proj.y()), lon = proj.x();
    menu.addAction(tr("Copy coordinates"), this, [lat, lon] { QGuiApplication::clipboard()->setText(map::formatDecimal(lat, lon)); });
    menu.addAction(tr("Centre here"), this, [this, lat, lon] { setView(lat, lon); });
    menu.exec(e->globalPos());
}

void MapView::addPinAt(const QPointF& screen)
{
    const QPointF proj = fromScreen(screen);
    const double lat = latOf(proj.y()), lon = proj.x();
    bool ok = false;
    const QString label = QInputDialog::getText(this, tr("Add pin"), tr("Label for the pin at %1:").arg(map::formatDecimal(lat, lon)),
                                                QLineEdit::Normal, QString(), &ok);
    if (!ok)
        return;
    QStringList icons{tr("Pin"), tr("Star"), tr("Flag"), tr("Dot")};
    const QString icon = QInputDialog::getItem(this, tr("Add pin"), tr("Icon:"), icons, 0, false, &ok);
    if (!ok)
        return;
    MapPin p;
    p.lat = lat;
    p.lon = lon;
    p.label = QString(label).remove(QLatin1Char('|')).trimmed();
    p.icon = QStringList{QStringLiteral("pin"), QStringLiteral("star"), QStringLiteral("flag"), QStringLiteral("dot")}
                 .value(int(icons.indexOf(icon)), QStringLiteral("pin"));
    QList<MapPin> pins = m_model->pins();
    pins.append(p);
    m_model->setPins(pins);
    if (!m_model->sourceShown(QStringLiteral("pins")))
        m_model->setSourceShown(QStringLiteral("pins"), true);
}

const MapView::Hit* MapView::hitAt(const QPointF& p) const
{
    const Hit* best = nullptr;
    double bd = 1e9;
    for (const Hit& h : m_hits) {
        const double d = std::hypot(h.pos.x() - p.x(), h.pos.y() - p.y()) + (h.airport >= 0 ? 4 : 0);
        if (d < h.r + 6 && d < bd) {
            bd = d;
            best = &h;
        }
    }
    return best;
}

void MapView::select(const Hit* h)
{
    m_selKey.clear();
    m_selAirport = -1;
    if (h) {
        m_selKey = h->markerKey;
        m_selAirport = h->airport;
    }
    updatePopup();
    update();
}

void MapView::updatePopup()
{
    if (!m_popup)
        return;
    const ThemeColors& t = theme();
    const QString muted = t.muted.name();
    QString html;
    if (!m_selKey.isEmpty()) {
        auto it = m_model->markers().find(m_selKey);
        if (it == m_model->markers().end()) {
            m_popup->hide();
            return;
        }
        const MapMarker& m = *it;
        auto line = [&](const QString& s) { html += QStringLiteral("<div style='color:%1'>%2</div>").arg(muted, s.toHtmlEscaped()); };
        const QString title = !m.name.isEmpty() && m.name != m.id ? QStringLiteral("%1 (%2)").arg(m.name, m.id) : m.id;
        html += QStringLiteral("<div><b style='color:%1'>%2</b> &nbsp;<b>%3</b></div>")
                    .arg(t.source(m.source).name(), sourceName(m.source), title.toHtmlEscaped());
        line(QStringLiteral("%1, %2   %3").arg(m.lat, 0, 'f', 5).arg(m.lon, 0, 'f', 5).arg(map::maidenhead(m.lat, m.lon)));
        if (m.altM)
            line(tr("Altitude %1 m (%2 ft)").arg(std::lround(*m.altM)).arg(std::lround(*m.altM / 0.3048)));
        if (m.speedKmh)
            line(tr("Speed %1 km/h%2").arg(std::lround(*m.speedKmh))
                     .arg(m.heading ? tr(", heading %1°").arg(std::lround(*m.heading)) : QString()));
        if (m.mil)
            html += QStringLiteral("<div style='color:%1'>%2</div>")
                        .arg(t.bad.name(), (tr("Military") + (m.milReason.isEmpty() ? QString() : QStringLiteral(": ") + m.milReason)).toHtmlEscaped());
        if (m.wx) {
            const QJsonObject& w = m.wxData;
            auto n = [&](const char* k) { return w.value(QLatin1String(k)).isDouble(); };
            auto v = [&](const char* k) { return w.value(QLatin1String(k)).toDouble(); };
            html += QStringLiteral("<div style='margin-top:4px'><b>%1</b></div>")
                        .arg((tr("Weather") + (m.wxMs ? tr(", reported %1").arg(agoText(m.wxMs)) : QString())).toHtmlEscaped());
            if (n("temp_f"))
                line(tr("Temperature %1°F (%2°C)").arg(v("temp_f")).arg((v("temp_f") - 32) * 5 / 9, 0, 'f', 1));
            if (n("wind_speed_mph"))
                line(tr("Wind %1 mph%2%3").arg(v("wind_speed_mph"))
                         .arg(n("wind_dir_deg") ? tr(" from %1°").arg(v("wind_dir_deg")) : QString())
                         .arg(n("wind_gust_mph") ? tr(", gusts %1 mph").arg(v("wind_gust_mph")) : QString()));
            else if (n("wind_gust_mph"))
                line(tr("Wind gusts %1 mph").arg(v("wind_gust_mph")));
            QStringList rain;
            for (auto [k, label] : {std::pair{"rain_1h_in", tr("last hour")}, std::pair{"rain_24h_in", tr("last 24 h")},
                                    std::pair{"rain_midnight_in", tr("since midnight")}})
                if (n(k))
                    rain << QStringLiteral("%1 in %2").arg(v(k), 0, 'f', 2).arg(label);
            if (!rain.isEmpty())
                line(tr("Rain %1").arg(rain.join(QStringLiteral(", "))));
            if (n("humidity_pct"))
                line(tr("Humidity %1%").arg(v("humidity_pct")));
            if (n("pressure_mbar") && v("pressure_mbar") > 0)
                line(tr("Pressure %1 mbar").arg(v("pressure_mbar"), 0, 'f', 1));
        }
        line(tr("Last heard %1").arg(agoText(m.lastMs)));
        if (!m.summary.isEmpty())
            html += QStringLiteral("<div>%1</div>").arg(m.summary.toHtmlEscaped());
        html += QStringLiteral("<div style='color:%1'>%2</div>").arg(muted, tr("Double-click the marker to open it.").toHtmlEscaped());
    } else if (m_selAirport >= 0 && m_selAirport < m_model->airports().size()) {
        const MapAirport& a = m_model->airports().at(m_selAirport);
        auto line = [&](const QString& s, const QColor& c) {
            html += QStringLiteral("<div style='color:%1'>%2</div>").arg(c.name(), s.toHtmlEscaped());
        };
        html += QStringLiteral("<div><b>%1</b></div>").arg(a.name.toHtmlEscaped());
        QStringList codes{a.code};
        if (!a.iata.isEmpty())
            codes << a.iata;
        line(codes.join(QStringLiteral(" · ")), t.muted);
        if (a.mil)
            line(tr("Military airfield"), t.bad);
        else
            line(a.size == 0 ? tr("Large airport") : tr("Medium airport"), t.muted);
        if (a.elevFt)
            line(tr("Elevation %1 ft").arg(QLocale().toString(*a.elevFt)), t.muted);
        if (!a.runways.isEmpty())
            line(tr("%n runway(s)", nullptr, int(a.runways.size()))
                     + (a.longestFt ? tr(", longest %1 ft").arg(QLocale().toString(a.longestFt)) : QString()),
                 t.muted);
        line(QStringLiteral("%1, %2").arg(a.lat, 0, 'f', 4).arg(a.lon, 0, 'f', 4), t.muted);
    } else {
        m_popup->hide();
        return;
    }
    m_popupText->setText(html);
    m_popup->adjustSize();
    m_popup->show();
    m_popup->raise();
    placePopup();
}

void MapView::placePopup()
{
    if (!m_popup || m_popup->isHidden())
        return;
    QPointF anchor;
    if (auto it = m_model->markers().find(m_selKey); !m_selKey.isEmpty() && it != m_model->markers().end())
        anchor = toScreen(it->lon, mercY(it->lat));
    else if (m_selAirport >= 0 && m_selAirport < m_model->airports().size())
        anchor = toScreen(m_model->airports().at(m_selAirport).lon, m_model->airports().at(m_selAirport).y);
    else
        return;
    const QSize ps = m_popup->size();
    const double x = std::clamp(anchor.x() + 18, 8.0, std::max(8.0, double(width() - ps.width() - 8)));
    const double y = std::clamp(anchor.y() - ps.height() / 2.0, 8.0, std::max(8.0, double(height() - ps.height() - 8)));
    m_popup->move(int(x), int(y));
}

// ------------------------------------------------------------------ drawing

void MapView::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), theme().mapWater);
    drawBase(p);   // also under OpenStreetMap: seen where a tile is missing
    if (online()) {
        if (!m_osm) {
            m_osm = new OsmTiles(this);
            connect(m_osm, &OsmTiles::loaded, this, &MapView::scheduleRepaint);
            connect(m_osm, &OsmTiles::unreachable, this, [this] {
                emit message(tr("OpenStreetMap cannot be reached. The offline map is shown where tiles are missing."));
            });
        }
        // brightness is toned down a little beside the dark theme
        m_osm->draw(p, QRectF(rect()), (m_cx + 180) / 360, (180 - m_cy) / 360, m_zoom, !interacting(), theme().dark ? 0.3 : 0);
    }
    p.setRenderHint(QPainter::Antialiasing);
    // Station icons and labels are placed first, so town names give way to them.
    QList<QRectF> boxes;
    {
        const qint64 now = nowUtcMs(), win = m_model->windowMs();
        const bool labels = m_model->layerShown(QStringLiteral("labels")) && m_zoom >= 6 && !m_compact;
        QFont lf = font();
        lf.setPixelSize(11);
        lf.setWeight(QFont::DemiBold);
        const QFontMetricsF fm(lf);
        for (const MapMarker& m : m_model->markers()) {
            if (!m_model->sourceShown(m.source) || (win > 0 && now - m.lastMs > win))
                continue;
            const QPointF pt = toScreen(m.lon, mercY(m.lat));
            if (pt.x() < -30 || pt.y() < -30 || pt.x() > width() + 30 || pt.y() > height() + 30)
                continue;
            const double r = 10 * iconStyle(m_ctx->settings(), iconKind(m)).second;
            boxes.append(QRectF(pt.x() - r, pt.y() - r, 2 * r, 2 * r));
            if (labels)
                boxes.append(QRectF(pt.x() + r + 2, pt.y() - 7, fm.horizontalAdvance(m.name.isEmpty() ? m.id : m.name) + 4, 14));
        }
    }
    const qsizetype reserved = boxes.size();
    if (!online())   // OpenStreetMap has its own
        drawPlaceLabels(p, boxes);
    boxes.remove(0, reserved);   // stations check against each other below
    m_hits.clear();
    drawAirports(p, boxes);
    drawOverlay(p, boxes);
    // attribution
    if (!m_compact) {
        QFont f = font();
        f.setPointSizeF(std::max(6.5, f.pointSizeF() * 0.75));
        p.setFont(f);
        const QString credit = online() ? QStringLiteral("© OpenStreetMap contributors") : QStringLiteral("Natural Earth · GeoNames · OurAirports");
        if (online()) {
            const QSizeF s = p.fontMetrics().size(Qt::TextSingleLine, credit);
            QColor bg = theme().panel;
            bg.setAlpha(210);
            p.fillRect(QRectF(width() - s.width() - 14, height() - s.height() - 6, s.width() + 14, s.height() + 6), bg);
        }
        p.setPen(online() ? theme().text : theme().muted);
        p.drawText(rect().adjusted(0, 0, -8, -4), Qt::AlignRight | Qt::AlignBottom, credit);
    }
}

// Draws the base map image, shifted and scaled to the current view, and has
// it redrawn (on a worker thread) when it is out of date: at once when the
// view is still, while it moves only when the image runs out or gets blurry.
void MapView::drawBase(QPainter& p)
{
    const ThemeColors& t = theme();
    BaseStyle st;
    st.water = t.mapWater;
    st.land = t.mapLand;
    st.lake = t.mapLake;
    st.lakeEdge = t.dark ? t.mapLake.lighter(180) : t.mapLake.darker(115);
    st.state = t.mapState;
    st.border = t.mapBorder;
    st.road = t.mapRoad;
    st.usRoute = t.mapRoad.lighter(t.dark ? 125 : 95);
    st.majorRoad = t.mapMajorRoad;
    st.halo = t.mapHalo;
    st.states = m_model->layerShown(QStringLiteral("states"));
    st.roads = m_model->layerShown(QStringLiteral("roads"));
    QString style;
    for (const QColor& c : {st.water, st.land, st.lake, st.lakeEdge, st.state, st.border, st.road, st.usRoute, st.majorRoad, st.halo})
        style += QString::number(c.rgba(), 16) + QLatin1Char(',');
    style += QLatin1Char(st.states ? 'S' : 's');
    style += QLatin1Char(st.roads ? 'R' : 'r');
    const qreal dpr = devicePixelRatioF();

    bool redraw = true;
    const BaseImage& b = m_base;
    if (!b.image.isNull() && b.style == style && b.dpr == dpr) {
        const double s = scale();
        const double r = std::pow(2.0, m_zoom - b.zoom);
        const double iw = b.view.width() + 2.0 * b.margin, ih = b.view.height() + 2.0 * b.margin;
        QRectF target(width() / 2.0 + (b.cx - m_cx) * s - iw / 2 * r, height() / 2.0 + (m_cy - b.cy) * s - ih / 2 * r, iw * r,
                      ih * r);
        const bool same = b.cx == m_cx && b.cy == m_cy && b.zoom == m_zoom && b.view == size();
        if (std::abs(r - 1) < 1e-9) {   // whole device pixels: stays sharp
            target.moveTopLeft(QPointF(std::round(target.left() * dpr) / dpr, std::round(target.top() * dpr) / dpr));
            p.drawImage(target.topLeft(), b.image);
        } else {
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(target, b.image);
            p.restore();
        }
        if (same && !m_baseDirty) {
            redraw = false;
        } else if (interacting() && !m_baseDirty) {
            // keep moving the image until less than half the margin is left or it is scaled too much
            const double keep = b.margin * r / 2;
            const bool covered = target.adjusted(keep, keep, -keep, -keep).contains(QRectF(rect()));
            redraw = !covered || r < 0.75 || r > 1.4;
        }
    }
    if (!redraw || m_baseBusy)
        return;

    m_baseBusy = true;
    m_baseDirty = false;
    const int margin = m_compact ? 48 : std::clamp(std::max(width(), height()) / 6, 96, 192);
    const QSize view = size();
    const int iw = view.width() + 2 * margin, ih = view.height() + 2 * margin;
    TileSet ts = tilesFor(m_cx, m_cy, m_zoom, iw, ih);
    const double cx = m_cx, cy = m_cy, zoom = m_zoom;
    const bool partial = ts.missing;
    renderPool().start([this, tiles = std::move(ts.tiles), st, style, cx, cy, zoom, view, margin, partial, dpr] {
        QImage img = renderBase(tiles, st, cx, cy, zoom, view.width() + 2 * margin, view.height() + 2 * margin, dpr);
        QMetaObject::invokeMethod(this, [this, img = std::move(img), style, cx, cy, zoom, view, margin, partial, dpr]() mutable {
            m_base.image = std::move(img);
            m_base.cx = cx;
            m_base.cy = cy;
            m_base.zoom = zoom;
            m_base.view = view;
            m_base.margin = margin;
            m_base.partial = partial;
            m_base.style = style;
            m_base.dpr = dpr;
            m_baseBusy = false;
            update();
        }, Qt::QueuedConnection);
    });
}

// Names of places and towns, kept clear of the stations and of each other.
void MapView::drawPlaceLabels(QPainter& p, QList<QRectF>& boxes)
{
    if (!m_model->layerShown(QStringLiteral("places")))
        return;
    const ThemeColors& t = theme();
    const double zoom = m_zoom;
    const double w = width(), h = height();
    const TileSet ts = tilesFor(m_cx, m_cy, m_zoom, w, h);
    auto labelLayer = [&](const QString& name, const QFont& font, const QColor& color, double dot, int maxCount) {
        struct Item {
            float m;
            const QString* label;
            double x, y;
        };
        std::vector<Item> items;
        for (const TilePtr& tile : ts.tiles) {
            auto it = tile->points.constFind(name);
            if (it == tile->points.constEnd())
                continue;
            for (const TilePoint& tp : *it)
                if (tp.minZoom <= zoom + 0.2)
                    items.push_back({tp.minZoom, &tp.label, tp.x, tp.y});
        }
        std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.m < b.m; });
        const QFontMetricsF fm(font);
        int count = 0;
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        for (const Item& it : items) {
            if (count >= maxCount)
                break;
            const QPointF pt = toScreen(it.x, it.y);
            if (pt.x() < -50 || pt.y() < -20 || pt.x() > w + 50 || pt.y() > h + 20)
                continue;
            const double tw = fm.horizontalAdvance(*it.label);
            const QRectF b(pt.x() - 3, pt.y() - 8, tw + 9, 16);
            if (collides(boxes, b))
                continue;
            boxes.append(b);
            ++count;
            p.drawEllipse(pt, dot, dot);
            haloText(p, QPointF(pt.x() + 5, pt.y() + fm.ascent() / 2 - 1), *it.label, font, color);
        }
    };
    QFont placeFont = font();
    placeFont.setPixelSize(12);
    placeFont.setWeight(QFont::DemiBold);
    QFont townFont = font();
    townFont.setPixelSize(11);
    labelLayer(QStringLiteral("places"), placeFont, t.mapLabel, 2.2, m_compact ? 25 : 80);
    if (zoom >= 5.5 && !m_compact)
        labelLayer(QStringLiteral("towns"), townFont, t.mapTown, 1.6, 120);
}

void MapView::drawAirports(QPainter& p, const QList<QRectF>& boxes)
{
    const bool showCivil = m_model->layerShown(QStringLiteral("airports"));
    const bool showMil = m_model->layerShown(QStringLiteral("military"));
    if (!(showCivil || showMil))
        return;
    const ThemeColors& t = theme();
    const double z = m_zoom, s = scale();
    const double w = width(), h = height();
    const bool toScale = z >= 11;
    const bool labels = m_model->layerShown(QStringLiteral("labels"));
    const QColor civilCol = t.dark ? QColor(0x7f, 0xb4, 0xff) : t.info;
    const QColor milCol = t.dark ? QColor(0xff, 0x6b, 0x6b) : t.bad;
    QList<QRectF> own;
    const QList<MapAirport>& list = m_model->airports();
    for (int i = 0; i < list.size(); ++i) {
        const MapAirport& a = list[i];
        const bool military = a.mil && showMil;
        if (!military) {
            if (!showCivil || (a.size == 1 && z < 7) || a.size == 2 || z < 3)
                continue;
        } else if (z < 4.5) {
            continue;
        }
        const QPointF pt = toScreen(a.lon, a.y);
        if (pt.x() < -60 || pt.y() < -60 || pt.x() > w + 60 || pt.y() > h + 60)
            continue;
        const QColor col = military ? milCol : civilCol;
        if (toScale && !a.runways.isEmpty()) {
            const double pxPerM = s / (111320 * std::cos(a.lat * kPi / 180));
            for (const MapAirport::Runway& r : a.runways) {
                const QPointF p1 = toScreen(r.x1, r.y1), p2 = toScreen(r.x2, r.y2);
                const double lw = std::max(2.0, r.widthFt * 0.3048 * pxPerM);
                p.setPen(QPen(t.mapHalo, lw + 2, Qt::SolidLine, Qt::FlatCap));
                p.drawLine(p1, p2);
                const QColor rc = military ? (t.dark ? QColor(0xa8, 0x6a, 0x6a) : QColor(0xc0, 0x80, 0x80))
                                           : (t.dark ? QColor(0x9a, 0xa9, 0xb8) : QColor(0x8a, 0x96, 0xa3));
                p.setPen(QPen(rc, lw, Qt::SolidLine, Qt::FlatCap));
                p.drawLine(p1, p2);
            }
        } else {
            const double r = a.size == 0 || military ? 6 : 4.5;
            QColor fill = t.mapHalo;
            fill.setAlpha(220);
            p.setBrush(fill);
            p.setPen(QPen(col, 1.6));
            if (military)
                p.drawRoundedRect(QRectF(pt.x() - r, pt.y() - r, 2 * r, 2 * r), 2.5, 2.5);
            else
                p.drawEllipse(pt, r, r);
            const double dx = std::sin(a.headingRad) * (r + 2.5), dy = -std::cos(a.headingRad) * (r + 2.5);
            p.setPen(QPen(col, 2, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(pt.x() - dx, pt.y() - dy), QPointF(pt.x() + dx, pt.y() + dy));
        }
        Hit hit;
        hit.pos = pt;
        hit.r = 8;
        hit.airport = i;
        m_hits.append(hit);
        if (labels && !m_compact && (z >= 7 || (z >= 6 && a.size == 0))) {
            const QString label = z >= 9 ? a.name : (a.iata.isEmpty() ? a.code : a.iata);
            QFont f = font();
            f.setPixelSize(11);
            f.setWeight(a.size == 0 || military ? QFont::DemiBold : QFont::Medium);
            const QFontMetricsF fm(f);
            const double lx = pt.x() + 10;
            const QRectF b(lx - 1, pt.y() - 6, fm.horizontalAdvance(label) + 3, 12);
            if (!collides(boxes, b) && !collides(own, b)) {
                own.append(b);
                haloText(p, QPointF(lx, pt.y() + fm.ascent() / 2 - 1), label, f, col);
            }
        }
    }
}

void MapView::drawOverlay(QPainter& p, QList<QRectF>& boxes)
{
    const ThemeColors& t = theme();
    const AppSettings& st = m_ctx->settings();
    const qint64 now = nowUtcMs();
    const qint64 win = m_model->windowMs();
    const double w = width(), h = height();
    const bool labels = m_model->layerShown(QStringLiteral("labels"));
    const auto& markers = m_model->markers();

    // tracks
    if (m_model->layerShown(QStringLiteral("trails"))) {
        for (auto it = m_model->tracks().cbegin(); it != m_model->tracks().cend(); ++it) {
            const QString src = it.key().section(QLatin1Char('|'), 0, 0);
            const auto& tr = it.value();
            if (!m_model->sourceShown(src) || tr.size() < 2)
                continue;
            auto mk = markers.constFind(it.key());
            const QColor col = iconStyle(st, mk != markers.constEnd() ? iconKind(*mk) : src).first;
            QPainterPath path;
            bool pen = false;
            for (const MapModel::TrackPoint& pt : tr) {
                if (pt.breakBefore || (win > 0 && now - pt.t > win)) {
                    pen = false;
                    if (win > 0 && now - pt.t > win)
                        continue;
                }
                const QPointF sp = toScreen(pt.x, pt.y);
                if (pen)
                    path.lineTo(sp);
                else
                    path.moveTo(sp);
                pen = true;
            }
            QColor c = col;
            c.setAlphaF(0.45);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(c, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPath(path);
        }
    }

    // home
    if (st.homeLat && st.homeLon) {
        const QPointF pt = toScreen(*st.homeLon, mercY(*st.homeLat));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(t.mapHalo, 4));
        p.drawEllipse(pt, 7, 7);
        p.setPen(QPen(t.dark ? QColor(Qt::white) : t.text, 1.5));
        p.drawEllipse(pt, 7, 7);
        p.drawLine(QPointF(pt.x() - 11, pt.y()), QPointF(pt.x() + 11, pt.y()));
        p.drawLine(QPointF(pt.x(), pt.y() - 11), QPointF(pt.x(), pt.y() + 11));
    }

    QFont labelFont = font();
    labelFont.setPixelSize(11);
    labelFont.setWeight(QFont::DemiBold);
    const QFontMetricsF lfm(labelFont);

    // pins
    if (m_model->sourceShown(QStringLiteral("pins"))) {
        const QList<MapPin> pins = m_model->pins();
        for (int i = 0; i < pins.size(); ++i) {
            const MapPin& pin = pins[i];
            const QPointF pt = toScreen(pin.lon, mercY(pin.lat));
            if (pt.x() < -30 || pt.y() < -30 || pt.x() > w + 30 || pt.y() > h + 30)
                continue;
            const QColor col = t.dark ? QColor(0xff, 0xe0, 0x66) : QColor(0xc0, 0x8a, 0x00);
            p.setPen(QPen(kIconEdge, 1.4));
            p.setBrush(col);
            QPointF labelAt(pt.x() + 9, pt.y());
            if (pin.icon == QLatin1String("star")) {
                QPolygonF star;
                for (int k = 0; k < 10; ++k) {
                    const double r = k % 2 ? 3.4 : 8, a = -kPi / 2 + k * kPi / 5;
                    star << QPointF(pt.x() + r * std::cos(a), pt.y() + r * std::sin(a));
                }
                p.drawPolygon(star);
            } else if (pin.icon == QLatin1String("flag")) {
                p.drawLine(pt, QPointF(pt.x(), pt.y() - 16));
                p.drawPolygon(QPolygonF{QPointF(pt.x(), pt.y() - 16), QPointF(pt.x() + 11, pt.y() - 12), QPointF(pt.x(), pt.y() - 8)});
                labelAt = QPointF(pt.x() + 13, pt.y() - 10);
            } else if (pin.icon == QLatin1String("dot")) {
                p.drawEllipse(pt, 5, 5);
            } else {   // pin
                QPainterPath pp;
                pp.moveTo(pt);
                pp.cubicTo(pt.x() - 7, pt.y() - 10, pt.x() - 7, pt.y() - 18, pt.x(), pt.y() - 18);
                pp.cubicTo(pt.x() + 7, pt.y() - 18, pt.x() + 7, pt.y() - 10, pt.x(), pt.y());
                p.drawPath(pp);
                p.setBrush(kIconEdge);
                p.setPen(Qt::NoPen);
                p.drawEllipse(QPointF(pt.x(), pt.y() - 12), 2.4, 2.4);
                labelAt = QPointF(pt.x() + 8, pt.y() - 12);
            }
            Hit hit;
            hit.pos = pt;
            hit.r = 10;
            hit.pin = i;
            m_hits.append(hit);
            if (!pin.label.isEmpty() && labels) {
                const QRectF b(labelAt.x() - 1, labelAt.y() - 7, lfm.horizontalAdvance(pin.label) + 4, 14);
                boxes.append(b);
                haloText(p, QPointF(labelAt.x(), labelAt.y() + lfm.ascent() / 2 - 1), pin.label, labelFont, labelColor(col));
            }
        }
    }

    // markers, oldest first so the newest are on top
    QList<const MapMarker*> visible;
    for (const MapMarker& m : markers)
        if (m_model->sourceShown(m.source) && (win == 0 || now - m.lastMs <= win))
            visible.append(&m);
    std::sort(visible.begin(), visible.end(), [](const MapMarker* a, const MapMarker* b) { return a->lastMs < b->lastMs; });
    const qint64 ageSpan = win > 0 ? win : 3600000;
    for (const MapMarker* m : std::as_const(visible)) {
        const QPointF pt = toScreen(m->lon, mercY(m->lat));
        if (pt.x() < -30 || pt.y() < -30 || pt.x() > w + 30 || pt.y() > h + 30)
            continue;
        const QString kind = iconKind(*m);
        auto [col, size] = iconStyle(st, kind);
        if (m_compact)
            size *= 0.8;
        const double age = double(now - m->lastMs) / double(ageSpan);
        p.setOpacity(std::max(0.35, 1 - std::min(1.0, age) * 0.65));
        const bool sel = m->key == m_selKey;
        drawIcon(p, kind, pt, col, size * (sel ? 1.2 : 1), m->heading);
        const double r = 10 * size;
        if (sel) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(t.dark ? QColor(Qt::white) : t.text, 1.5));
            p.drawEllipse(pt, r + 6, r + 6);
        }
        Hit hit;
        hit.pos = pt;
        hit.r = std::max(10.0, r);
        hit.markerKey = m->key;
        m_hits.append(hit);
        if (m->wx && (m_zoom >= 6 || sel) && !m_compact) {
            const QString txt = weatherLine(m->wxData);
            if (!txt.isEmpty()) {
                const double tw = lfm.horizontalAdvance(txt);
                const double ty = pt.y() + r * 0.8 + 10;
                const QRectF b(pt.x() - tw / 2 - 4, ty - 8, tw + 8, 16);
                if (sel || !collides(boxes, b)) {
                    boxes.append(b);
                    p.setPen(Qt::NoPen);
                    p.setBrush(QColor(4, 8, 13, 200));
                    p.drawRoundedRect(b, 8, 8);
                    p.setFont(labelFont);
                    p.setPen(Qt::white);
                    p.drawText(b, Qt::AlignCenter, txt);
                }
            }
        }
        if (labels && (m_zoom >= 6 || sel) && (!m_compact || sel)) {
            const QString label = m->name.isEmpty() ? m->id : m->name;
            const double lx = pt.x() + r + 3;
            const QRectF b(lx - 1, pt.y() - 7, lfm.horizontalAdvance(label) + 4, 14);
            if (sel || !collides(boxes, b)) {
                boxes.append(b);
                haloText(p, QPointF(lx, pt.y() + lfm.ascent() / 2 - 1), label, labelFont, labelColor(col));
            }
        }
        p.setOpacity(1);
    }
}

} // namespace sdrint::ui
