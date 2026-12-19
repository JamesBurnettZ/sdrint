// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/world_db.h"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QSet>
#include <algorithm>
#include <vector>
#include <zlib.h>

namespace sdrint::adsb {

namespace {

const char kMagic[] = "SDRWLD01";
constexpr uint32_t kMaxOffset = 0xFFFFFF;   // 3-byte string offsets

enum Field { FIcao = 0, FReg, FType, FDesc, FOwner, FShort };
enum Flag : quint8 { FlagMilitary = 1 };

uint32_t get3(const char* p) { return quint8(p[0]) | (quint8(p[1]) << 8) | (uint32_t(quint8(p[2])) << 16); }
void put3(char* p, uint32_t v)
{
    p[0] = char(v & 0xFF);
    p[1] = char((v >> 8) & 0xFF);
    p[2] = char((v >> 16) & 0xFF);
}

// registration -> upper-case letters and digits only ("G-EZWX" -> "GEZWX")
QByteArray normReg(const char* s)
{
    QByteArray out;
    for (; *s; ++s) {
        const char c = *s;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))
            out += c;
        else if (c >= 'a' && c <= 'z')
            out += char(c - 32);
    }
    return out;
}

// Calls fn for every line of the input, decompressing gzip as it goes (the
// ADS-B Exchange file is about 130 MB unpacked, so it is never held whole).
bool forEachLine(const QByteArray& in, const std::function<void(const QByteArray&)>& fn, QString* error)
{
    auto emitLines = [&fn](QByteArray& pending, bool last) {
        qsizetype start = 0, nl;
        while ((nl = pending.indexOf('\n', start)) >= 0) {
            fn(pending.mid(start, nl - start));
            start = nl + 1;
        }
        pending.remove(0, start);
        if (last && !pending.isEmpty()) {
            fn(pending);
            pending.clear();
        }
    };
    if (in.size() < 2 || quint8(in[0]) != 0x1f || quint8(in[1]) != 0x8b) {
        QByteArray copy = in;
        emitLines(copy, true);
        return true;
    }
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) {
        *error = QStringLiteral("cannot start gzip decompression");
        return false;
    }
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
    zs.avail_in = uInt(in.size());
    QByteArray pending;
    std::vector<char> out(1 << 18);
    while (true) {
        zs.next_out = reinterpret_cast<Bytef*>(out.data());
        zs.avail_out = uInt(out.size());
        const int ret = inflate(&zs, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            inflateEnd(&zs);
            *error = ret == Z_BUF_ERROR ? QStringLiteral("the gzip file is cut short") : QStringLiteral("the gzip file is damaged");
            return false;
        }
        pending.append(out.data(), qsizetype(out.size() - zs.avail_out));
        emitLines(pending, false);
        if (ret == Z_STREAM_END) {
            if (zs.avail_in == 0)
                break;
            inflateReset(&zs);   // another gzip member follows
        }
    }
    inflateEnd(&zs);
    emitLines(pending, true);
    return true;
}

// tar1090-db rows: ';' separated, '\' escapes the next character
QList<QByteArray> splitSemicolons(const QByteArray& line)
{
    QList<QByteArray> f{QByteArray()};
    for (qsizetype i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '\\' && i + 1 < line.size())
            f.last() += line[++i];
        else if (c == ';')
            f.append(QByteArray());
        else if (c != '\r')
            f.last() += c;
    }
    return f;
}

struct Rec {
    uint32_t icao = 0;
    uint32_t s[5] = {};   // reg, type, desc, owner, short
    quint8 year = 0, flags = 0;
};

class Builder {
public:
    Builder() { m_strings.append('\0'); }

    bool add(uint32_t icao, const QString& reg, const QString& type, const QString& desc, const QString& owner,
             const QString& shortType, int year, bool mil)
    {
        if (icao == 0 || icao > 0xFFFFFF || (reg.isEmpty() && type.isEmpty() && desc.isEmpty()))
            return false;
        if (desc.startsWith(QLatin1String("Miscode")))
            return false;
        Rec r;
        r.icao = icao;
        r.s[0] = intern(reg);
        r.s[1] = intern(type);
        r.s[2] = intern(desc);
        // operators: organisations only, as with the FAA registry; military always
        r.s[3] = intern(mil || looksLikeOrganisation(owner) ? owner : QString());
        r.s[4] = intern(shortType);
        r.year = year > 1900 && year < 2156 ? quint8(year - 1900) : 0;
        r.flags = mil ? FlagMilitary : 0;
        m_recs.push_back(r);
        return true;
    }
    bool overflow() const { return m_overflow; }

    QByteArray finish(const QString& source, const QString& date, int* count, int* military)
    {
        std::sort(m_recs.begin(), m_recs.end(), [](const Rec& a, const Rec& b) { return a.icao < b.icao; });
        // one record per address (the last one wins)
        std::vector<Rec> uniq;
        uniq.reserve(m_recs.size());
        for (const Rec& r : m_recs) {
            if (!uniq.empty() && uniq.back().icao == r.icao)
                uniq.back() = r;
            else
                uniq.push_back(r);
        }
        QByteArray recs(qsizetype(uniq.size()) * 20, '\0');
        int mil = 0;
        std::vector<std::pair<QByteArray, uint32_t>> regs;
        for (size_t i = 0; i < uniq.size(); ++i) {
            const Rec& r = uniq[i];
            char* p = recs.data() + qsizetype(i) * 20;
            put3(p, r.icao);
            for (int k = 0; k < 5; ++k)
                put3(p + 3 + 3 * k, r.s[k]);
            p[18] = char(r.year);
            p[19] = char(r.flags);
            if (r.flags & FlagMilitary)
                ++mil;
            if (r.s[0]) {
                QByteArray n = normReg(m_strings.constData() + r.s[0]);
                if (!n.isEmpty())
                    regs.emplace_back(std::move(n), uint32_t(i));
            }
        }
        std::stable_sort(regs.begin(), regs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        QByteArray index(qsizetype(regs.size()) * 4, '\0');
        for (size_t i = 0; i < regs.size(); ++i)
            for (int b = 0; b < 4; ++b)
                index[qsizetype(i) * 4 + b] = char((regs[i].second >> (8 * b)) & 0xFF);

        QByteArray payload;
        {
            QDataStream ds(&payload, QIODevice::WriteOnly);
            ds.setVersion(QDataStream::Qt_6_0);
            ds << source << date << quint32(uniq.size()) << quint32(mil) << m_strings << recs << index;
        }
        *count = int(uniq.size());
        *military = mil;
        return QByteArray(kMagic) + qCompress(payload, 6);
    }

private:
    uint32_t intern(const QString& s)
    {
        if (s.isEmpty())
            return 0;
        const QByteArray u = s.left(200).toUtf8();
        auto it = m_index.constFind(u);
        if (it != m_index.cend())
            return it.value();
        const uint32_t off = uint32_t(m_strings.size());
        if (off + uint32_t(u.size()) + 1 > kMaxOffset) {
            m_overflow = true;
            return 0;
        }
        m_strings.append(u);
        m_strings.append('\0');
        m_index.insert(u, off);
        return off;
    }

    QByteArray m_strings;
    QHash<QByteArray, uint32_t> m_index;
    std::vector<Rec> m_recs;
    bool m_overflow = false;
};

QString jsonStr(const QJsonObject& o, const char* k)
{
    const QJsonValue v = o.value(QLatin1String(k));
    return v.isString() ? v.toString().trimmed() : QString();
}

QMutex g_mutex;
std::shared_ptr<const WorldAircraftDb> g_current;

} // namespace

bool looksLikeOrganisation(const QString& name)
{
    static const QSet<QString> kWords = [] {
        QSet<QString> s;
        for (const char* w : {"LLC", "INC", "INCORPORATED", "CORP", "CORPORATION", "LTD", "LIMITED", "PTY", "PLC", "GMBH",
                              "AG", "KG", "SA", "SAS", "SARL", "SPA", "SRL", "BV", "NV", "AB", "AS", "ASA", "OY", "OYJ",
                              "SL", "LLP", "GGMBH", "MBH", "UG", "EV", "KFT", "SRO", "LDA", "LTDA", "SAU", "CO", "COMPANY", "AIRLINES", "AIRLINE", "AIRWAYS", "AIR", "AVIATION", "AVIATIONS",
                              "AERO", "AEROSPACE", "AIRCRAFT", "HELICOPTERS", "HELICOPTER", "HELI", "JET", "JETS", "CHARTER",
                              "FLIGHT", "FLIGHTS", "FLYING", "CLUB", "SCHOOL", "COLLEGE", "UNIVERSITY", "ACADEMY", "BANK",
                              "GOVERNMENT", "DEPARTMENT", "DEPT", "POLICE", "SHERIFF", "SHERIFFS", "STATE", "COUNTY", "CITY",
                              "FORCE", "ARMY", "NAVY", "MARINE", "MARINES", "GUARD", "MINISTRY", "AGENCY", "SERVICE",
                              "SERVICES", "PATROL", "FIRE", "RESCUE", "MEDICAL", "HOSPITAL", "HEALTH", "AMBULANCE", "GROUP",
                              "HOLDINGS", "HOLDING", "LEASING", "LEASE", "CAPITAL", "FINANCE", "FINANCIAL", "MANAGEMENT",
                              "ENTERPRISES", "INDUSTRIES", "INTERNATIONAL", "TRANSPORT", "LOGISTICS", "CARGO", "EXPRESS",
                              "FOUNDATION", "ASSOCIATION", "SOCIETY", "INSTITUTE", "AUTHORITY", "COMMISSION", "BUREAU",
                              "UNITED", "NATIONAL", "FEDERAL", "ROYAL", "CUSTOMS", "BORDER", "COAST", "TRUST",
                              "MUSEUM", "SYSTEMS", "SOLUTIONS", "TECHNOLOGIES", "PARTNERS", "VENTURES", "PROPERTIES", "OF"})
            s.insert(QString::fromLatin1(w));
        return s;
    }();
    if (name.isEmpty() || name.contains(QLatin1String("CANCELLED"), Qt::CaseInsensitive))
        return false;
    QString word;
    const QString up = name.toUpper() + QLatin1Char(' ');
    for (const QChar c : up) {
        if (c.isLetterOrNumber()) {
            word += c;
        } else if (!word.isEmpty()) {
            if (kWords.contains(word))
                return true;
            word.clear();
        }
    }
    return false;
}

QByteArray WorldAircraftDb::build(const QByteArray& input, const QString& source, const QString& date, QString* error,
                                  BuildStats* stats)
{
    QString err;
    Builder b;
    int lines = 0;
    enum { Unknown, Json, Csv } format = Unknown;
    const bool ok = forEachLine(input, [&](const QByteArray& line) {
        if (line.trimmed().isEmpty())
            return;
        ++lines;
        if (format == Unknown)
            format = line.trimmed().startsWith('{') ? Json : Csv;
        if (format == Json) {
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            bool hexOk = false;
            const QString hex = jsonStr(o, "icao");
            const uint32_t icao = hex.size() == 6 ? hex.toUInt(&hexOk, 16) : 0;
            if (!hexOk)
                return;
            const QString maker = jsonStr(o, "manufacturer");
            const QString model = jsonStr(o, "model");
            QString desc = model;
            if (!maker.isEmpty() && !model.startsWith(maker, Qt::CaseInsensitive))
                desc = model.isEmpty() ? maker : maker + QLatin1Char(' ') + model;
            const QJsonValue y = o.value(QStringLiteral("year"));
            const int year = y.isString() ? y.toString().toInt() : y.toInt();
            b.add(icao, jsonStr(o, "reg"), jsonStr(o, "icaotype"), desc, jsonStr(o, "ownop"), jsonStr(o, "short_type"),
                  year, o.value(QStringLiteral("mil")).toBool());
        } else {
            const QList<QByteArray> f = splitSemicolons(line);
            if (f.size() < 5)
                return;
            bool hexOk = false;
            const uint32_t icao = f[0].size() == 6 ? f[0].toUInt(&hexOk, 16) : 0;
            if (!hexOk)
                return;
            auto s = [&f](int i) { return i < f.size() ? QString::fromUtf8(f[i]).trimmed() : QString(); };
            b.add(icao, s(1), s(2), s(4), s(6), QString(), s(5).toInt(), f[3].startsWith('1'));
        }
    }, &err);
    if (!ok) {
        if (error)
            *error = err;
        return {};
    }
    if (format == Unknown) {
        if (error)
            *error = QStringLiteral("the file is empty");
        return {};
    }
    if (b.overflow()) {
        if (error)
            *error = QStringLiteral("the file holds more text than the database format allows");
        return {};
    }
    BuildStats st;
    st.format = format == Json ? QStringLiteral("ADS-B Exchange") : QStringLiteral("tar1090-db");
    const QByteArray out = b.finish(source.isEmpty() ? st.format : source, date, &st.records, &st.military);
    if (st.records == 0) {
        if (error)
            *error = QStringLiteral("no aircraft found in %1 lines; is this an aircraft database?").arg(lines);
        return {};
    }
    if (stats)
        *stats = st;
    return out;
}

bool WorldAircraftDb::load(const QByteArray& data, QString* error)
{
    auto fail = [error](const QString& e) {
        if (error)
            *error = e;
        return false;
    };
    if (!data.startsWith(kMagic))
        return fail(QStringLiteral("not a sdrint aircraft database"));
    const QByteArray payload = qUncompress(data.mid(qsizetype(sizeof(kMagic) - 1)));
    if (payload.isEmpty())
        return fail(QStringLiteral("aircraft database is damaged"));
    QDataStream ds(payload);
    ds.setVersion(QDataStream::Qt_6_0);
    quint32 count = 0, mil = 0;
    ds >> m_source >> m_date >> count >> mil >> m_strings >> m_records >> m_regIndex;
    if (ds.status() != QDataStream::Ok || m_records.size() != qsizetype(count) * kRecordSize || m_regIndex.size() % 4 != 0
        || m_strings.isEmpty() || m_strings.back() != '\0')
        return fail(QStringLiteral("aircraft database is damaged"));
    m_count = int(count);
    m_military = int(mil);
    return true;
}

bool WorldAircraftDb::loadFile(const QString& path, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("cannot open %1").arg(path);
        return false;
    }
    return load(f.readAll(), error);
}

QString WorldAircraftDb::str(const char* rec, int field) const
{
    const uint32_t off = get3(rec + 3 * field);
    if (off == 0 || off >= uint32_t(m_strings.size()))
        return QString();
    return QString::fromUtf8(m_strings.constData() + off);
}

uint32_t WorldAircraftDb::icaoAt(int i) const { return get3(m_records.constData() + qsizetype(i) * kRecordSize); }

std::optional<WorldAircraft> WorldAircraftDb::lookup(uint32_t icao) const
{
    int lo = 0, hi = m_count - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const uint32_t key = icaoAt(mid);
        if (key < icao) {
            lo = mid + 1;
        } else if (key > icao) {
            hi = mid - 1;
        } else {
            const char* r = m_records.constData() + qsizetype(mid) * kRecordSize;
            WorldAircraft a;
            a.registration = str(r, FReg);
            a.typeCode = str(r, FType);
            a.description = str(r, FDesc);
            a.owner = str(r, FOwner);
            a.shortType = str(r, FShort);
            a.year = quint8(r[18]) ? 1900 + quint8(r[18]) : 0;
            a.military = quint8(r[19]) & FlagMilitary;
            return a;
        }
    }
    return std::nullopt;
}

QList<uint32_t> WorldAircraftDb::findRegistration(const QString& tail) const
{
    QList<uint32_t> out;
    const QByteArray want = normReg(tail.toUtf8().constData());
    if (want.isEmpty())
        return out;
    const int n = int(m_regIndex.size() / 4);
    auto recAt = [this](int i) {
        const char* p = m_regIndex.constData() + qsizetype(i) * 4;
        return uint32_t(quint8(p[0])) | (uint32_t(quint8(p[1])) << 8) | (uint32_t(quint8(p[2])) << 16)
               | (uint32_t(quint8(p[3])) << 24);
    };
    auto regOf = [this](uint32_t rec) {
        if (rec >= uint32_t(m_count))
            return QByteArray();
        const uint32_t off = get3(m_records.constData() + qsizetype(rec) * kRecordSize + 3 * FReg);
        return off && off < uint32_t(m_strings.size()) ? normReg(m_strings.constData() + off) : QByteArray();
    };
    int lo = 0, hi = n;   // first entry >= want
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (regOf(recAt(mid)) < want)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (int i = lo; i < n && out.size() < 20; ++i) {
        const uint32_t rec = recAt(i);
        if (regOf(rec) != want)
            break;
        out.append(icaoAt(int(rec)));
    }
    return out;
}

std::shared_ptr<const WorldAircraftDb> WorldAircraftDb::current()
{
    QMutexLocker lock(&g_mutex);
    return g_current;
}

void WorldAircraftDb::setCurrent(std::shared_ptr<const WorldAircraftDb> db)
{
    QMutexLocker lock(&g_mutex);
    g_current = std::move(db);
}

QString WorldAircraftDb::savedPath(const QString& dataDir) { return QDir(dataDir).filePath(QStringLiteral("world_aircraft.bin")); }

void WorldAircraftDb::loadDefault(const QString& dataDir)
{
    const QString path = savedPath(dataDir);
    if (!QFile::exists(path))
        return;
    auto db = std::make_shared<WorldAircraftDb>();
    QString err;
    if (db->loadFile(path, &err))
        setCurrent(db);
    else
        qWarning("worldwide aircraft database %s: %s", qPrintable(path), qPrintable(err));
}

} // namespace sdrint::adsb
