// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "map/coords.h"

#include <QList>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <cmath>

namespace sdrint::map {

namespace {

struct Group {
    QChar hemi;               // N, S, E, W or null
    QList<double> nums;       // degrees [, minutes [, seconds]]
    bool negative = false;    // leading minus on the degrees
};

std::optional<double> groupValue(const Group& g)
{
    if (g.nums.isEmpty() || g.nums.size() > 3)
        return std::nullopt;
    double v = std::fabs(g.nums[0]);
    if (g.nums.size() >= 2) {
        // minutes / seconds only make sense after whole degrees
        if (g.nums[0] != std::floor(g.nums[0]) || g.nums[1] < 0 || g.nums[1] >= 60)
            return std::nullopt;
        v += g.nums[1] / 60.0;
    }
    if (g.nums.size() == 3) {
        if (g.nums[1] != std::floor(g.nums[1]) || g.nums[2] < 0 || g.nums[2] >= 60)
            return std::nullopt;
        v += g.nums[2] / 3600.0;
    }
    const bool neg = g.negative || g.hemi == QLatin1Char('S') || g.hemi == QLatin1Char('W');
    return neg ? -v : v;
}

std::optional<GeoPoint> fromGroups(const Group& a, const Group& b)
{
    const auto va = groupValue(a), vb = groupValue(b);
    if (!va || !vb)
        return std::nullopt;
    auto isLat = [](QChar h) { return h == QLatin1Char('N') || h == QLatin1Char('S'); };
    auto isLon = [](QChar h) { return h == QLatin1Char('E') || h == QLatin1Char('W'); };
    GeoPoint p;
    if ((!a.hemi.isNull() && isLon(a.hemi)) || (!b.hemi.isNull() && isLat(b.hemi))) {
        if ((!a.hemi.isNull() && isLat(a.hemi)) || (!b.hemi.isNull() && isLon(b.hemi)))
            return std::nullopt;   // N/S twice or E/W twice
        p.lat = *vb;
        p.lon = *va;
    } else {
        p.lat = *va;
        p.lon = *vb;
    }
    if (std::fabs(p.lat) > 90 || std::fabs(p.lon) > 180)
        return std::nullopt;
    return p;
}

// Splits a list of numbers without hemisphere letters into two equal halves.
std::optional<std::pair<Group, Group>> splitNumbers(const QList<double>& nums, const QList<bool>& negs, int commaAfter)
{
    int first = -1;
    if (commaAfter > 0 && commaAfter < nums.size())
        first = commaAfter;
    else if (nums.size() % 2 == 0 && nums.size() >= 2 && nums.size() <= 6)
        first = int(nums.size()) / 2;
    if (first < 1 || nums.size() - first < 1 || first > 3 || nums.size() - first > 3)
        return std::nullopt;
    Group a, b;
    a.nums = nums.mid(0, first);
    b.nums = nums.mid(first);
    a.negative = negs[0];
    b.negative = negs[first];
    return std::make_pair(a, b);
}

} // namespace

std::optional<GeoPoint> fromMaidenhead(const QString& locator)
{
    const QString s = locator.trimmed().toUpper();
    static const QRegularExpression re(QStringLiteral("^([A-R]{2})([0-9]{2})(?:([A-X]{2})([0-9]{2})?)?$"));
    const auto m = re.match(s);
    if (!m.hasMatch())
        return std::nullopt;
    double lon = -180 + (s[0].unicode() - 'A') * 20 + (s[2].unicode() - '0') * 2;
    double lat = -90 + (s[1].unicode() - 'A') * 10 + (s[3].unicode() - '0') * 1;
    double w = 2, h = 1;
    if (s.size() >= 6) {
        lon += (s[4].unicode() - 'A') * (2.0 / 24);
        lat += (s[5].unicode() - 'A') * (1.0 / 24);
        w = 2.0 / 24;
        h = 1.0 / 24;
    }
    if (s.size() >= 8) {
        lon += (s[6].unicode() - '0') * (w / 10);
        lat += (s[7].unicode() - '0') * (h / 10);
        w /= 10;
        h /= 10;
    }
    return GeoPoint{lat + h / 2, lon + w / 2};
}

std::optional<GeoPoint> parseCoordinates(const QString& text)
{
    QString s = text.trimmed();
    if (s.isEmpty())
        return std::nullopt;
    if (auto m = fromMaidenhead(s))
        return m;
    s = s.toUpper();
    // APRS uncompressed position: DDMM.mmN/DDDMM.mmW (any symbol between)
    static const QRegularExpression aprs(
        QStringLiteral("^(\\d{2})(\\d{2}\\.\\d+)([NS])\\s*[^0-9A-Z]?\\s*(\\d{3})(\\d{2}\\.\\d+)([EW])$"));
    if (const auto m = aprs.match(s); m.hasMatch()) {
        Group a, b;
        a.nums = {m.captured(1).toDouble(), m.captured(2).toDouble()};
        a.hemi = m.captured(3)[0];
        b.nums = {m.captured(4).toDouble(), m.captured(5).toDouble()};
        b.hemi = m.captured(6)[0];
        return fromGroups(a, b);
    }
    // drop words such as "lat", "latitude", "lon", "lng", "long"
    static const QRegularExpression words(QStringLiteral("\\b(LATITUDE|LONGITUDE|LAT|LONG|LON|LNG)\\b[:=]?"));
    s.replace(words, QStringLiteral(" "));
    // degree / minute / second marks become separators
    for (QChar c : {QChar(0x00B0), QChar(0x00BA), QChar(0x02DA), QChar(0x2032), QChar(0x2033), QChar(0x2019),
                    QChar(0x201D), QChar(u'\''), QChar(u'"'), QChar(u'+')})
        s.replace(c, QLatin1Char(' '));

    // tokens: numbers, hemisphere letters, commas / semicolons / slashes
    static const QRegularExpression tok(QStringLiteral("(-?\\d+(?:\\.\\d+)?)|([NSEW])|([,;/])|(\\S)"));
    struct Tok {
        int kind;   // 0 number, 1 hemisphere, 2 separator
        double num = 0;
        bool neg = false;
        QChar ch;
    };
    QList<Tok> toks;
    for (auto it = tok.globalMatch(s); it.hasNext();) {
        const auto m = it.next();
        if (m.capturedLength(1)) {
            const QString n = m.captured(1);
            toks.append({0, std::fabs(n.toDouble()), n.startsWith(QLatin1Char('-')), {}});
        } else if (m.capturedLength(2)) {
            toks.append({1, 0, false, m.captured(2)[0]});
        } else if (m.capturedLength(3)) {
            toks.append({2, 0, false, m.captured(3)[0]});
        } else {
            return std::nullopt;   // anything else: not a coordinate
        }
    }
    const bool anyHemi = std::any_of(toks.begin(), toks.end(), [](const Tok& t) { return t.kind == 1; });
    if (!anyHemi) {
        QList<double> nums;
        QList<bool> negs;
        int commaAfter = -1;
        for (const Tok& t : toks) {
            if (t.kind == 0) {
                nums << t.num;
                negs << t.neg;
            } else if (commaAfter < 0) {
                commaAfter = int(nums.size());
            }
        }
        const auto split = splitNumbers(nums, negs, commaAfter);
        if (!split)
            return std::nullopt;
        return fromGroups(split->first, split->second);
    }
    // with hemisphere letters: prefix style if the text starts with one
    const bool prefix = !toks.isEmpty() && toks.first().kind == 1;
    QList<Group> groups;
    Group cur;
    for (const Tok& t : toks) {
        if (t.kind == 2) {
            if (!cur.nums.isEmpty() || !cur.hemi.isNull()) {
                groups << cur;
                cur = {};
            }
            continue;
        }
        if (t.kind == 1) {
            if (prefix) {
                if (!cur.nums.isEmpty() || !cur.hemi.isNull())
                    groups << cur;
                cur = {};
                cur.hemi = t.ch;
            } else {
                cur.hemi = t.ch;
                groups << cur;
                cur = {};
            }
            continue;
        }
        if (cur.nums.isEmpty())
            cur.negative = t.neg;
        cur.nums << t.num;
    }
    if (!cur.nums.isEmpty() || !cur.hemi.isNull())
        groups << cur;
    if (groups.size() != 2 || groups[0].hemi.isNull() || groups[1].hemi.isNull())
        return std::nullopt;
    if (groups[0].negative || groups[1].negative)
        return std::nullopt;   // "-38 N" is contradictory
    return fromGroups(groups[0], groups[1]);
}

QString maidenhead(double lat, double lon, int pairs)
{
    double x = std::clamp(lon + 180.0, 0.0, 359.999999);
    double y = std::clamp(lat + 90.0, 0.0, 179.999999);
    QString out;
    out += QChar('A' + int(x / 20));
    out += QChar('A' + int(y / 10));
    x = std::fmod(x, 20);
    y = std::fmod(y, 10);
    out += QChar('0' + int(x / 2));
    out += QChar('0' + int(y / 1));
    x = std::fmod(x, 2);
    y = std::fmod(y, 1);
    if (pairs >= 3) {
        out += QChar('a' + int(x / (2.0 / 24)));
        out += QChar('a' + int(y / (1.0 / 24)));
        x = std::fmod(x, 2.0 / 24);
        y = std::fmod(y, 1.0 / 24);
    }
    if (pairs >= 4) {
        out += QChar('0' + int(x / (2.0 / 240)));
        out += QChar('0' + int(y / (1.0 / 240)));
    }
    return out;
}

QString formatDecimal(double lat, double lon, int decimals)
{
    return QStringLiteral("%1, %2").arg(lat, 0, 'f', decimals).arg(lon, 0, 'f', decimals);
}

QString formatDms(double lat, double lon)
{
    auto one = [](double v, QChar pos, QChar neg, int degWidth) {
        const QChar h = v < 0 ? neg : pos;
        double a = std::fabs(v);
        int d = int(a);
        double mf = (a - d) * 60;
        int m = int(mf);
        double sec = (mf - m) * 60;
        if (sec >= 59.95) {   // rounding carry
            sec = 0;
            if (++m == 60) {
                m = 0;
                ++d;
            }
        }
        return QStringLiteral("%1°%2'%3\"%4")
            .arg(d, degWidth, 10, QLatin1Char('0'))
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(sec, 4, 'f', 1, QLatin1Char('0'))
            .arg(h);
    };
    return one(lat, QLatin1Char('N'), QLatin1Char('S'), 2) + QLatin1Char(' ')
           + one(lon, QLatin1Char('E'), QLatin1Char('W'), 3);
}

double mercatorY(double lat)
{
    const double l = std::clamp(lat, -kMaxMercatorLat, kMaxMercatorLat) * M_PI / 180.0;
    return std::log(std::tan(M_PI / 4 + l / 2)) * 180.0 / M_PI;
}

double latitudeFromMercatorY(double y)
{
    return (2.0 * std::atan(std::exp(y * M_PI / 180.0)) - M_PI / 2) * 180.0 / M_PI;
}

} // namespace sdrint::map
