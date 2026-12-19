// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// APRS information field parser written from the APRS 1.0.1 protocol
// specification (plus the 1.1/1.2 addenda for Mic-E and messages).
#include "aprs/aprs_parser.h"

#include <QJsonArray>
#include <cmath>

namespace sdrint::aprs {

namespace {

constexpr double kKnotsToKmh = 1.852;
constexpr double kFtToM = 0.3048;

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool allDigits(const QByteArray& s, int from, int n, bool allowSpace = false)
{
    if (from + n > s.size())
        return false;
    for (int i = from; i < from + n; ++i) {
        const char c = s[i];
        if (!(isDigit(c) || (allowSpace && c == ' ')))
            return false;
    }
    return true;
}

QString latin(const QByteArray& b) { return QString::fromLatin1(b); }

// Extract "/A=dddddd" altitude (feet) from a comment and remove it.
void extractAltitude(Packet& p)
{
    const int i = p.comment.indexOf(QLatin1String("/A="));
    if (i < 0 || i + 9 > p.comment.size())
        return;
    bool ok = false;
    const double ft = p.comment.mid(i + 3, 6).toDouble(&ok);
    if (!ok)
        return;
    p.altitudeFt = ft;
    p.comment.remove(i, 9);
    p.comment = p.comment.trimmed();
}

// Parse weather fields "gXXXtXXXrXXX..." starting at s[pos]; returns the index
// of the first unparsed character.
int parseWeatherFields(const QByteArray& s, int pos, QMap<QString, double>& wx)
{
    struct Key {
        char k;
        int width;
        const char* name;
        double scale;
    };
    static const Key keys[] = {
        {'c', 3, "wind_dir_deg", 1.0},     {'s', 3, "wind_speed_mph", 1.0},
        {'g', 3, "wind_gust_mph", 1.0},    {'t', 3, "temp_f", 1.0},
        {'r', 3, "rain_1h_in", 0.01},      {'p', 3, "rain_24h_in", 0.01},
        {'P', 3, "rain_midnight_in", 0.01},{'h', 2, "humidity_pct", 1.0},
        {'b', 5, "pressure_mbar", 0.1},    {'L', 3, "luminosity_wm2", 1.0},
        {'l', 3, "luminosity_wm2", 1.0},   {'#', 3, "rain_raw", 1.0},
    };
    while (pos < s.size()) {
        const Key* found = nullptr;
        for (const Key& k : keys)
            if (s[pos] == k.k) {
                found = &k;
                break;
            }
        if (!found)
            break;
        int width = found->width;
        if (found->k == 'b' && pos + 1 + width > s.size())
            width = s.size() - pos - 1;
        if (pos + 1 + width > s.size())
            break;
        const QByteArray field = s.mid(pos + 1, width);
        bool valid = true;
        for (char c : field)
            if (!(isDigit(c) || c == '.' || c == ' ' || c == '-'))
                valid = false;
        if (!valid)
            break;
        bool ok = false;
        double v = field.trimmed().toDouble(&ok);
        if (ok && !field.contains('.')) {
            v *= found->scale;
            if (found->k == 'h' && v == 0)
                v = 100;   // "h00" means 100 %
            if (found->k == 'l')
                v += 1000;
            wx.insert(QString::fromLatin1(found->name), v);
        }
        pos += 1 + width;
    }
    return pos;
}

// Parses an uncompressed or compressed position at info[pos]; on success
// fills the packet and returns the index just past the symbol code.
int parsePosition(const QByteArray& info, int pos, Packet& p)
{
    if (pos >= info.size())
        return -1;
    const char first = info[pos];
    if (isDigit(first) || first == ' ') {
        if (pos + 19 > info.size())
            return -1;
        int amb = 0;
        auto lat = parseUncompressedLat(info.mid(pos, 8), &amb);
        auto lon = parseUncompressedLon(info.mid(pos + 9, 9));
        if (!lat || !lon)
            return -1;
        p.lat = lat;
        p.lon = lon;
        p.ambiguity = amb;
        p.symbolTable = QLatin1Char(info[pos + 8]);
        p.symbolCode = QLatin1Char(info[pos + 18]);
        int end = pos + 19;
        // data extension: course/speed "ddd/sss"
        if (end + 7 <= info.size() && info[end + 3] == '/' && allDigits(info, end, 3)
            && allDigits(info, end + 4, 3) && p.symbolCode != QLatin1Char('_')) {
            const int crs = info.mid(end, 3).toInt();
            const int spd = info.mid(end + 4, 3).toInt();
            if (crs > 0 && crs <= 360)
                p.courseDeg = crs == 360 ? 0 : crs;
            p.speedKnots = spd;
            end += 7;
        }
        return end;
    }
    // compressed: table, 4 lat, 4 lon, code, c, s, T
    const bool tableOk = first == '/' || first == '\\' || (first >= 'A' && first <= 'Z')
                         || (first >= 'a' && first <= 'j');
    if (!tableOk || pos + 13 > info.size())
        return -1;
    const char* d = info.constData() + pos;
    for (int i = 1; i <= 8; ++i)
        if (d[i] < '!' || d[i] > '{')
            return -1;
    const int y = base91(d + 1, 4);
    const int x = base91(d + 5, 4);
    p.lat = 90.0 - y / 380926.0;
    p.lon = -180.0 + x / 190463.0;
    p.compressed = true;
    p.symbolTable = QLatin1Char(first >= 'a' && first <= 'j' ? char('0' + (first - 'a')) : first);
    p.symbolCode = QLatin1Char(d[9]);
    const char c = d[10], s = d[11], t = d[12];
    if (c != ' ') {
        const int ctype = (t - 33);
        if (((ctype >> 3) & 0x3) == 2) {          // GGA source: altitude
            const int cs = (c - 33) * 91 + (s - 33);
            p.altitudeFt = std::pow(1.002, cs);
        } else if (c >= '!' && c <= 'z') {        // course / speed
            const int crs = (c - 33) * 4;
            if (crs > 0)
                p.courseDeg = crs >= 360 ? crs - 360 : crs;
            p.speedKnots = std::pow(1.08, s - 33) - 1.0;
        }
    }
    return pos + 13;
}

void finishComment(Packet& p, const QByteArray& info, int pos)
{
    if (pos >= 0 && pos < info.size())
        p.comment = latin(info.mid(pos)).trimmed();
    extractAltitude(p);
}

void parseWeatherPosition(Packet& p, const QByteArray& info, int pos)
{
    // weather report attached to a position: starts with ddd/sss wind
    if (pos + 7 <= info.size() && info[pos + 3] == '/') {
        bool okd = false, oks = false;
        const double dir = info.mid(pos, 3).toDouble(&okd);
        const double spd = info.mid(pos + 4, 3).toDouble(&oks);
        if (okd)
            p.weather.insert(QStringLiteral("wind_dir_deg"), dir);
        if (oks)
            p.weather.insert(QStringLiteral("wind_speed_mph"), spd);
        pos += 7;
    }
    pos = parseWeatherFields(info, pos, p.weather);
    finishComment(p, info, pos);
}

void parseMicE(Packet& p, const QByteArray& info)
{
    p.type = PacketType::MicE;
    QString dest = p.destination.section(QLatin1Char('-'), 0, 0);
    if (dest.size() < 6 || info.size() < 9) {
        p.error = QStringLiteral("Mic-E packet too short");
        return;
    }
    const QByteArray d = dest.left(6).toLatin1();
    QByteArray digits(6, '0');
    int msgBits[3] = {0, 0, 0};
    bool custom = false;
    int ambiguity = 0;
    for (int i = 0; i < 6; ++i) {
        const char c = d[i];
        int bit = 0;
        if (c >= '0' && c <= '9') {
            digits[i] = c;
        } else if (c >= 'A' && c <= 'J') {
            digits[i] = char('0' + (c - 'A'));
            bit = 1;
            custom = true;
        } else if (c == 'K') {
            digits[i] = '0';
            ++ambiguity;
            bit = 1;
            custom = true;
        } else if (c == 'L') {
            digits[i] = '0';
            ++ambiguity;
        } else if (c >= 'P' && c <= 'Y') {
            digits[i] = char('0' + (c - 'P'));
            bit = 1;
        } else if (c == 'Z') {
            digits[i] = '0';
            ++ambiguity;
            bit = 1;
        } else {
            p.error = QStringLiteral("invalid Mic-E destination");
            return;
        }
        if (i < 3)
            msgBits[i] = bit;
    }
    const bool north = d[3] >= 'P' && d[3] <= 'Z';
    const bool lonOffset = d[4] >= 'P' && d[4] <= 'Z';
    const bool west = d[5] >= 'P' && d[5] <= 'Z';
    const int latDeg = (digits[0] - '0') * 10 + (digits[1] - '0');
    const double latMin = (digits[2] - '0') * 10 + (digits[3] - '0') + ((digits[4] - '0') * 10 + (digits[5] - '0')) / 100.0;
    double lat = latDeg + latMin / 60.0;
    if (!north)
        lat = -lat;

    const unsigned char* b = reinterpret_cast<const unsigned char*>(info.constData()) + 1;
    int lonDeg = b[0] - 28;
    if (lonOffset)
        lonDeg += 100;
    if (lonDeg >= 180 && lonDeg <= 189)
        lonDeg -= 80;
    else if (lonDeg >= 190 && lonDeg <= 199)
        lonDeg -= 190;
    int lonMin = b[1] - 28;
    if (lonMin >= 60)
        lonMin -= 60;
    const int lonHun = b[2] - 28;
    double lon = lonDeg + (lonMin + lonHun / 100.0) / 60.0;
    if (west)
        lon = -lon;
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180 || lonHun < 0 || lonHun > 99) {
        p.error = QStringLiteral("Mic-E position out of range");
        return;
    }
    p.lat = lat;
    p.lon = lon;
    p.ambiguity = ambiguity;

    const int sp = b[3] - 28, dc = b[4] - 28, se = b[5] - 28;
    int speed = sp * 10 + dc / 10;
    int course = (dc % 10) * 100 + se;
    if (speed >= 800)
        speed -= 800;
    if (course >= 400)
        course -= 400;
    p.speedKnots = speed;
    if (course > 0 && course <= 360)
        p.courseDeg = course == 360 ? 0 : course;
    p.symbolCode = QLatin1Char(char(b[6]));
    p.symbolTable = QLatin1Char(char(b[7]));

    const int msg = (msgBits[0] << 2) | (msgBits[1] << 1) | msgBits[2];
    static const char* stdMsgs[8] = {"Emergency", "Priority",   "Special",    "Committed",
                                     "Returning", "In Service", "En Route",   "Off Duty"};
    if (msg == 0)
        p.micEMessage = QStringLiteral("Emergency");
    else if (custom)
        p.micEMessage = QStringLiteral("Custom-%1").arg(7 - msg);
    else
        p.micEMessage = QString::fromLatin1(stdMsgs[msg]);

    QByteArray rest = info.mid(9);
    // altitude: "xxx}" base-91 metres + 10000, optionally after one type byte
    for (int off = 0; off <= 1; ++off) {
        if (rest.size() >= off + 4 && rest[off + 3] == '}') {
            bool valid = true;
            for (int i = 0; i < 3; ++i)
                if (rest[off + i] < '!' || rest[off + i] > '{')
                    valid = false;
            if (valid) {
                const int m = base91(rest.constData() + off, 3) - 10000;
                p.altitudeFt = m / kFtToM;
                rest.remove(off, 4);
                break;
            }
        }
    }
    if (!rest.isEmpty() && (rest[0] == '>' || rest[0] == ']' || rest[0] == '`' || rest[0] == '\''))
        rest.remove(0, 1);   // radio type indicator
    p.comment = latin(rest).trimmed();
    extractAltitude(p);
}

void parseMessage(Packet& p, const QByteArray& info)
{
    p.type = PacketType::Message;
    if (info.size() < 11 || info[10] != ':') {
        p.error = QStringLiteral("malformed message");
        p.type = PacketType::Other;
        return;
    }
    p.addressee = latin(info.mid(1, 9)).trimmed();
    QString text = latin(info.mid(11));
    const int brace = text.lastIndexOf(QLatin1Char('{'));
    if (brace >= 0) {
        p.messageId = text.mid(brace + 1).trimmed();
        text.truncate(brace);
    }
    if (text.startsWith(QLatin1String("ack")) && text.size() <= 8) {
        p.isAck = true;
        p.messageId = text.mid(3).trimmed();
    } else if (text.startsWith(QLatin1String("rej")) && text.size() <= 8) {
        p.isReject = true;
        p.messageId = text.mid(3).trimmed();
    }
    p.messageText = text;
}

void parseTelemetry(Packet& p, const QByteArray& info)
{
    p.type = PacketType::Telemetry;
    // T#sss,a1,a2,a3,a4,a5,bbbbbbbb
    QByteArray body = info.mid(1);
    if (body.startsWith('#'))
        body.remove(0, 1);
    const QList<QByteArray> parts = body.split(',');
    if (parts.isEmpty()) {
        p.error = QStringLiteral("malformed telemetry");
        return;
    }
    bool ok = false;
    p.telemetrySeq = parts[0].trimmed().toInt(&ok);
    if (!ok)
        p.telemetrySeq = -1;
    for (int i = 1; i < parts.size() && i <= 5; ++i) {
        const double v = parts[i].trimmed().toDouble(&ok);
        p.telemetryAnalog.append(ok ? v : std::nan(""));
    }
    if (parts.size() > 6) {
        QByteArray bits = parts[6].left(8);
        p.telemetryBits = latin(bits);
        p.comment = latin(parts[6].mid(8)).trimmed();
    }
}

void parseInto(Packet& p)
{
    const QByteArray& info = p.info;
    if (info.isEmpty()) {
        p.type = PacketType::Other;
        p.error = QStringLiteral("empty information field");
        return;
    }
    const char dti = info[0];
    switch (dti) {
    case '!':
    case '=': {
        p.type = PacketType::Position;
        p.messaging = dti == '=';
        const int end = parsePosition(info, 1, p);
        if (end < 0) {
            p.type = PacketType::Other;
            p.error = QStringLiteral("unparseable position");
            return;
        }
        if (p.symbolCode == QLatin1Char('_'))
            parseWeatherPosition(p, info, end);
        else
            finishComment(p, info, end);
        return;
    }
    case '/':
    case '@': {
        p.type = PacketType::Position;
        p.messaging = dti == '@';
        p.timestamp = latin(info.mid(1, 7));
        const int end = parsePosition(info, 8, p);
        if (end < 0) {
            p.type = PacketType::Other;
            p.error = QStringLiteral("unparseable position");
            return;
        }
        if (p.symbolCode == QLatin1Char('_'))
            parseWeatherPosition(p, info, end);
        else
            finishComment(p, info, end);
        return;
    }
    case ';': {
        p.type = PacketType::Object;
        if (info.size() < 18 + 13) {
            p.error = QStringLiteral("object too short");
            p.type = PacketType::Other;
            return;
        }
        p.objectName = latin(info.mid(1, 9)).trimmed();
        p.alive = info[10] == '*';
        p.timestamp = latin(info.mid(11, 7));
        const int end = parsePosition(info, 18, p);
        if (end < 0) {
            p.error = QStringLiteral("object without a valid position");
            return;
        }
        if (p.symbolCode == QLatin1Char('_'))
            parseWeatherPosition(p, info, end);
        else
            finishComment(p, info, end);
        return;
    }
    case ')': {
        p.type = PacketType::Item;
        int i = 1;
        while (i < info.size() && i <= 10 && info[i] != '!' && info[i] != '_')
            ++i;
        if (i >= info.size() || i < 4) {
            p.error = QStringLiteral("malformed item");
            p.type = PacketType::Other;
            return;
        }
        p.objectName = latin(info.mid(1, i - 1)).trimmed();
        p.alive = info[i] == '!';
        const int end = parsePosition(info, i + 1, p);
        if (end < 0) {
            p.error = QStringLiteral("item without a valid position");
            return;
        }
        finishComment(p, info, end);
        return;
    }
    case '`':
    case '\'':
    case 0x1c:
    case 0x1d:
        parseMicE(p, info);
        return;
    case ':':
        parseMessage(p, info);
        return;
    case '>': {
        p.type = PacketType::Status;
        QByteArray s = info.mid(1);
        if (s.size() >= 7 && allDigits(s, 0, 6) && (s[6] == 'z' || s[6] == '/' || s[6] == 'h')) {
            p.timestamp = latin(s.left(7));
            s.remove(0, 7);
        }
        p.status = latin(s).trimmed();
        return;
    }
    case 'T':
        if (info.size() > 1 && info[1] == '#') {
            parseTelemetry(p, info);
            return;
        }
        break;
    case '_': {
        p.type = PacketType::Weather;
        if (info.size() >= 9 && allDigits(info, 1, 8))
            p.timestamp = latin(info.mid(1, 8));
        int pos = p.timestamp.isEmpty() ? 1 : 9;
        pos = parseWeatherFields(info, pos, p.weather);
        finishComment(p, info, pos);
        return;
    }
    case '}': {
        auto inner = parseTnc2(info.mid(1));
        if (inner) {
            const QString via = p.source;
            p = *inner;
            p.error = QStringLiteral("third-party via %1").arg(via);
            return;
        }
        p.type = PacketType::Other;
        p.error = QStringLiteral("malformed third-party packet");
        return;
    }
    default:
        break;
    }
    // A '!' position may appear up to 40 characters into the field.
    const int bang = info.indexOf('!');
    if (bang > 0 && bang <= 40) {
        Packet q = p;
        const int end = parsePosition(info, bang + 1, q);
        if (end > 0) {
            q.type = PacketType::Position;
            finishComment(q, info, end);
            p = q;
            return;
        }
    }
    p.type = PacketType::Other;
    p.comment = latin(info).trimmed();
}

QString fmtCoord(double v, bool isLat)
{
    const QChar h = isLat ? (v >= 0 ? QLatin1Char('N') : QLatin1Char('S'))
                          : (v >= 0 ? QLatin1Char('E') : QLatin1Char('W'));
    return QStringLiteral("%1%2").arg(std::fabs(v), 0, 'f', 4).arg(h);
}

} // namespace

QString packetTypeName(PacketType t)
{
    switch (t) {
    case PacketType::Position: return QStringLiteral("position");
    case PacketType::MicE: return QStringLiteral("mic-e");
    case PacketType::Object: return QStringLiteral("object");
    case PacketType::Item: return QStringLiteral("item");
    case PacketType::Weather: return QStringLiteral("weather");
    case PacketType::Message: return QStringLiteral("message");
    case PacketType::Status: return QStringLiteral("status");
    case PacketType::Telemetry: return QStringLiteral("telemetry");
    case PacketType::ThirdParty: return QStringLiteral("third-party");
    case PacketType::Other: return QStringLiteral("other");
    case PacketType::Unknown: break;
    }
    return QStringLiteral("unknown");
}

int base91(const char* s, int n)
{
    int v = 0;
    for (int i = 0; i < n; ++i)
        v = v * 91 + (static_cast<unsigned char>(s[i]) - 33);
    return v;
}

std::optional<double> parseUncompressedLat(const QByteArray& in, int* ambiguity)
{
    if (in.size() < 8 || in[4] != '.')
        return std::nullopt;
    const char hemi = in[7];
    if (hemi != 'N' && hemi != 'S' && hemi != 'n' && hemi != 's')
        return std::nullopt;
    QByteArray s = in.left(7);
    int amb = 0;
    for (int i = 0; i < 7; ++i) {
        if (i == 4)
            continue;
        if (s[i] == ' ') {
            s[i] = '0';
            ++amb;
        } else if (!isDigit(s[i])) {
            return std::nullopt;
        }
    }
    if (ambiguity)
        *ambiguity = amb;
    const double deg = s.left(2).toDouble();
    const double min = s.mid(2, 5).toDouble();
    if (deg > 90 || min >= 60)
        return std::nullopt;
    double v = deg + min / 60.0;
    if (hemi == 'S' || hemi == 's')
        v = -v;
    return v;
}

std::optional<double> parseUncompressedLon(const QByteArray& in)
{
    if (in.size() < 9 || in[5] != '.')
        return std::nullopt;
    const char hemi = in[8];
    if (hemi != 'E' && hemi != 'W' && hemi != 'e' && hemi != 'w')
        return std::nullopt;
    QByteArray s = in.left(8);
    for (int i = 0; i < 8; ++i) {
        if (i == 5)
            continue;
        if (s[i] == ' ')
            s[i] = '0';
        else if (!isDigit(s[i]))
            return std::nullopt;
    }
    const double deg = s.left(3).toDouble();
    const double min = s.mid(3, 5).toDouble();
    if (deg > 180 || min >= 60)
        return std::nullopt;
    double v = deg + min / 60.0;
    if (hemi == 'W' || hemi == 'w')
        v = -v;
    return v;
}

Packet parse(const QString& source, const QString& destination, const QStringList& path,
             const QByteArray& info)
{
    Packet p;
    p.source = source;
    p.destination = destination;
    p.path = path;
    p.info = info;
    parseInto(p);
    return p;
}

std::optional<Packet> parseTnc2(const QByteArray& lineIn)
{
    QByteArray line = lineIn;
    while (!line.isEmpty() && (line.endsWith('\n') || line.endsWith('\r')))
        line.chop(1);
    const int gt = line.indexOf('>');
    const int colon = line.indexOf(':');
    if (gt <= 0 || colon <= gt)
        return std::nullopt;
    const QString src = latin(line.left(gt));
    const QStringList hdr = latin(line.mid(gt + 1, colon - gt - 1)).split(QLatin1Char(','));
    if (hdr.isEmpty() || hdr[0].isEmpty())
        return std::nullopt;
    return parse(src, hdr[0], hdr.mid(1), line.mid(colon + 1));
}

QJsonObject Packet::toJson() const
{
    QJsonObject o;
    o.insert(QStringLiteral("from"), source);
    o.insert(QStringLiteral("to"), destination);
    o.insert(QStringLiteral("path"), QJsonArray::fromStringList(path));
    o.insert(QStringLiteral("info"), QString::fromLatin1(info));
    o.insert(QStringLiteral("type"), packetTypeName(type));
    if (lat)
        o.insert(QStringLiteral("lat"), *lat);
    if (lon)
        o.insert(QStringLiteral("lon"), *lon);
    if (hasPosition()) {
        o.insert(QStringLiteral("compressed"), compressed);
        if (ambiguity)
            o.insert(QStringLiteral("ambiguity"), ambiguity);
    }
    if (!symbolTable.isNull())
        o.insert(QStringLiteral("symbol"), QString(symbolTable) + symbolCode);
    if (courseDeg)
        o.insert(QStringLiteral("course_deg"), *courseDeg);
    if (speedKnots)
        o.insert(QStringLiteral("speed_knots"), *speedKnots);
    if (altitudeFt)
        o.insert(QStringLiteral("altitude_ft"), *altitudeFt);
    if (messaging)
        o.insert(QStringLiteral("messaging"), true);
    if (!timestamp.isEmpty())
        o.insert(QStringLiteral("timestamp"), timestamp);
    if (!comment.isEmpty())
        o.insert(QStringLiteral("comment"), comment);
    if (!objectName.isEmpty()) {
        o.insert(QStringLiteral("name"), objectName);
        o.insert(QStringLiteral("alive"), alive);
    } else {
        o.insert(QStringLiteral("name"), source);
    }
    if (!micEMessage.isEmpty())
        o.insert(QStringLiteral("mic_e_message"), micEMessage);
    if (!weather.isEmpty()) {
        QJsonObject w;
        for (auto it = weather.cbegin(); it != weather.cend(); ++it)
            w.insert(it.key(), it.value());
        o.insert(QStringLiteral("weather"), w);
    }
    if (type == PacketType::Message) {
        o.insert(QStringLiteral("addressee"), addressee);
        o.insert(QStringLiteral("text"), messageText);
        if (!messageId.isEmpty())
            o.insert(QStringLiteral("msg_id"), messageId);
        if (isAck)
            o.insert(QStringLiteral("ack"), true);
        if (isReject)
            o.insert(QStringLiteral("reject"), true);
    }
    if (type == PacketType::Status)
        o.insert(QStringLiteral("status"), status);
    if (type == PacketType::Telemetry) {
        o.insert(QStringLiteral("telemetry_seq"), telemetrySeq);
        QJsonArray a;
        for (double v : telemetryAnalog)
            a.append(std::isnan(v) ? QJsonValue() : QJsonValue(v));
        o.insert(QStringLiteral("telemetry_analog"), a);
        o.insert(QStringLiteral("telemetry_bits"), telemetryBits);
    }
    if (!error.isEmpty())
        o.insert(QStringLiteral("note"), error);
    return o;
}

QString Packet::summary() const
{
    QStringList parts;
    switch (type) {
    case PacketType::Message:
        if (isAck)
            return QStringLiteral("Ack to %1 (#%2)").arg(addressee, messageId);
        if (isReject)
            return QStringLiteral("Reject to %1 (#%2)").arg(addressee, messageId);
        return QStringLiteral("Message to %1: %2").arg(addressee, messageText);
    case PacketType::Status:
        return QStringLiteral("Status: %1").arg(status);
    case PacketType::Telemetry: {
        QStringList v;
        for (double x : telemetryAnalog)
            v << QString::number(x);
        return QStringLiteral("Telemetry #%1: %2 %3").arg(telemetrySeq).arg(v.join(QLatin1Char(',')), telemetryBits);
    }
    case PacketType::Object:
    case PacketType::Item:
        parts << QStringLiteral("%1 %2%3").arg(type == PacketType::Object ? QStringLiteral("Object") : QStringLiteral("Item"),
                                              objectName, alive ? QString() : QStringLiteral(" (killed)"));
        break;
    case PacketType::MicE:
        parts << QStringLiteral("Mic-E %1").arg(micEMessage);
        break;
    case PacketType::Weather:
        parts << QStringLiteral("Weather");
        break;
    case PacketType::Position:
        parts << (weather.isEmpty() ? QStringLiteral("Position") : QStringLiteral("Weather"));
        break;
    default:
        return QStringLiteral("APRS %1").arg(QString::fromLatin1(info.left(60)).simplified());
    }
    if (hasPosition())
        parts << fmtCoord(*lat, true) + QLatin1Char(' ') + fmtCoord(*lon, false);
    if (!weather.isEmpty()) {
        if (weather.contains(QStringLiteral("temp_f")))
            parts << QStringLiteral("%1°F").arg(weather.value(QStringLiteral("temp_f")));
        if (weather.contains(QStringLiteral("wind_speed_mph")))
            parts << QStringLiteral("wind %1 mph from %2°")
                         .arg(weather.value(QStringLiteral("wind_speed_mph")))
                         .arg(weather.value(QStringLiteral("wind_dir_deg")));
        if (weather.contains(QStringLiteral("humidity_pct")))
            parts << QStringLiteral("%1% RH").arg(weather.value(QStringLiteral("humidity_pct")));
        if (weather.contains(QStringLiteral("pressure_mbar")))
            parts << QStringLiteral("%1 mbar").arg(weather.value(QStringLiteral("pressure_mbar")), 0, 'f', 1);
    } else if (speedKnots && *speedKnots > 0) {
        parts << QStringLiteral("%1 km/h").arg(*speedKnots * kKnotsToKmh, 0, 'f', 0);
    }
    if (!comment.isEmpty())
        parts << comment.left(60);
    return parts.join(QStringLiteral(", "));
}

Event toEvent(const Packet& p, qint64 tsMs, double freqMhz)
{
    Event e;
    e.tsMs = tsMs;
    e.source = kSourceAprs;
    const bool obj = (p.type == PacketType::Object || p.type == PacketType::Item) && !p.objectName.isEmpty();
    e.sourceId = obj ? p.objectName : p.source;
    e.name = e.sourceId;
    e.lat = p.lat;
    e.lon = p.lon;
    if (p.altitudeFt)
        e.altitudeM = *p.altitudeFt * kFtToM;
    if (p.speedKnots && p.weather.isEmpty())
        e.speedKmh = *p.speedKnots * kKnotsToKmh;
    if (p.weather.isEmpty())
        e.headingDeg = p.courseDeg;
    e.freqMhz = freqMhz;
    e.summary = p.summary();
    e.payload = p.toJson();
    return e;
}

} // namespace sdrint::aprs
