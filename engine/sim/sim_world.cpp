// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "sim/sim_world.h"

#include "lora/meshcore.h"

#include "lora/meshtastic_proto.h"

#include "adsb/cpr.h"
#include "adsb/modes.h"
#include "aprs/ax25.h"
#include "core/geo.h"

#include <QDateTime>
#include <QTimeZone>
#include <cmath>

namespace sdrint::sim {

namespace {

QByteArray latText(double lat)
{
    const char h = lat >= 0 ? 'N' : 'S';
    lat = std::fabs(lat);
    int deg = int(lat);
    double min = (lat - deg) * 60.0;
    if (min >= 59.995) {
        min = 0;
        ++deg;
    }
    return QStringLiteral("%1%2%3").arg(deg, 2, 10, QLatin1Char('0')).arg(min, 5, 'f', 2, QLatin1Char('0')).arg(QLatin1Char(h)).toLatin1();
}

QByteArray lonText(double lon)
{
    const char h = lon >= 0 ? 'E' : 'W';
    lon = std::fabs(lon);
    int deg = int(lon);
    double min = (lon - deg) * 60.0;
    if (min >= 59.995) {
        min = 0;
        ++deg;
    }
    return QStringLiteral("%1%2%3").arg(deg, 3, 10, QLatin1Char('0')).arg(min, 5, 'f', 2, QLatin1Char('0')).arg(QLatin1Char(h)).toLatin1();
}

QByteArray base91(long v, int n)
{
    QByteArray out(n, '!');
    for (int i = n - 1; i >= 0; --i) {
        out[i] = char(33 + v % 91);
        v /= 91;
    }
    return out;
}

QByteArray zuluStamp(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(QStringLiteral("ddHHmm")).toLatin1() + 'z';
}

} // namespace

QByteArray aprsUncompressedPosition(double lat, double lon, char table, char code)
{
    return latText(lat) + table + lonText(lon) + code;
}

QByteArray aprsCompressedPosition(double lat, double lon, char table, char code, double courseDeg, double speedKt)
{
    const long y = std::lround(380926.0 * (90.0 - lat));
    const long x = std::lround(190463.0 * (180.0 + lon));
    QByteArray out;
    out += table;
    out += base91(y, 4);
    out += base91(x, 4);
    out += code;
    int c = int(std::lround(courseDeg / 4.0)) % 90;
    const int s = std::clamp(int(std::lround(std::log(speedKt + 1.0) / std::log(1.08))), 0, 89);
    out += char(33 + c);
    out += char(33 + s);
    out += char(33 + 0x20 + 0x02 + 0x08);   // current fix, RMC source, other tracker
    return out;
}

QByteArray aprsMicE(double lat, double lon, double speedKt, double courseDeg, char table, char code, int altitudeM,
                    QString* dest)
{
    const bool north = lat >= 0, west = lon < 0;
    const double alat = std::fabs(lat), alon = std::fabs(lon);
    const int latDeg = int(alat);
    const int latMinHun = int(std::lround((alat - latDeg) * 6000.0));
    const QString digits = QStringLiteral("%1%2").arg(latDeg, 2, 10, QLatin1Char('0')).arg(std::min(latMinHun, 5999), 4, 10, QLatin1Char('0'));
    // message "En Route": A=1 B=1 C=0 (standard)
    const int msg[3] = {1, 1, 0};
    int lonDeg = int(alon);
    int lonMinHun = int(std::lround((alon - lonDeg) * 6000.0));
    if (lonMinHun >= 6000) {
        lonMinHun = 0;
        ++lonDeg;
    }
    const bool offset = lonDeg < 10 || lonDeg >= 100;
    QString d;
    for (int i = 0; i < 6; ++i) {
        const int dig = digits[i].digitValue();
        bool bit = false;
        if (i < 3)
            bit = msg[i];
        else if (i == 3)
            bit = north;
        else if (i == 4)
            bit = offset;
        else
            bit = west;
        d += QLatin1Char(char(bit ? 'P' + dig : '0' + dig));
    }
    *dest = d;

    QByteArray info;
    info += '`';
    int degByte;
    if (lonDeg < 10)
        degByte = lonDeg + 118;
    else if (lonDeg < 100)
        degByte = lonDeg + 28;
    else if (lonDeg < 110)
        degByte = lonDeg - 100 + 108;
    else
        degByte = lonDeg - 100 + 28;
    info += char(degByte);
    const int mm = lonMinHun / 100, hh = lonMinHun % 100;
    info += char(mm < 10 ? mm + 88 : mm + 28);
    info += char(hh + 28);
    const int spd = std::clamp(int(std::lround(speedKt)), 0, 799);
    const int crs = std::clamp(int(std::lround(courseDeg)), 0, 360);
    int sp = spd / 10 + 28;
    if (sp < 32)
        sp += 80;
    info += char(sp);
    info += char((spd % 10) * 10 + crs / 100 + 28);
    info += char(crs % 100 + 28);
    info += code;
    info += table;
    info += base91(altitudeM + 10000, 3) + '}';
    return info;
}

SimWorld::SimWorld(double homeLat, double homeLon, double aprsFreqHz, uint64_t seed)
    : m_homeLat(homeLat), m_homeLon(homeLon), m_aprsFreq(aprsFreqHz), m_rng(seed)
{
    populate();
}

void SimWorld::setHome(double lat, double lon)
{
    QMutexLocker l(&m_mutex);
    const double dLat = lat - m_homeLat, dLon = lon - m_homeLon;
    m_homeLat = lat;
    m_homeLon = lon;
    for (SimStation& s : m_stations) {
        s.lat += dLat;
        s.lon += dLon;
    }
    for (SimAircraft& a : m_aircraft) {
        a.lat += dLat;
        a.lon += dLon;
    }
}

void SimWorld::setAprsFrequency(double hz)
{
    QMutexLocker l(&m_mutex);
    m_aprsFreq = hz;
}

double SimWorld::aprsFrequency() const
{
    QMutexLocker l(&m_mutex);
    return m_aprsFreq;
}

void SimWorld::setAprsIntervalScale(double s)
{
    QMutexLocker l(&m_mutex);
    m_intervalScale = s;
    for (SimStation& st : m_stations)
        st.nextTxMs = 0;
    for (SimMeshNode& mn : m_meshNodes)
        mn.nextTxMs = 0;
    for (SimMeshcoreNode& mc : m_meshcoreNodes)
        mc.nextTxMs = 0;
}

void SimWorld::populate()
{
    struct Def {
        const char* call;
        const char* kind;
        double distKm, bearing, speed, course, altM;
        int interval;
    };
    const Def defs[] = {
        {"W1SDR", "fixed", 1.5, 40, 0, 0, 30, 40000},
        {"KC1MOB-9", "mobile", 12, 200, 65, 75, 0, 20000},
        {"N0MIC-7", "mice", 18, 310, 48, 150, 120, 25000},
        {"WX4SIM", "weather", 9, 120, 0, 0, 0, 45000},
        {"N1OBJ", "object", 6, 260, 0, 0, 0, 50000},
        {"N1MSG-5", "messenger", 4, 10, 0, 0, 0, 35000},
        {"DIGI1", "digi", 22, 80, 0, 0, 310, 55000},
        {"KB3BAL-11", "balloon", 35, 170, 30, 60, 18000, 30000},
    };
    for (const Def& d : defs) {
        SimStation s;
        s.call = QString::fromLatin1(d.call);
        s.kind = QString::fromLatin1(d.kind);
        geo::destination(m_homeLat, m_homeLon, d.bearing, d.distKm, &s.lat, &s.lon);
        s.speedKmh = d.speed;
        s.courseDeg = d.course;
        s.altitudeM = d.altM;
        s.intervalMs = d.interval;
        s.nextTxMs = 0;
        s.amplitude = float(std::clamp(0.45 * 10.0 / (d.distKm + 10.0), 0.06, 0.4));
        s.freqErr = m_rng.uniform(-1500, 1500);
        m_stations.append(s);
    }
    // MeshCore nodes: two share their position, one does not
    const struct {
        int type;
        const char* name;
        double distKm, bearing;
        bool pos;
        int hops, interval;
        float amp;
    } mcDefs[] = {{2, "Hilltop RPT", 9, 15, true, 0, 50000, 0.22f},
                  {1, "Sam's T-Deck", 4, 300, true, 1, 65000, 0.15f},
                  {3, "Club Room", 17, 210, false, 2, 80000, 0.08f}};
    for (const auto& d : mcDefs) {
        SimMeshcoreNode n;
        n.publicKey.resize(32);
        for (char& c : n.publicKey)
            c = char(m_rng.next() & 0xFF);
        n.nodeType = d.type;
        n.name = QString::fromUtf8(d.name);
        geo::destination(m_homeLat, m_homeLon, d.bearing, d.distKm, &n.lat, &n.lon);
        n.sharesPosition = d.pos;
        n.hops = d.hops;
        n.intervalMs = d.interval;
        n.amplitude = d.amp;
        n.ppm = m_rng.uniform(-15, 15);
        m_meshcoreNodes.append(n);
    }
    const struct {
        quint32 id;
        int hops, interval;
        float amp;
        const char *longName, *shortName;
        double distKm, bearing;
        bool priv;
    } meshDefs[] = {{0xa1c4e7d2u, 0, 45000, 0.25f, "Ridge Repeater", "RDGE", 6, 40, false},
                    {0x3f02b9a8u, 1, 70000, 0.12f, "Trail Hiker", "HIKE", 14, 250, false},
                    {0xd6e15c03u, 2, 90000, 0.07f, "Cabin Base", "CABN", 22, 160, true}};
    for (const auto& d : meshDefs) {
        SimMeshNode n;
        n.id = d.id;
        n.hopsAway = d.hops;
        n.intervalMs = d.interval;
        n.amplitude = d.amp;
        n.ppm = m_rng.uniform(-15, 15);
        n.longName = QString::fromLatin1(d.longName);
        n.shortName = QString::fromLatin1(d.shortName);
        geo::destination(m_homeLat, m_homeLon, d.bearing, d.distKm, &n.lat, &n.lon);
        n.privateChannel = d.priv;
        m_meshNodes.append(n);
    }
    const char* prefixes[] = {"SDR", "NEO", "SKY", "ZAP", "AXL", "VEC"};
    for (int i = 0; i < 10; ++i) {
        SimAircraft a;
        if (i >= 8) {
            // two military aircraft: US military address block, military callsigns
            a.icao = 0xAE0000u + uint32_t(m_rng.next() % 0xFFFF);
            a.callsign = QStringLiteral("%1%2").arg(i == 8 ? QStringLiteral("RCH") : QStringLiteral("PAT")).arg(100 + int(m_rng.next() % 900));
        } else {
            a.icao = 0xA00000u + uint32_t(m_rng.next() % 0xDF7C7);   // US civil (N-number) range
            a.callsign = QStringLiteral("%1%2").arg(QString::fromLatin1(prefixes[i % 6])).arg(100 + int(m_rng.next() % 900));
        }
        respawn(a, false);
        a.nextSquitter = m_rng.uniform(0, 0.5);
        a.nextIdent = m_rng.uniform(0, 5);
        a.nextVelocity = m_rng.uniform(0, 0.5);
        m_aircraft.append(a);
    }
    // two helicopters (emitter category A7): a civil air ambulance and an army one
    for (int i = 0; i < 2; ++i) {
        SimAircraft a;
        a.category = 7;
        a.icao = i == 0 ? 0xA00000u + uint32_t(m_rng.next() % 0xDF7C7) : 0xAE0000u + uint32_t(m_rng.next() % 0xFFFF);
        a.callsign = QStringLiteral("%1%2").arg(i == 0 ? QStringLiteral("LIFE") : QStringLiteral("ARMY")).arg(10 + int(m_rng.next() % 90));
        respawn(a, false);
        a.nextSquitter = m_rng.uniform(0, 0.5);
        a.nextIdent = m_rng.uniform(0, 5);
        a.nextVelocity = m_rng.uniform(0, 0.5);
        m_aircraft.append(a);
    }
}

void SimWorld::respawn(SimAircraft& a, bool atEdge)
{
    const double brg = m_rng.uniform(0, 360);
    const double dist = atEdge ? 180.0 : m_rng.uniform(10, 150);
    geo::destination(m_homeLat, m_homeLon, brg, dist, &a.lat, &a.lon);
    // head roughly across the area
    a.trackDeg = std::fmod(brg + 180.0 + m_rng.uniform(-50, 50) + 360.0, 360.0);
    a.speedKt = m_rng.uniform(220, 480);
    a.altitudeFt = std::round(m_rng.uniform(3000, 39000) / 100.0) * 100.0;
    if (a.category == 7) {   // helicopters: low, slow and close by
        geo::destination(m_homeLat, m_homeLon, brg, atEdge ? 70.0 : m_rng.uniform(5, 50), &a.lat, &a.lon);
        a.speedKt = m_rng.uniform(90, 140);
        a.altitudeFt = std::round(m_rng.uniform(500, 3000) / 100.0) * 100.0;
    }
    const double r = m_rng.uniform();
    a.vrateFpm = a.category == 7 || r < 0.6 ? 0 : (r < 0.8 ? 1500 : -1200);
}

void SimWorld::moveAircraft(SimAircraft& a, double dt)
{
    const double distKm = a.speedKt * 1.852 * dt / 3600.0;
    geo::destination(a.lat, a.lon, a.trackDeg, distKm, &a.lat, &a.lon);
    const double floorFt = a.category == 7 ? 300.0 : 1500.0;
    a.altitudeFt = std::clamp(a.altitudeFt + a.vrateFpm * dt / 60.0, floorFt, 41000.0);
    if (a.altitudeFt >= 41000 || a.altitudeFt <= floorFt)
        a.vrateFpm = 0;
    if (geo::distanceKm(m_homeLat, m_homeLon, a.lat, a.lon) > (a.category == 7 ? 80.0 : 200.0))
        respawn(a, true);
}

QByteArray SimWorld::makeAprsInfo(SimStation& s, qint64 nowMs, QString* dest)
{
    *dest = QStringLiteral("APSDRI");
    const int n = s.seq++;
    if (s.kind == QLatin1String("fixed")) {
        if (n % 3 == 2)
            return QByteArray(">SDRInt simulated station, monitoring 144.39");
        return "=" + aprsUncompressedPosition(s.lat, s.lon, '/', '-') + "PHG2360/SDRInt sim home station";
    }
    if (s.kind == QLatin1String("mobile")) {
        const double spdKt = s.speedKmh / 1.852;
        return "!" + aprsCompressedPosition(s.lat, s.lon, '/', '>', s.courseDeg, spdKt) + "Mobile on patrol";
    }
    if (s.kind == QLatin1String("mice")) {
        return aprsMicE(s.lat, s.lon, s.speedKmh / 1.852, s.courseDeg, '/', 'k', int(s.altitudeM), dest)
               + "Truck en route";
    }
    if (s.kind == QLatin1String("weather")) {
        const double t = 55 + 12 * std::sin(nowMs / 3.6e6);
        const int wind = int(m_rng.uniform(0, 18));
        const int dir = int(m_rng.uniform(180, 260));
        const int hum = int(m_rng.uniform(40, 80));
        const int baro = int(m_rng.uniform(10080, 10220));
        return "@" + zuluStamp(nowMs) + aprsUncompressedPosition(s.lat, s.lon, '/', '_')
               + QStringLiteral("%1/%2g%3t%4r000p000P000h%5b%6SDRInt WX")
                     .arg(dir, 3, 10, QLatin1Char('0'))
                     .arg(wind, 3, 10, QLatin1Char('0'))
                     .arg(wind + 5, 3, 10, QLatin1Char('0'))
                     .arg(int(t), 3, 10, QLatin1Char('0'))
                     .arg(hum % 100, 2, 10, QLatin1Char('0'))
                     .arg(baro, 5, 10, QLatin1Char('0'))
                     .toLatin1();
    }
    if (s.kind == QLatin1String("object")) {
        double olat, olon;
        geo::destination(s.lat, s.lon, 45, 3.0, &olat, &olon);
        if (n % 2 == 0)
            return ";NET-CTRL *" + zuluStamp(nowMs) + aprsUncompressedPosition(olat, olon, '/', 'r') + "Net control 146.520";
        geo::destination(s.lat, s.lon, 135, 5.0, &olat, &olon);
        return ")AIDSTN!" + aprsUncompressedPosition(olat, olon, '/', '+') + "First aid";
    }
    if (s.kind == QLatin1String("messenger")) {
        if (n % 2 == 0)
            return QStringLiteral(":W1SDR    :Sim message number %1{%2").arg(n / 2 + 1).arg(n % 100).toLatin1();
        return QStringLiteral(":W1SDR    :ack%1").arg(n % 100).toLatin1();
    }
    if (s.kind == QLatin1String("digi")) {
        if (n % 2 == 1)
            return QStringLiteral("T#%1,%2,%3,%4,%5,%6,01101001")
                .arg(n % 1000, 3, 10, QLatin1Char('0'))
                .arg(int(m_rng.uniform(120, 140)))
                .arg(int(m_rng.uniform(0, 255)))
                .arg(int(m_rng.uniform(60, 80)))
                .arg(int(m_rng.uniform(0, 255)))
                .arg(int(m_rng.uniform(0, 255)))
                .toLatin1();
        return "!" + aprsUncompressedPosition(s.lat, s.lon, '/', '#') + "PHG5132/W2 digipeater";
    }
    // balloon
    return "!" + aprsCompressedPosition(s.lat, s.lon, '/', 'O', s.courseDeg, s.speedKmh / 1.852)
           + QStringLiteral("/A=%1 Balloon").arg(int(s.altitudeM / 0.3048), 6, 10, QLatin1Char('0')).toLatin1();
}

QList<AprsTx> SimWorld::aprsTransmissions(qint64 fromMs, qint64 toMs)
{
    QMutexLocker l(&m_mutex);
    QList<AprsTx> out;
    for (SimStation& s : m_stations) {
        if (s.nextTxMs == 0)
            s.nextTxMs = fromMs + qint64(m_rng.uniform(500, s.intervalMs * m_intervalScale));
        if (s.nextTxMs >= toMs)
            continue;
        if (s.nextTxMs < fromMs - 60000)
            s.nextTxMs = fromMs;   // long pause (not monitoring): do not burst
        // move mobile stations since their last transmission
        if (s.speedKmh > 0) {
            const double dt = s.intervalMs * m_intervalScale / 1000.0;
            geo::destination(s.lat, s.lon, s.courseDeg, s.speedKmh * dt / 3600.0, &s.lat, &s.lon);
            s.courseDeg = std::fmod(s.courseDeg + m_rng.uniform(-20, 20) + 360.0, 360.0);
            if (geo::distanceKm(m_homeLat, m_homeLon, s.lat, s.lon) > 40)
                s.courseDeg = geo::bearingDeg(s.lat, s.lon, m_homeLat, m_homeLon);
        }
        QString dest;
        const QByteArray info = makeAprsInfo(s, s.nextTxMs, &dest);
        QStringList path{QStringLiteral("WIDE1-1"), QStringLiteral("WIDE2-1")};
        const QString src = s.kind == QLatin1String("object") ? QStringLiteral("N1OBJ") : s.call;
        AprsTx tx;
        tx.startMs = s.nextTxMs;
        tx.frame = aprs::buildAx25Ui(src, dest, path, info);
        tx.freqErrorHz = s.freqErr;
        tx.amplitude = s.amplitude;
        tx.tnc2 = src + QLatin1Char('>') + dest + QStringLiteral(",WIDE1-1,WIDE2-1:") + QString::fromLatin1(info);
        out.append(tx);
        s.nextTxMs += qint64(s.intervalMs * m_intervalScale * m_rng.uniform(0.8, 1.2));
    }
    std::sort(out.begin(), out.end(), [](const AprsTx& a, const AprsTx& b) { return a.startMs < b.startMs; });
    return out;
}

QList<ModesTx> SimWorld::modesTransmissions(double fromSec, double toSec)
{
    QMutexLocker l(&m_mutex);
    QList<ModesTx> out;
    if (m_lastMoveSec < 0 || toSec - m_lastMoveSec > 10)
        m_lastMoveSec = fromSec;
    const double dt = toSec - m_lastMoveSec;
    m_lastMoveSec = toSec;
    for (SimAircraft& a : m_aircraft) {
        moveAircraft(a, dt);
        const double distKm = geo::distanceKm(m_homeLat, m_homeLon, a.lat, a.lon);
        const float amp = float(std::clamp(0.9 * 25.0 / (distKm + 25.0), 0.05, 0.7));
        auto due = [&](double& next, double period) {
            if (next < fromSec - 2.0)
                next = fromSec + m_rng.uniform(0, period);
            if (next >= toSec)
                return false;
            return true;
        };
        while (due(a.nextSquitter, 0.5)) {
            uint32_t la, lo;
            adsb::cpr::encode(a.lat, a.lon, a.oddNext, &la, &lo);
            out.append({a.nextSquitter, adsb::buildAirbornePosition(a.icao, int(a.altitudeFt), a.oddNext, la, lo), amp});
            a.oddNext = !a.oddNext;
            a.nextSquitter += m_rng.uniform(0.4, 0.6);
        }
        while (due(a.nextVelocity, 0.5)) {
            out.append({a.nextVelocity, adsb::buildVelocity(a.icao, a.speedKt, a.trackDeg, int(a.vrateFpm)), amp});
            a.nextVelocity += m_rng.uniform(0.4, 0.6);
        }
        while (due(a.nextIdent, 5.0)) {
            out.append({a.nextIdent, adsb::buildIdentification(a.icao, a.callsign, a.category), amp});
            a.nextIdent += m_rng.uniform(4.8, 5.2);
        }
    }
    std::sort(out.begin(), out.end(), [](const ModesTx& a, const ModesTx& b) { return a.tSec < b.tSec; });
    return out;
}

void SimWorld::setMeshcore(double freqHz, int sf, double bandwidthHz)
{
    QMutexLocker l(&m_mutex);
    m_meshcoreFreq = freqHz;
    m_meshcoreSf = sf;
    m_meshcoreBw = bandwidthHz;
}

double SimWorld::meshcoreFrequency() const
{
    QMutexLocker l(&m_mutex);
    return m_meshcoreFreq;
}

int SimWorld::meshcoreSf() const
{
    QMutexLocker l(&m_mutex);
    return m_meshcoreSf;
}

double SimWorld::meshcoreBandwidth() const
{
    QMutexLocker l(&m_mutex);
    return m_meshcoreBw;
}

QList<MeshTx> SimWorld::meshcoreTransmissions(qint64 fromMs, qint64 toMs)
{
    QMutexLocker l(&m_mutex);
    QList<MeshTx> out;
    for (SimMeshcoreNode& n : m_meshcoreNodes) {
        if (n.nextTxMs == 0)
            n.nextTxMs = fromMs + qint64(m_rng.uniform(500, n.intervalMs * m_intervalScale));
        if (n.nextTxMs >= toMs)
            continue;
        if (n.nextTxMs < fromMs - 60000)
            n.nextTxMs = fromMs;
        MeshTx tx;
        tx.startMs = n.nextTxMs;
        QByteArray f = lora::meshcoreTestAdvert(n.publicKey, quint32(tx.startMs / 1000), n.nodeType,
                                                n.sharesPosition ? std::optional<double>(n.lat) : std::nullopt,
                                                n.sharesPosition ? std::optional<double>(n.lon) : std::nullopt, n.name);
        // flooded through n repeaters: each adds its hash to the path
        if (n.hops > 0) {
            QByteArray path;
            for (int h = 0; h < n.hops; ++h)
                path.append(char(0x10 + h * 0x21));
            f[1] = char(n.hops);
            f.insert(2, path);
        }
        tx.frame = f;
        tx.ppm = n.ppm;
        tx.amplitude = n.amplitude;
        out.append(tx);
        n.nextTxMs += qint64(n.intervalMs * m_intervalScale * m_rng.uniform(0.8, 1.2));
    }
    std::sort(out.begin(), out.end(), [](const MeshTx& a, const MeshTx& b) { return a.startMs < b.startMs; });
    return out;
}

void SimWorld::setMesh(double freqHz, const QString& preset)
{
    QMutexLocker l(&m_mutex);
    m_meshFreq = freqHz;
    m_meshPreset = preset;
}

double SimWorld::meshFrequency() const
{
    QMutexLocker l(&m_mutex);
    return m_meshFreq;
}

QString SimWorld::meshPreset() const
{
    QMutexLocker l(&m_mutex);
    return m_meshPreset;
}

QList<MeshTx> SimWorld::meshTransmissions(qint64 fromMs, qint64 toMs)
{
    QMutexLocker l(&m_mutex);
    QList<MeshTx> out;
    for (SimMeshNode& n : m_meshNodes) {
        if (n.nextTxMs == 0)
            n.nextTxMs = fromMs + qint64(m_rng.uniform(500, n.intervalMs * m_intervalScale));
        if (n.nextTxMs >= toMs)
            continue;
        if (n.nextTxMs < fromMs - 60000)
            n.nextTxMs = fromMs;
        MeshTx tx;
        tx.startMs = n.nextTxMs;
        const quint32 pid = quint32(m_rng.next());
        const int hopLimit = std::max(0, n.hopStart - n.hopsAway);
        // real Meshtastic content, encrypted like a radio does: node info,
        // position, battery telemetry and now and then a text message
        lora::MeshChannelKey ch;
        if (n.privateChannel) {
            ch.name = QString::fromLatin1(kSimPrivateChannelName);
            ch.psk = *lora::meshParsePskText(QString::fromLatin1(kSimPrivateChannelKey));
        } else {
            ch.name = m_meshPreset;      // the public default channel of this preset
            ch.psk = QByteArray(1, '\x01');
        }
        const quint32 now = quint32(tx.startMs / 1000);
        int port;
        QByteArray payload;
        switch (n.seq++ % 4) {
        case 0:
            port = lora::PortNodeInfo;
            payload = lora::encodeMeshUser(QStringLiteral("!%1").arg(n.id, 8, 16, QLatin1Char('0')), n.longName,
                                           n.shortName, 7 /* T-Echo */);
            break;
        case 1:
            port = lora::PortPosition;
            payload = lora::encodeMeshPosition(n.lat, n.lon, 120 + int(m_rng.uniform(0, 40)), now);
            break;
        case 2:
            port = lora::PortTelemetry;
            payload = lora::encodeMeshDeviceMetrics(60 + int(m_rng.uniform(0, 40)), 3.9, now % 86400);
            break;
        default:
            port = lora::PortText;
            payload = QStringLiteral("Hello from %1 (SDRInt simulator)").arg(n.shortName).toUtf8();
            break;
        }
        tx.frame = meshtasticPacket(n.id, 0xFFFFFFFFu, pid, hopLimit, n.hopStart, ch, port, payload);
        tx.ppm = n.ppm;
        tx.amplitude = n.amplitude;
        out.append(tx);
        n.nextTxMs += qint64(n.intervalMs * m_intervalScale * m_rng.uniform(0.8, 1.2));
    }
    std::sort(out.begin(), out.end(), [](const MeshTx& a, const MeshTx& b) { return a.startMs < b.startMs; });
    return out;
}

QList<SimMeshNode> SimWorld::meshNodes() const
{
    QMutexLocker l(&m_mutex);
    return m_meshNodes;
}

QList<SimMeshcoreNode> SimWorld::meshcoreNodes() const
{
    QMutexLocker l(&m_mutex);
    return m_meshcoreNodes;
}

QList<SimStation> SimWorld::stations() const
{
    QMutexLocker l(&m_mutex);
    return m_stations;
}

QList<SimAircraft> SimWorld::aircraft() const
{
    QMutexLocker l(&m_mutex);
    return m_aircraft;
}

} // namespace sdrint::sim
