// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The offline map: base map (land, lakes, borders, states, roads, places,
// towns) drawn from the built-in vector data, stations, aircraft and mesh
// nodes with heading and recent tracks, airports and military airfields,
// pins, and popups. Pan with the mouse, zoom with the wheel or pinch.
// compact = the small map on the Dashboard (no popups, fewer labels).
#pragma once

#include "core/event.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QTimer>
#include <QVector>
#include <QWidget>
#include <optional>

class QFrame;
class QLabel;
class QToolButton;

namespace sdrint::ui {

class AppContext;

// A station, aircraft or node on the map.
struct MapMarker {
    QString key;   // "source|id"
    QString source, id, name;
    double lat = 0, lon = 0;
    std::optional<double> heading, altM, speedKmh;
    qint64 lastMs = 0;
    QString summary;
    bool mil = false, heli = false;
    QString milReason;
    bool wx = false;
    QJsonObject wxData;
    qint64 wxMs = 0;
};

struct MapAirport {
    QString code, iata, name;
    double lat = 0, lon = 0, y = 0;   // y = Mercator
    int size = 2;                      // 0 large, 1 medium, 2 small
    bool mil = false;
    std::optional<int> elevFt;
    struct Runway {
        double x1, y1, x2, y2, widthFt;
    };
    QList<Runway> runways;
    int longestFt = 0;
    double headingRad = 0;
};

struct MapPin {
    double lat = 0, lon = 0;
    QString icon;    // pin, star, flag, dot
    QString label;
};

// Markers, tracks and airports, shared by the Map page and the Dashboard's
// mini map (one per AppContext, see MapModel::of()).
class OsmTiles;

class MapModel : public QObject {
    Q_OBJECT
public:
    static MapModel* of(AppContext* ctx);

    const QHash<QString, MapMarker>& markers() const { return m_markers; }
    struct TrackPoint {
        double x, y;   // lon, Mercator y
        qint64 t;
        bool breakBefore;
    };
    const QHash<QString, QVector<TrackPoint>>& tracks() const { return m_tracks; }
    const QList<MapAirport>& airports() const { return m_airports; }
    QList<MapPin> pins() const;
    void setPins(const QList<MapPin>& pins);

    qint64 windowMs() const;   // 0 = all time
    void setWindowMinutes(int min);   // also undoes clear()
    void reload();
    // Hides what has been heard so far (not the pins): only what is heard
    // from now on is shown. Nothing is deleted.
    void clear();

    // Map layers, shared by both maps: "states", "roads", "places",
    // "labels", "trails" (shown unless hidden) and "airports", "military"
    // (hidden unless turned on). Sources: aprs, adsb, mesh, meshcore, pins.
    bool layerShown(const QString& layer) const;
    void setLayerShown(const QString& layer, bool on);
    bool sourceShown(const QString& source) const;
    void setSourceShown(const QString& source, bool on);
    void saveSettings();

signals:
    void changed();
    void airportsChanged();
    void windowChanged(int minutes);   // the time window, shared with the Contacts and the packets

private:
    explicit MapModel(AppContext* ctx);
    void onEvent(const Event& e);
    void addTrackPoint(const QString& key, double lat, double lon, qint64 t);
    void loadAirports();

    AppContext* m_ctx;
    QHash<QString, MapMarker> m_markers;
    QHash<QString, QVector<TrackPoint>> m_tracks;
    QList<MapAirport> m_airports;
    int m_entitiesReq = -1;
    int m_eventsReq = -1;
    QList<Event> m_trackEvents;
    bool m_haveEvents = false, m_haveEntities = false;
    QList<EntityState> m_entities;
    bool m_showAirports = false;
    bool m_showMilitary = false;
    qint64 m_clearedMs = 0;   // clear(): nothing heard before this is shown
};

class MapView : public QWidget {
    Q_OBJECT
public:
    MapView(AppContext* ctx, bool compact, QWidget* parent = nullptr);
    ~MapView() override;

    void focusOn(const QString& source, const QString& sourceId, double lat, double lon);
    void fitAll();   // zoom to every marker shown

    void setView(double lat, double lon, std::optional<double> zoom = std::nullopt);
    void zoomBy(double delta);   // around the centre
    void goHome();
    double zoom() const { return m_zoom; }

    // layers: "states", "roads", "places", "labels", "trails", "airports", "military"
    bool layerShown(const QString& layer) const;
    void setLayerShown(const QString& layer, bool on);
    bool sourceShown(const QString& source) const;   // aprs, adsb, mesh, meshcore, pins
    void setSourceShown(const QString& source, bool on);
    bool online() const;                               // OpenStreetMap instead of the built-in map
    void setOnline(bool on);
    void setPinMode(bool on);                          // next click adds a pin
    bool pinMode() const { return m_pinMode; }

signals:
    // A marker was double-clicked (compact map: clicked).
    void markerActivated(const QString& source, const QString& sourceId, double lat, double lon);
    void cursorMoved(double lat, double lon, bool inside);
    void pinModeChanged(bool on);
    void message(const QString& text);

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void leaveEvent(QEvent*) override;
    void keyPressEvent(QKeyEvent* e) override;
    void contextMenuEvent(QContextMenuEvent* e) override;
    bool event(QEvent* e) override;

private:
    struct Hit {
        QPointF pos;
        double r;
        QString markerKey;     // or
        int airport = -1;      // or
        int pin = -1;
    };

    double scale() const;
    double maxZoom() const;
    QPointF toScreen(double x, double y) const;   // projected -> widget
    QPointF fromScreen(const QPointF& p) const;   // widget -> projected
    void zoomAt(double delta, const QPointF& pos);
    void animateZoom(double target, const QPointF& anchor);
    void stepAnimation();
    void stopMotion();
    bool interacting() const;
    void clampView();
    bool fitPoints(const QList<QPointF>& latLon);
    void fitCompact();
    void viewChanged();
    void select(const Hit* h);
    void updatePopup();    // content and position
    void placePopup();     // position only (the view moved)
    const Hit* hitAt(const QPointF& p) const;
    void addPinAt(const QPointF& screen);
    void scheduleRepaint();

    void drawBase(QPainter& p);
    void drawPlaceLabels(QPainter& p, QList<QRectF>& boxes);
    void drawAirports(QPainter& p, const QList<QRectF>& boxes);
    void drawOverlay(QPainter& p, QList<QRectF>& boxes);

    AppContext* m_ctx;
    MapModel* m_model;
    bool m_compact;
    double m_cx = -98.35, m_cy = 0, m_zoom = 4;
    double m_targetZoom = 4;
    QPointF m_zoomAnchor;
    QTimer m_anim;                 // zoom animation and fling, one tick per frame
    QElapsedTimer m_animClock;
    bool m_zooming = false;
    QPointF m_flingVel;            // px/s, after a drag is let go
    QList<std::pair<qint64, QPointF>> m_dragTrail;   // recent drag positions, for the fling speed
    QElapsedTimer m_dragClock;
    QTimer m_settle;               // touchpad and pinch zoom: until the gesture pauses
    bool m_userView = false;   // compact: stop following new stations after +/-
    bool m_pinMode = false;
    bool m_autoFit = false;    // full map without home or saved view: fit the first stations

    QPointF m_pressPos, m_lastPos;
    bool m_dragging = false;
    bool m_pressed = false;
    double m_pinchStart = 1;

    QList<Hit> m_hits;
    QString m_selKey;
    int m_selAirport = -1;

    QFrame* m_popup = nullptr;
    QLabel* m_popupText = nullptr;
    QLabel* m_empty = nullptr;
    QList<QToolButton*> m_buttons;

    // The base map (land, water, borders, roads) is drawn by a worker thread
    // into an image a bit larger than the view; while the view moves it is
    // shifted and scaled, and redrawn when the view settles or runs out.
    struct BaseImage {
        QImage image;
        double cx = 0, cy = 0, zoom = -1;
        int margin = 0;
        QSize view;
        bool partial = false;       // drawn with stand-in tiles
        QString style;              // colours and layers it was drawn with
        qreal dpr = 1;
    };
    BaseImage m_base;
    bool m_baseDirty = true;
    bool m_baseBusy = false;
    QPointF m_popupAnchor;

    OsmTiles* m_osm = nullptr;     // made when first used
    QTimer m_saveTimer;
    QTimer m_repaintTimer;
    bool m_repaintPending = false;
};

} // namespace sdrint::ui
