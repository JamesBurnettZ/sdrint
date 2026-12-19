// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// OpenStreetMap's map tiles ("OpenMap"). Only used when the user switches to
// it: their server then sees which area is being looked at. Follows their tile
// usage policy: an honest User-Agent, a disk cache that keeps tiles at least a
// week, nothing fetched that is not being looked at, and the attribution.
#pragma once

#include <QCache>
#include <QHash>
#include <QObject>
#include <QPixmap>
#include <QSet>

class QNetworkAccessManager;
class QPainter;
class QRectF;

namespace sdrint::ui {

class OsmTiles : public QObject {
    Q_OBJECT
public:
    static constexpr int kMaxZ = 19;

    explicit OsmTiles(QObject* parent = nullptr);
    // Draws the tiles of a view centred on world position cx, cy (0..1, y down)
    // and fetches the missing ones, unless the view is still moving.
    void draw(QPainter& p, const QRectF& view, double cx, double cy, double zoom, bool fetch, double dim);

signals:
    void loaded();
    void unreachable();   // now and then while it cannot be reached

private:
    const QPixmap* cached(quint64 key);
    void request(int z, int x, int y);
    QNetworkAccessManager* m_net;
    QCache<quint64, QPixmap> m_tiles;
    QSet<quint64> m_pending;
    QHash<quint64, qint64> m_failed;   // when it may be tried again
    qint64 m_lastWarned = 0;
};

} // namespace sdrint::ui
