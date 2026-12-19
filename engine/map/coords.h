// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Reading and writing geographic coordinates, and the Web Mercator
// projection used by the map.
#pragma once

#include <QString>
#include <optional>

namespace sdrint::map {

struct GeoPoint {
    double lat = 0;
    double lon = 0;
};

// Parses a coordinate pair typed or pasted by the user. Accepts, for example:
//   38.8895, -77.0353          38.8895 -77.0353         77.0353W 38.8895N
//   38.8895N 77.0353W         N38.8895 W77.0353        38.8895° N, 77.0353° W
//   38 53.37 N, 77 02.12 W     N38°53.37' W077°02.12'   38°53'22.2"N 77°2'7.1"W
//   3853.37N/07702.12W (APRS)  FM18lv (Maidenhead grid square, centre)
// Without hemisphere letters the first value is the latitude.
std::optional<GeoPoint> parseCoordinates(const QString& text);

// Maidenhead locator of a point (pairs = 2, 3 or 4 -> 4, 6 or 8 characters).
QString maidenhead(double lat, double lon, int pairs = 3);
// Centre of a Maidenhead square ("FM18", "FM18lv", "FM18lv53").
std::optional<GeoPoint> fromMaidenhead(const QString& locator);

// "38.88950, -77.03530"
QString formatDecimal(double lat, double lon, int decimals = 5);
// 38°53'22.2"N 77°02'07.1"W
QString formatDms(double lat, double lon);

// Web Mercator, in "degree" units: x = longitude, y = projected latitude
// (equal scale on both axes; y = 85.0511 deg of latitude maps to 180).
constexpr double kMaxMercatorLat = 85.0511287798;
double mercatorY(double lat);
double latitudeFromMercatorY(double y);

} // namespace sdrint::map
