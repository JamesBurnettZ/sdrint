// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/cpr.h"

#include <algorithm>
#include <cmath>

namespace sdrint::adsb::cpr {

namespace {
constexpr double kScale = 131072.0;   // 2^17
constexpr int kNz = 15;

double mod(double x, double y) { return x - y * std::floor(x / y); }
} // namespace

int nl(double lat)
{
    const double a = std::fabs(lat);
    if (a < 1e-9)
        return 59;
    if (std::fabs(a - 87.0) < 1e-9)
        return 2;
    if (a > 87.0)
        return 1;
    const double num = 1.0 - std::cos(M_PI / (2.0 * kNz));
    const double c = std::cos(M_PI / 180.0 * a);
    const double v = 1.0 - num / (c * c);
    return int(std::floor(2.0 * M_PI / std::acos(v)));
}

std::optional<LatLon> decodeGlobal(uint32_t evenLat, uint32_t evenLon, uint32_t oddLat, uint32_t oddLon,
                                   bool mostRecentOdd)
{
    const double dLatE = 360.0 / 60.0;
    const double dLatO = 360.0 / 59.0;
    const double latE = evenLat / kScale, latO = oddLat / kScale;
    const double lonE = evenLon / kScale, lonO = oddLon / kScale;

    const double j = std::floor(59.0 * latE - 60.0 * latO + 0.5);
    double rlatE = dLatE * (mod(j, 60.0) + latE);
    double rlatO = dLatO * (mod(j, 59.0) + latO);
    if (rlatE >= 270.0)
        rlatE -= 360.0;
    if (rlatO >= 270.0)
        rlatO -= 360.0;
    if (rlatE < -90 || rlatE > 90 || rlatO < -90 || rlatO > 90)
        return std::nullopt;
    if (nl(rlatE) != nl(rlatO))
        return std::nullopt;   // pair straddles a longitude zone boundary

    LatLon r;
    if (!mostRecentOdd) {
        r.lat = rlatE;
        const int n = nl(rlatE);
        const int ni = std::max(n, 1);
        const double m = std::floor(lonE * (n - 1) - lonO * n + 0.5);
        r.lon = (360.0 / ni) * (mod(m, ni) + lonE);
    } else {
        r.lat = rlatO;
        const int n = nl(rlatO);
        const int ni = std::max(n - 1, 1);
        const double m = std::floor(lonE * (n - 1) - lonO * n + 0.5);
        r.lon = (360.0 / ni) * (mod(m, ni) + lonO);
    }
    if (r.lon >= 180.0)
        r.lon -= 360.0;
    return r;
}

LatLon decodeLocal(uint32_t latCpr, uint32_t lonCpr, bool odd, double refLat, double refLon)
{
    const double dLat = 360.0 / (odd ? 59.0 : 60.0);
    const double y = latCpr / kScale, x = lonCpr / kScale;
    const double j = std::floor(refLat / dLat) + std::floor(0.5 + mod(refLat, dLat) / dLat - y);
    const double rlat = dLat * (j + y);
    const int ni = std::max(nl(rlat) - (odd ? 1 : 0), 1);
    const double dLon = 360.0 / ni;
    const double m = std::floor(refLon / dLon) + std::floor(0.5 + mod(refLon, dLon) / dLon - x);
    double rlon = dLon * (m + x);
    if (rlon >= 180.0)
        rlon -= 360.0;
    if (rlon < -180.0)
        rlon += 360.0;
    return {rlat, rlon};
}

void encode(double lat, double lon, bool odd, uint32_t* latCpr, uint32_t* lonCpr)
{
    const int i = odd ? 1 : 0;
    const double dLat = 360.0 / (60.0 - i);
    const double yz = std::floor(kScale * mod(lat, dLat) / dLat + 0.5);
    const double rlat = dLat * (yz / kScale + std::floor(lat / dLat));
    const int ni = std::max(nl(rlat) - i, 1);
    const double dLon = 360.0 / ni;
    const double xz = std::floor(kScale * mod(lon, dLon) / dLon + 0.5);
    *latCpr = uint32_t(int64_t(yz)) & 0x1FFFF;
    *lonCpr = uint32_t(int64_t(xz)) & 0x1FFFF;
}

} // namespace sdrint::adsb::cpr
