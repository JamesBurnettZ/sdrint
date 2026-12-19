// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/aircraft_db.h"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QMutex>
#include <QTextStream>
#include <algorithm>
#include <cstring>

namespace sdrint::adsb {

namespace {

const char kMagic[] = "SDRFAA01";

// ---- N-number <-> ICAO (the FAA assigns addresses in N-number order)
const char kLetters[] = "ABCDEFGHJKLMNPQRSTUVWXYZ";   // 24 letters, no I or O
constexpr int kSuffixSize = 1 + 24 * 25;                // "", A, AA..AZ, B, ...
constexpr int kBucket4 = 1 + 24 + 10;
constexpr int kBucket3 = 10 * kBucket4 + kSuffixSize;
constexpr int kBucket2 = 10 * kBucket3 + kSuffixSize;
constexpr int kBucket1 = 10 * kBucket2 + kSuffixSize;

QString letterSuffix(int offset)
{
    if (offset == 0)
        return QString();
    QString s{QLatin1Char(kLetters[(offset - 1) / 25])};
    const int rest = (offset - 1) % 25;
    if (rest > 0)
        s += QLatin1Char(kLetters[rest - 1]);
    return s;
}

int readUInt(const char* p, int n)
{
    int v = 0;
    for (int i = n - 1; i >= 0; --i)
        v = (v << 8) | quint8(p[i]);
    return v;
}

void putUInt(QByteArray& out, quint32 v, int n)
{
    for (int i = 0; i < n; ++i)
        out.append(char((v >> (8 * i)) & 0xFF));
}

// Simple comma split; the FAA files do not quote fields.
QList<QByteArray> fields(const QByteArray& line)
{
    QList<QByteArray> f = line.split(',');
    for (QByteArray& x : f)
        x = x.trimmed();
    return f;
}

QHash<QByteArray, int> headerIndex(QByteArray line)
{
    if (line.startsWith("\xEF\xBB\xBF"))
        line.remove(0, 3);
    QHash<QByteArray, int> h;
    const QList<QByteArray> f = fields(line);
    for (int i = 0; i < f.size(); ++i)
        h.insert(f[i], i);
    return h;
}

int typeCode(const QByteArray& s)
{
    if (s == "H")
        return 10;   // hybrid lift
    if (s == "O")
        return 11;   // other
    bool ok = false;
    const int v = s.toInt(&ok);
    return ok ? v : 0;
}

QMutex g_mutex;
std::shared_ptr<const AircraftDb> g_current;

} // namespace

QString nNumberFromIcao(uint32_t icao)
{
    if (icao < 0xA00001 || icao > 0xADF7C7)
        return QString();
    int offset = int(icao - 0xA00001);
    QString out = QStringLiteral("N%1").arg(offset / kBucket1 + 1);
    offset %= kBucket1;
    if (offset < kSuffixSize)
        return out + letterSuffix(offset);
    offset -= kSuffixSize;
    for (int bucket : {kBucket2, kBucket3}) {
        out += QString::number(offset / bucket);
        offset %= bucket;
        if (offset < kSuffixSize)
            return out + letterSuffix(offset);
        offset -= kSuffixSize;
    }
    out += QString::number(offset / kBucket4);
    offset %= kBucket4;
    if (offset == 0)
        return out;
    if (offset <= 24)
        return out + QLatin1Char(kLetters[offset - 1]);
    return out + QString::number(offset - 25);
}

uint32_t icaoFromNNumber(const QString& tail)
{
    QString s = tail.trimmed().toUpper();
    s.remove(QLatin1Char('-'));
    s.remove(QLatin1Char(' '));
    if (s.startsWith(QLatin1Char('N')))
        s.remove(0, 1);
    if (s.isEmpty() || s.size() > 5 || s[0] < QLatin1Char('1') || s[0] > QLatin1Char('9'))
        return 0;
    auto letterIndex = [](QChar c) {
        const char* p = std::strchr(kLetters, c.toLatin1());
        return c.toLatin1() && p ? int(p - kLetters) : -1;
    };
    // a 1-2 letter suffix -> its offset (see letterSuffix)
    auto suffix = [&](const QString& r) {
        if (r.size() > 2)
            return -1;
        const int a = letterIndex(r[0]);
        const int b = r.size() == 2 ? letterIndex(r[1]) : -1;
        if (a < 0 || (r.size() == 2 && b < 0))
            return -1;
        return 1 + a * 25 + (r.size() == 2 ? b + 1 : 0);
    };
    long offset = long(s[0].digitValue() - 1) * kBucket1;
    int pos = 1;
    for (int bucket : {kBucket2, kBucket3, kBucket4}) {
        if (pos == s.size())
            break;
        if (!s[pos].isDigit()) {
            const int sfx = suffix(s.mid(pos));
            if (sfx < 0)
                return 0;
            offset += sfx;
            pos = int(s.size());
            break;
        }
        offset += kSuffixSize + long(s[pos].digitValue()) * bucket;
        ++pos;
    }
    if (pos < s.size()) {   // after the 4th digit: one letter or one digit
        if (s.size() - pos != 1)
            return 0;
        if (s[pos].isDigit()) {
            offset += 25 + s[pos].digitValue();
        } else {
            const int l = letterIndex(s[pos]);
            if (l < 0)
                return 0;
            offset += 1 + l;
        }
    }
    const uint32_t icao = uint32_t(0xA00001 + offset);
    // the round trip rejects anything the FAA scheme cannot produce
    return nNumberFromIcao(icao) == QLatin1Char('N') + s ? icao : 0;
}

QString AircraftInfo::aircraft() const
{
    if (manufacturer.isEmpty())
        return model;
    if (model.isEmpty())
        return manufacturer;
    return manufacturer + QLatin1Char(' ') + model;
}

QString faaTypeName(int t)
{
    switch (t) {
    case 1: return QStringLiteral("Glider");
    case 2: return QStringLiteral("Balloon");
    case 3: return QStringLiteral("Blimp / dirigible");
    case 4: return QStringLiteral("Fixed wing, single engine");
    case 5: return QStringLiteral("Fixed wing, multi engine");
    case 6: return QStringLiteral("Rotorcraft (helicopter)");
    case 7: return QStringLiteral("Weight-shift control");
    case 8: return QStringLiteral("Powered parachute");
    case 9: return QStringLiteral("Gyroplane");
    case 10: return QStringLiteral("Hybrid lift");
    case 11: return QStringLiteral("Other");
    }
    return QString();
}

QString faaEngineName(int t)
{
    switch (t) {
    case 0: return QStringLiteral("None");
    case 1: return QStringLiteral("Piston");
    case 2: return QStringLiteral("Turboprop");
    case 3: return QStringLiteral("Turboshaft");
    case 4: return QStringLiteral("Turbojet");
    case 5: return QStringLiteral("Turbofan");
    case 6: return QStringLiteral("Ramjet");
    case 7: return QStringLiteral("2-cycle");
    case 8: return QStringLiteral("4-cycle");
    case 10: return QStringLiteral("Electric");
    case 11: return QStringLiteral("Rotary");
    case 12: return QStringLiteral("Jet");   // worldwide database: jet, kind not known
    }
    return QString();
}

QByteArray AircraftDb::buildFromFaa(const QString& masterPath, const QString& acftrefPath, QString* error, int* count)
{
    auto fail = [error](const QString& e) {
        if (error)
            *error = e;
        return QByteArray();
    };
    // ---- ACFTREF.txt: aircraft models
    struct Ref {
        QByteArray mfr, model;
        quint8 type = 0, engine = 0, engines = 0, weight = 0;
        quint16 seats = 0;
        bool amateur = false;
    };
    QHash<QByteArray, Ref> refs;
    {
        QFile f(acftrefPath);
        if (!f.open(QIODevice::ReadOnly))
            return fail(QStringLiteral("cannot open %1").arg(acftrefPath));
        const QHash<QByteArray, int> h = headerIndex(f.readLine());
        const int iCode = h.value("CODE", -1), iMfr = h.value("MFR", -1), iModel = h.value("MODEL", -1),
                  iType = h.value("TYPE-ACFT", -1), iEng = h.value("TYPE-ENG", -1), iCert = h.value("BUILD-CERT-IND", -1),
                  iNoEng = h.value("NO-ENG", -1), iSeats = h.value("NO-SEATS", -1), iWeight = h.value("AC-WEIGHT", -1);
        if (iCode < 0 || iMfr < 0 || iModel < 0 || iType < 0)
            return fail(QStringLiteral("%1 is not the FAA ACFTREF.txt file").arg(acftrefPath));
        while (!f.atEnd()) {
            const QList<QByteArray> c = fields(f.readLine());
            if (c.size() <= iWeight || c.size() <= iCode)
                continue;
            Ref r;
            r.mfr = c[iMfr];
            r.model = c[iModel];
            r.type = quint8(typeCode(c[iType]));
            r.engine = quint8(iEng >= 0 ? c[iEng].toInt() : 0);
            r.engines = quint8(iNoEng >= 0 ? c[iNoEng].toInt() : 0);
            r.seats = quint16(iSeats >= 0 ? c[iSeats].toInt() : 0);
            r.weight = quint8(iWeight >= 0 ? c[iWeight].right(1).toInt() : 0);   // "CLASS 3"
            r.amateur = iCert >= 0 && c[iCert] == "1";
            refs.insert(c[iCode], r);
        }
    }
    // ---- MASTER.txt: registered aircraft
    QFile f(masterPath);
    if (!f.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("cannot open %1").arg(masterPath));
    const QHash<QByteArray, int> h = headerIndex(f.readLine());
    const int iCode = h.value("MFR MDL CODE", -1), iYear = h.value("YEAR MFR", -1), iReg = h.value("TYPE REGISTRANT", -1),
              iName = h.value("NAME", -1), iType = h.value("TYPE AIRCRAFT", -1), iEng = h.value("TYPE ENGINE", -1),
              iHex = h.value("MODE S CODE HEX", -1), iDate = h.value("LAST ACTION DATE", -1),
              iKitMfr = h.value("KIT MFR", -1), iKitModel = h.value("KIT MODEL", -1);
    if (iCode < 0 || iHex < 0 || iName < 0 || iReg < 0)
        return fail(QStringLiteral("%1 is not the FAA MASTER.txt file").arg(masterPath));

    QList<Model> models;
    QHash<QString, int> modelIndex;
    QStringList owners{QString()};
    QHash<QString, int> ownerIndex;
    std::vector<std::pair<quint32, QByteArray>> recs;
    QByteArray newest;
    while (!f.atEnd()) {
        const QList<QByteArray> c = fields(f.readLine());
        if (c.size() <= iHex)
            continue;
        bool ok = false;
        const quint32 icao = c[iHex].toUInt(&ok, 16);
        if (!ok || icao == 0 || icao > 0xFFFFFF)
            continue;
        const Ref ref = refs.value(c[iCode]);
        Model m;
        m.manufacturer = QString::fromLatin1(ref.mfr);
        m.model = QString::fromLatin1(ref.model);
        const QByteArray kitMfr = iKitMfr >= 0 && iKitMfr < c.size() ? c[iKitMfr] : QByteArray();
        const QByteArray kitModel = iKitModel >= 0 && iKitModel < c.size() ? c[iKitModel] : QByteArray();
        if (ref.amateur) {
            // the "manufacturer" of an amateur-built aircraft is usually its
            // builder (a private person): use the kit maker instead
            m.manufacturer = kitMfr.isEmpty() ? QStringLiteral("Amateur-built") : QString::fromLatin1(kitMfr);
            if (!kitModel.isEmpty())
                m.model = QString::fromLatin1(kitModel);
        }
        m.type = quint8(ref.type ? ref.type : typeCode(iType >= 0 ? c[iType] : QByteArray()));
        m.engine = quint8(ref.engine ? ref.engine : (iEng >= 0 ? c[iEng].toInt() : 0));
        m.engines = ref.engines;
        m.seats = ref.seats;
        m.weight = ref.weight;
        const QString key = QStringLiteral("%1|%2|%3|%4|%5|%6|%7")
                                .arg(m.manufacturer, m.model)
                                .arg(m.type)
                                .arg(m.engine)
                                .arg(m.engines)
                                .arg(m.seats)
                                .arg(m.weight);
        int mi = modelIndex.value(key, -1);
        if (mi < 0) {
            mi = int(models.size());
            models << m;
            modelIndex.insert(key, mi);
        }
        // owners: companies (3, 7, 8) and government (5) only
        int oi = 0;
        const int reg = c[iReg].toInt();
        if (reg == 3 || reg == 5 || reg == 7 || reg == 8) {
            const QString name = QString::fromLatin1(c[iName]).simplified();
            if (!name.isEmpty()) {
                oi = ownerIndex.value(name, -1);
                if (oi < 0) {
                    oi = int(owners.size());
                    owners << name;
                    ownerIndex.insert(name, oi);
                }
            }
        }
        const int year = iYear >= 0 ? c[iYear].toInt() : 0;
        QByteArray r;
        putUInt(r, icao, 3);
        putUInt(r, quint32(mi), 3);
        putUInt(r, year >= 1901 && year <= 2155 ? quint32(year - 1900) : 0, 1);
        putUInt(r, quint32(oi), 3);
        recs.emplace_back(icao, r);
        if (iDate >= 0 && iDate < c.size() && c[iDate].size() == 8 && c[iDate] > newest)
            newest = c[iDate];
    }
    if (recs.empty())
        return fail(QStringLiteral("no aircraft found in %1").arg(masterPath));
    std::sort(recs.begin(), recs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    QByteArray records;
    records.reserve(int(recs.size()) * kRecordSize);
    for (const auto& r : recs)
        records += r.second;

    QByteArray payload;
    {
        QDataStream ds(&payload, QIODevice::WriteOnly);
        ds.setVersion(QDataStream::Qt_6_0);
        const QString date = newest.size() == 8 ? QStringLiteral("%1-%2-%3").arg(QString::fromLatin1(newest.left(4)),
                                                                                QString::fromLatin1(newest.mid(4, 2)),
                                                                                QString::fromLatin1(newest.mid(6, 2)))
                                                : QString();
        ds << date << quint32(models.size());
        for (const Model& m : std::as_const(models))
            ds << m.manufacturer << m.model << m.type << m.engine << m.engines << m.weight << m.seats;
        ds << owners << records;
    }
    if (count)
        *count = int(recs.size());
    return QByteArray(kMagic) + qCompress(payload, 9);
}

bool AircraftDb::load(const QByteArray& data, QString* error)
{
    auto fail = [error](const QString& e) {
        if (error)
            *error = e;
        return false;
    };
    const int n = int(sizeof(kMagic) - 1);
    if (!data.startsWith(kMagic))
        return fail(QStringLiteral("not an SDRInt aircraft database"));
    const QByteArray payload = qUncompress(data.mid(n));
    if (payload.isEmpty())
        return fail(QStringLiteral("aircraft database is damaged"));
    QDataStream ds(payload);
    ds.setVersion(QDataStream::Qt_6_0);
    quint32 nModels = 0;
    ds >> m_date >> nModels;
    if (nModels > 10'000'000)
        return fail(QStringLiteral("aircraft database is damaged"));
    m_models.clear();
    m_models.reserve(nModels);
    for (quint32 i = 0; i < nModels && ds.status() == QDataStream::Ok; ++i) {
        Model m;
        ds >> m.manufacturer >> m.model >> m.type >> m.engine >> m.engines >> m.weight >> m.seats;
        m_models.push_back(m);
    }
    ds >> m_owners >> m_records;
    if (ds.status() != QDataStream::Ok || m_records.size() % kRecordSize != 0)
        return fail(QStringLiteral("aircraft database is damaged"));
    return true;
}

bool AircraftDb::loadFile(const QString& path, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("cannot open %1").arg(path);
        return false;
    }
    return load(f.readAll(), error);
}

std::optional<AircraftInfo> AircraftDb::lookup(uint32_t icao) const
{
    const char* base = m_records.constData();
    int lo = 0, hi = size() - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const char* r = base + qsizetype(mid) * kRecordSize;
        const uint32_t key = uint32_t(readUInt(r, 3));
        if (key < icao) {
            lo = mid + 1;
        } else if (key > icao) {
            hi = mid - 1;
        } else {
            AircraftInfo a;
            a.registration = nNumberFromIcao(icao);
            a.source = QStringLiteral("FAA registry");
            const int mi = readUInt(r + 3, 3);
            if (mi >= 0 && size_t(mi) < m_models.size()) {
                const Model& m = m_models[size_t(mi)];
                a.manufacturer = m.manufacturer;
                a.model = m.model;
                a.faaType = m.type;
                a.engineType = m.engine;
                a.engines = m.engines;
                a.seats = m.seats;
                a.weightClass = m.weight;
            }
            const int y = quint8(r[6]);
            a.year = y ? 1900 + y : 0;
            const int oi = readUInt(r + 7, 3);
            if (oi > 0 && oi < m_owners.size())
                a.owner = m_owners.at(oi);
            return a;
        }
    }
    return std::nullopt;
}

std::shared_ptr<const AircraftDb> AircraftDb::current()
{
    QMutexLocker lock(&g_mutex);
    return g_current;
}

void AircraftDb::setCurrent(std::shared_ptr<const AircraftDb> db)
{
    QMutexLocker lock(&g_mutex);
    g_current = std::move(db);
}

QString AircraftDb::importedPath(const QString& dataDir) { return QDir(dataDir).filePath(QStringLiteral("faa_aircraft.bin")); }

void AircraftDb::loadDefault(const QString& dataDir)
{
    auto db = std::make_shared<AircraftDb>();
    const QString imported = dataDir.isEmpty() ? QString() : importedPath(dataDir);
    if (!imported.isEmpty() && QFile::exists(imported) && db->loadFile(imported)) {
        setCurrent(db);
        return;
    }
    db = std::make_shared<AircraftDb>();
    if (db->loadFile(QStringLiteral(":/aircraft/faa_aircraft.bin")))
        setCurrent(db);
}

} // namespace sdrint::adsb
