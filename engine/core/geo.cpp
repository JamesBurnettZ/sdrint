// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "core/geo.h"

#include <cmath>

namespace sdrint::geo {

namespace {
constexpr double kDeg = M_PI / 180.0;
}

double distanceKm(double lat1, double lon1, double lat2, double lon2)
{
    const double p1 = lat1 * kDeg, p2 = lat2 * kDeg;
    const double dp = (lat2 - lat1) * kDeg, dl = (lon2 - lon1) * kDeg;
    const double a = std::sin(dp / 2) * std::sin(dp / 2)
                     + std::cos(p1) * std::cos(p2) * std::sin(dl / 2) * std::sin(dl / 2);
    return 2.0 * kEarthRadiusKm * std::atan2(std::sqrt(a), std::sqrt(1.0 - a));
}

double distanceMiles(double lat1, double lon1, double lat2, double lon2)
{
    return distanceKm(lat1, lon1, lat2, lon2) / kKmPerMile;
}

double bearingDeg(double lat1, double lon1, double lat2, double lon2)
{
    const double p1 = lat1 * kDeg, p2 = lat2 * kDeg, dl = (lon2 - lon1) * kDeg;
    const double y = std::sin(dl) * std::cos(p2);
    const double x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    double b = std::atan2(y, x) / kDeg;
    if (b < 0)
        b += 360.0;
    if (b >= 360.0)
        b -= 360.0;
    return b;
}

void destination(double lat, double lon, double brg, double distKm, double* outLat, double* outLon)
{
    const double d = distKm / kEarthRadiusKm;
    const double p1 = lat * kDeg, l1 = lon * kDeg, t = brg * kDeg;
    const double p2 = std::asin(std::sin(p1) * std::cos(d) + std::cos(p1) * std::sin(d) * std::cos(t));
    const double l2 = l1 + std::atan2(std::sin(t) * std::sin(d) * std::cos(p1), std::cos(d) - std::sin(p1) * std::sin(p2));
    *outLat = p2 / kDeg;
    double lo = l2 / kDeg;
    while (lo > 180)
        lo -= 360;
    while (lo < -180)
        lo += 360;
    *outLon = lo;
}

QString compass(double b)
{
    static const char* names[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                    "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
    const int i = int(std::floor(std::fmod(b + 11.25 + 360.0, 360.0) / 22.5)) % 16;
    return QString::fromLatin1(names[i]);
}

} // namespace sdrint::geo
