// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include <QString>

namespace sdrint::geo {

constexpr double kEarthRadiusKm = 6371.0088;
constexpr double kKmPerMile = 1.609344;

// Great-circle distance with the haversine formula.
double distanceKm(double lat1, double lon1, double lat2, double lon2);
double distanceMiles(double lat1, double lon1, double lat2, double lon2);
// Initial bearing from point 1 to point 2, degrees 0..360 (0 = north).
double bearingDeg(double lat1, double lon1, double lat2, double lon2);
// Destination point from a start point, bearing and distance (for the simulator).
void destination(double lat, double lon, double bearingDeg, double distKm, double* outLat, double* outLon);
// 16-point compass name for a bearing.
QString compass(double bearingDeg);

} // namespace sdrint::geo
