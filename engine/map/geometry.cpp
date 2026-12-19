// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "map/geometry.h"

#include <algorithm>
#include <utility>

namespace sdrint::map {

// Sutherland-Hodgman: clip a closed ring against an axis-aligned rectangle.
std::vector<GPoint> clipRing(const std::vector<GPoint>& in, double x0, double y0, double x1, double y1)
{
    std::vector<GPoint> out = in;
    auto clipEdge = [&](auto inside, auto intersect) {
        if (out.empty())
            return;
        std::vector<GPoint> res;
        res.reserve(out.size() + 4);
        GPoint prev = out.back();
        bool prevIn = inside(prev);
        for (const GPoint& cur : out) {
            const bool curIn = inside(cur);
            if (curIn) {
                if (!prevIn)
                    res.push_back(intersect(prev, cur));
                res.push_back(cur);
            } else if (prevIn) {
                res.push_back(intersect(prev, cur));
            }
            prev = cur;
            prevIn = curIn;
        }
        out.swap(res);
    };
    auto atX = [](const GPoint& a, const GPoint& b, double x) { return GPoint{x, a.y + (b.y - a.y) * (x - a.x) / (b.x - a.x)}; };
    auto atY = [](const GPoint& a, const GPoint& b, double y) { return GPoint{a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y), y}; };
    clipEdge([&](const GPoint& p) { return p.x >= x0; }, [&](const GPoint& a, const GPoint& b) { return atX(a, b, x0); });
    clipEdge([&](const GPoint& p) { return p.x <= x1; }, [&](const GPoint& a, const GPoint& b) { return atX(a, b, x1); });
    clipEdge([&](const GPoint& p) { return p.y >= y0; }, [&](const GPoint& a, const GPoint& b) { return atY(a, b, y0); });
    clipEdge([&](const GPoint& p) { return p.y <= y1; }, [&](const GPoint& a, const GPoint& b) { return atY(a, b, y1); });
    return out;
}

// Liang-Barsky clipping of a polyline; returns the pieces inside.
std::vector<std::vector<GPoint>> clipLine(const std::vector<GPoint>& in, double x0, double y0, double x1, double y1)
{
    std::vector<std::vector<GPoint>> pieces;
    std::vector<GPoint> cur;
    for (size_t i = 1; i < in.size(); ++i) {
        const GPoint a = in[i - 1], b = in[i];
        double t0 = 0, t1 = 1;
        const double dx = b.x - a.x, dy = b.y - a.y;
        bool visible = true;
        auto edge = [&](double p, double q) {
            if (p == 0)
                return q >= 0;
            const double r = q / p;
            if (p < 0) {
                if (r > t1)
                    return false;
                if (r > t0)
                    t0 = r;
            } else {
                if (r < t0)
                    return false;
                if (r < t1)
                    t1 = r;
            }
            return true;
        };
        visible = edge(-dx, a.x - x0) && edge(dx, x1 - a.x) && edge(-dy, a.y - y0) && edge(dy, y1 - a.y);
        if (!visible) {
            if (cur.size() >= 2)
                pieces.push_back(std::move(cur));
            cur.clear();
            continue;
        }
        const GPoint ca{a.x + t0 * dx, a.y + t0 * dy}, cb{a.x + t1 * dx, a.y + t1 * dy};
        if (cur.empty() || t0 > 0) {
            if (cur.size() >= 2)
                pieces.push_back(std::move(cur));
            cur.clear();
            cur.push_back(ca);
        }
        cur.push_back(cb);
        if (t1 < 1) {
            if (cur.size() >= 2)
                pieces.push_back(std::move(cur));
            cur.clear();
        }
    }
    if (cur.size() >= 2)
        pieces.push_back(std::move(cur));
    return pieces;
}

// Douglas-Peucker on quantized points (iterative).
std::vector<int> simplify(const std::vector<GPoint>& pts, double tol, bool closed)
{
    const int n = int(pts.size());
    std::vector<char> keep(size_t(n), 0);
    if (n <= 2) {
        std::fill(keep.begin(), keep.end(), 1);
    } else {
        keep[0] = keep[size_t(n - 1)] = 1;
        if (closed && n > 3)
            keep[size_t(n / 2)] = 1;   // a ring's first and last point coincide: split it
        std::vector<std::pair<int, int>> stack;
        if (closed && n > 3) {
            stack.push_back({0, n / 2});
            stack.push_back({n / 2, n - 1});
        } else {
            stack.push_back({0, n - 1});
        }
        const double tol2 = tol * tol;
        while (!stack.empty()) {
            auto [a, b] = stack.back();
            stack.pop_back();
            const GPoint pa = pts[size_t(a)], pb = pts[size_t(b)];
            const double dx = pb.x - pa.x, dy = pb.y - pa.y, len2 = dx * dx + dy * dy;
            double best = -1;
            int idx = -1;
            for (int i = a + 1; i < b; ++i) {
                const GPoint p = pts[size_t(i)];
                double d2;
                if (len2 == 0) {
                    d2 = (p.x - pa.x) * (p.x - pa.x) + (p.y - pa.y) * (p.y - pa.y);
                } else {
                    const double cr = (p.x - pa.x) * dy - (p.y - pa.y) * dx;
                    d2 = cr * cr / len2;
                }
                if (d2 > best) {
                    best = d2;
                    idx = i;
                }
            }
            if (idx >= 0 && best > tol2) {
                keep[size_t(idx)] = 1;
                stack.push_back({a, idx});
                stack.push_back({idx, b});
            }
        }
    }
    std::vector<int> out;
    for (int i = 0; i < n; ++i)
        if (keep[size_t(i)])
            out.push_back(i);
    return out;
}

} // namespace sdrint::map
