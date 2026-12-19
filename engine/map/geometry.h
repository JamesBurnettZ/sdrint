// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Planar geometry for drawing the base map in tiles: clipping rings and
// polylines to a rectangle, and Douglas-Peucker simplification.
#pragma once

#include <vector>

namespace sdrint::map {

struct GPoint {
    double x, y;
};

// Sutherland-Hodgman: clips a closed ring to the rectangle [x0,x1] x [y0,y1].
std::vector<GPoint> clipRing(const std::vector<GPoint>& in, double x0, double y0, double x1, double y1);

// Liang-Barsky: clips a polyline; returns the pieces inside the rectangle.
std::vector<std::vector<GPoint>> clipLine(const std::vector<GPoint>& in, double x0, double y0, double x1, double y1);

// Douglas-Peucker (iterative): the indices of the points to keep for the
// tolerance tol. closed: the first and last point of a ring coincide.
std::vector<int> simplify(const std::vector<GPoint>& pts, double tol, bool closed);

} // namespace sdrint::map
