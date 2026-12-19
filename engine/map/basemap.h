// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The offline base map compiled into SDRInt: land, lakes, borders, state and
// province lines, interstates and major highways, city names (Natural Earth,
// public domain) and towns (GeoNames, CC BY 4.0), built
// by tools/make_mapdata. Coordinates are kept
// in Web Mercator degree units (see map/coords.h).
#pragma once

#include <QByteArray>
#include <QList>
#include <QPolygonF>
#include <QRectF>
#include <QString>

namespace sdrint::map {

struct MapFeature {
    double minZoom = 0;          // map zoom level at which it starts to be shown
    QString label;
    QRectF bounds;               // projected
    QPointF point;               // point features (places, towns), projected
    QList<QPolygonF> parts;      // areas and lines, projected (x = lon, y = mercatorY(lat))
};

struct MapLayer {
    enum Kind { Area = 1, Line = 2, Point = 3 };
    Kind kind = Line;
    QString name;
    QList<MapFeature> features;
};

class BaseMap {
public:
    bool load(const QByteArray& data, QString* error = nullptr);
    bool isEmpty() const { return m_layers.isEmpty(); }
    const QList<MapLayer>& layers() const { return m_layers; }
    const MapLayer* layer(const QString& name) const;

    // The map built into the executable (loaded on first use; thread-safe).
    static const BaseMap& builtin();

private:
    QList<MapLayer> m_layers;
};

} // namespace sdrint::map
