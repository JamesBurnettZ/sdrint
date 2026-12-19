// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "adsb/aircraft_db.h"
#include "adsb/aircraft_tracker.h"
#include "adsb/learned_db.h"
#include "adsb/world_db.h"

#include <QFile>
#include <zlib.h>
#include <QTemporaryDir>
#include <QtTest>

using namespace sdrint;
using namespace sdrint::adsb;

namespace {
void writeFile(const QString& path, const QByteArray& data)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
}

// cut-down FAA files (same columns as the real download, made-up rows)
const char kMaster[] =
    "\xEF\xBB\xBFN-NUMBER,SERIAL NUMBER,MFR MDL CODE,ENG MFR MDL,YEAR MFR,TYPE REGISTRANT,NAME,STREET,STREET2,CITY,STATE,"
    "ZIP CODE,REGION,COUNTY,COUNTRY,LAST ACTION DATE,CERT ISSUE DATE,CERTIFICATION,TYPE AIRCRAFT,TYPE ENGINE,STATUS CODE,"
    "MODE S CODE,FRACT OWNER,AIR WORTH DATE,OTHER NAMES(1),OTHER NAMES(2),OTHER NAMES(3),OTHER NAMES(4),OTHER NAMES(5),"
    "EXPIRATION DATE,UNIQUE ID,KIT MFR, KIT MODEL,MODE S CODE HEX,\r\n"
    "1     ,S1   ,2072738,17003,1998,3,SKYWAYS CHARTER LLC     ,1 MAIN ST,,TOWN,VA,22000,2,001,US,20261101,20200101,1,4,1 ,V ,50000001, ,,,,,,,20300101,00000001,          ,          ,A00001    ,\r\n"
    "99999 ,S2   ,2072738,17003,2005,1,DOE JOHN Q              ,2 MAIN ST,,TOWN,VA,22000,2,001,US,20261117,20200101,1,4,1 ,V ,50000002, ,,,,,,,20300101,00000002,          ,          ,ADF7C7    ,\r\n"
    "100   ,S3   ,5600016,41514,2010,5,STATE POLICE DEPT       ,3 MAIN ST,,TOWN,VA,22000,2,001,US,20261001,20200101,1,6,3 ,V ,50002263, ,,,,,,,20300101,00000003,          ,          ,A004B3    ,\r\n"
    "10000 ,S4   ,9990001,     ,2015,1,SMITH JANE              ,4 MAIN ST,,TOWN,VA,22000,2,001,US,20250823,20240823,1,4,1 ,V ,50003445, ,,,,,,,20310831,00000004,VANS AIRCRAFT,RV-7 ,A00725    ,\r\n";
const char kAcftref[] =
    "\xEF\xBB\xBF" "CODE,MFR,MODEL,TYPE-ACFT,TYPE-ENG,AC-CAT,BUILD-CERT-IND,NO-ENG,NO-SEATS,AC-WEIGHT,SPEED,TC-DATA-SHEET,TC-DATA-HOLDER,\r\n"
    "2072738,CESSNA                        ,172S                ,4,1 ,1,0,01,004,CLASS 1,0000,,,\r\n"
    "5600016,BELL                          ,407                 ,6,3 ,1,0,01,007,CLASS 1,0000,,,\r\n"
    "9990001,SMITH JANE                    ,RV7                 ,4,1 ,1,1,01,002,CLASS 1,0000,,,\r\n";
// ADS-B Exchange basic-ac-db lines (real layout, made-up or public aircraft)
const char kAdsbx[] =
    R"({"icao":"a71d34","reg":"N558AS","icaotype":"B738","year":"2006","manufacturer":"BOEING","model":"737-890","ownop":"ALASKA AIRLINES INC","faa_pia":false,"faa_ladd":false,"short_type":"L2J","mil":false})" "\n"
    R"({"icao":"ae07e1","reg":"94-0067","icaotype":"C17","year":null,"manufacturer":null,"model":"McDonnell Douglas C-17A Globemaster III","ownop":"United States Air Force","faa_pia":false,"faa_ladd":false,"short_type":"L4J","mil":true})" "\n"
    R"({"icao":"406b8a","reg":"G-CIEW","icaotype":"CLON","year":null,"manufacturer":null,"model":"AutoGyro Europe Cavalon","ownop":"SMITH JOHN","faa_pia":false,"faa_ladd":false,"short_type":"G1P","mil":false})" "\n"
    R"({"icao":"3c6589","reg":"D-HDSO","icaotype":"EC35","year":"2011","manufacturer":"Eurocopter","model":"EC135 P2+","ownop":"ADAC Luftrettung gGmbH","faa_pia":false,"faa_ladd":false,"short_type":"H2T","mil":false})" "\n"
    R"({"icao":"000001","reg":null,"icaotype":null,"year":null,"manufacturer":null,"model":"","ownop":null,"faa_pia":true,"faa_ladd":false,"short_type":null,"mil":false})" "\n"
    "not json\n";
// tar1090-db rows
const char kTar1090[] =
    "000001;;;10;;;Miscode - VARIOUS;\n"
    "43C5E9;ZM415;A400;10;AIRBUS A-400M;;;\n"
    "406B8A;G-CIEW;CLON;00;AUTOGYRO Cavalon;;;\n"
    "A71D34;N558AS;B738;00;BOEING 737-800;2006;ALASKA AIRLINES INC;\n"
    "4CA123;EI-ABC;A20N;00;AIRBUS A-320neo\\;special;2019;JONES MARY;\n";

// gzip with zlib (no gzip program on Windows)
QByteArray gzip(const QByteArray& in)
{
    z_stream z{};
    if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return {};
    QByteArray out(int(deflateBound(&z, uLong(in.size()))), Qt::Uninitialized);
    z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
    z.avail_in = uInt(in.size());
    z.next_out = reinterpret_cast<Bytef*>(out.data());
    z.avail_out = uInt(out.size());
    const int rc = deflate(&z, Z_FINISH);
    out.resize(int(z.total_out));
    deflateEnd(&z);
    return rc == Z_STREAM_END ? out : QByteArray();
}
} // namespace

class TestAircraftDb : public QObject {
    Q_OBJECT
private slots:
    void nNumbers()
    {
        // checked against every aircraft in the FAA registry by tools/make_aircraftdb
        QCOMPARE(nNumberFromIcao(0xA00001), QStringLiteral("N1"));
        QCOMPARE(nNumberFromIcao(0xADF7C7), QStringLiteral("N99999"));
        QCOMPARE(nNumberFromIcao(0xA004B3), QStringLiteral("N100"));
        QCOMPARE(nNumberFromIcao(0xA00725), QStringLiteral("N10000"));
        QCOMPARE(nNumberFromIcao(0xA00002), QStringLiteral("N1A"));
        QCOMPARE(nNumberFromIcao(0xA00003), QStringLiteral("N1AA"));
        QCOMPARE(nNumberFromIcao(0xA00000), QString());
        QCOMPARE(nNumberFromIcao(0xADF7C8), QString());   // military block
        QCOMPARE(nNumberFromIcao(0x4840D6), QString());   // not US
    }

    void nNumberReverse()
    {
        // every address in the US civil block round-trips
        for (uint32_t icao = 0xA00001; icao <= 0xADF7C7; ++icao) {
            const QString n = nNumberFromIcao(icao);
            if (icaoFromNNumber(n) != icao)
                QFAIL(qPrintable(QStringLiteral("%1 -> %2").arg(icao, 6, 16).arg(n)));
        }
        QCOMPARE(icaoFromNNumber(QStringLiteral("n1a")), 0xA00002u);
        QCOMPARE(icaoFromNNumber(QStringLiteral("100")), 0xA004B3u);
        QCOMPARE(icaoFromNNumber(QStringLiteral(" N-10000 ")), 0xA00725u);
        for (const char* bad : {"", "N", "N0", "N01", "NI1", "N1I", "N1AAA", "N123456", "N1A1", "G-ABCD", "N12345A"})
            QCOMPARE(icaoFromNNumber(QString::fromLatin1(bad)), 0u);
    }

    void findByTail()
    {
        QTemporaryDir dir;
        writeFile(dir.filePath(QStringLiteral("MASTER.txt")), kMaster);
        writeFile(dir.filePath(QStringLiteral("ACFTREF.txt")), kAcftref);
        QString err;
        const QByteArray bin = AircraftDb::buildFromFaa(dir.filePath(QStringLiteral("MASTER.txt")),
                                                        dir.filePath(QStringLiteral("ACFTREF.txt")), &err);
        auto db = std::make_shared<AircraftDb>();
        QVERIFY2(db->load(bin, &err), qPrintable(err));
        const auto saved = AircraftDb::current();
        AircraftDb::setCurrent(db);

        QList<AircraftMatch> m = findAircraft(QStringLiteral("n100"));
        QCOMPARE(m.size(), 1);
        QCOMPARE(m[0].icao, 0xA004B3u);
        QVERIFY(m[0].info);
        QCOMPARE(m[0].info->aircraft(), QStringLiteral("BELL 407"));

        m = findAircraft(QStringLiteral("N2"));   // valid, not registered
        QCOMPARE(m.size(), 1);
        QVERIFY(!m[0].info);

        LearnedAircraftDb& l = LearnedAircraftDb::instance();
        LearnedAircraft g;
        g.registration = QStringLiteral("G-EZWX");
        g.typeCode = QStringLiteral("A320");
        g.description = QStringLiteral("AIRBUS A-320");
        g.source = QStringLiteral("adsb.fi");
        g.learnedMs = 1;
        l.learn(0x406B8A, g);
        m = findAircraft(QStringLiteral("gezwx"));
        QCOMPARE(m.size(), 1);
        QCOMPARE(m[0].icao, 0x406B8Au);
        QCOMPARE(m[0].info->typeCode, QStringLiteral("A320"));
        m = findAircraft(QStringLiteral("406b8a"));
        QCOMPARE(m.size(), 1);
        QVERIFY(findAircraft(QStringLiteral("ZZ-NOPE")).isEmpty());

        AircraftDb::setCurrent(saved);
    }

    void worldFromAdsbx()
    {
        QString err;
        WorldAircraftDb::BuildStats st;
        const QByteArray bin = WorldAircraftDb::build(gzip(kAdsbx), QString(), QStringLiteral("2026-11-25"), &err, &st);
        QVERIFY2(!bin.isEmpty(), qPrintable(err));
        QCOMPARE(st.format, QStringLiteral("ADS-B Exchange"));
        QCOMPARE(st.records, 4);   // the PIA placeholder and the bad line are left out
        QCOMPARE(st.military, 1);
        WorldAircraftDb db;
        QVERIFY2(db.load(bin, &err), qPrintable(err));
        QCOMPARE(db.size(), 4);
        QCOMPARE(db.source(), QStringLiteral("ADS-B Exchange"));

        auto c17 = db.lookup(0xAE07E1);
        QVERIFY(c17);
        QCOMPARE(c17->registration, QStringLiteral("94-0067"));
        QCOMPARE(c17->typeCode, QStringLiteral("C17"));
        QCOMPARE(c17->description, QStringLiteral("McDonnell Douglas C-17A Globemaster III"));
        QCOMPARE(c17->owner, QStringLiteral("United States Air Force"));
        QVERIFY(c17->military);
        auto b738 = db.lookup(0xA71D34);
        QCOMPARE(b738->description, QStringLiteral("BOEING 737-890"));
        QCOMPARE(b738->year, 2006);
        QCOMPARE(b738->owner, QStringLiteral("ALASKA AIRLINES INC"));
        auto gyro = db.lookup(0x406B8A);
        QVERIFY(gyro->owner.isEmpty());   // a private person: not kept
        QVERIFY(!db.lookup(0x000001));
        QVERIFY(!db.lookup(0xFFFFFF));

        QCOMPARE(db.findRegistration(QStringLiteral("94 0067")), QList<uint32_t>{0xAE07E1});
        QCOMPARE(db.findRegistration(QStringLiteral("dhdso")), QList<uint32_t>{0x3C6589});
        QVERIFY(db.findRegistration(QStringLiteral("N1")).isEmpty());

        // through the combined lookup: helicopters and military are recognised
        WorldAircraftDb::setCurrent(std::make_shared<WorldAircraftDb>(db));
        const auto reset = qScopeGuard([] { WorldAircraftDb::setCurrent(nullptr); });
        auto heli = lookupAircraft(0x3C6589);
        QVERIFY(heli);
        QVERIFY(heli->rotorcraft());
        QCOMPARE(heli->engines, 2);
        QCOMPARE(faaEngineName(heli->engineType), QStringLiteral("Turboshaft"));
        auto jet = lookupAircraft(0xAE07E1);
        QCOMPARE(faaTypeName(jet->faaType), QStringLiteral("Fixed wing, multi engine"));
        QCOMPARE(jet->engines, 4);
        QCOMPARE(faaEngineName(jet->engineType), QStringLiteral("Jet"));
        QCOMPARE(faaTypeName(lookupAircraft(0x406B8A)->faaType), QStringLiteral("Gyroplane"));
        QCOMPARE(heli->owner, QStringLiteral("ADAC Luftrettung gGmbH"));
        QVERIFY(heli->source.contains(QStringLiteral("ADS-B Exchange")));
        auto mil = lookupAircraft(0xAE07E1);
        QVERIFY(mil->military);
        const QList<AircraftMatch> m = findAircraft(QStringLiteral("D-HDSO"));
        QCOMPARE(m.size(), 1);
        QCOMPARE(m[0].icao, 0x3C6589u);
    }

    void worldFromTar1090()
    {
        QString err;
        WorldAircraftDb::BuildStats st;
        for (const QByteArray& in : {QByteArray(kTar1090), gzip(kTar1090)}) {
            const QByteArray bin = WorldAircraftDb::build(in, QString(), QStringLiteral("2026-11-25"), &err, &st);
            QVERIFY2(!bin.isEmpty(), qPrintable(err));
            QCOMPARE(st.format, QStringLiteral("tar1090-db"));
            QCOMPARE(st.records, 4);   // the miscode is left out
            QCOMPARE(st.military, 1);
            WorldAircraftDb db;
            QVERIFY(db.load(bin));
            QVERIFY(db.lookup(0x43C5E9)->military);
            QCOMPARE(db.lookup(0x43C5E9)->description, QStringLiteral("AIRBUS A-400M"));
            QCOMPARE(db.lookup(0x4CA123)->description, QStringLiteral("AIRBUS A-320neo;special"));
            QCOMPARE(db.lookup(0x4CA123)->year, 2019);
            QVERIFY(db.lookup(0x4CA123)->owner.isEmpty());
            QCOMPARE(db.lookup(0xA71D34)->owner, QStringLiteral("ALASKA AIRLINES INC"));
            QCOMPARE(db.findRegistration(QStringLiteral("zm415")), QList<uint32_t>{0x43C5E9});
        }
        QVERIFY(WorldAircraftDb::build(QByteArray(), QString(), QString(), &err).isEmpty());
        QVERIFY(WorldAircraftDb::build(gzip(kTar1090).left(30), QString(), QString(), &err).isEmpty());
        QVERIFY(!WorldAircraftDb().load(QByteArrayLiteral("SDRWLD01garbage")));
    }

    void organisations()
    {
        for (const char* yes : {"ALASKA AIRLINES INC", "ADAC Luftrettung gGmbH", "US CUSTOMS & BORDER PROTECTION",
                                "STATE POLICE DEPT", "FARMINGDALE STATE UNIVERSITY", "Qantas Airways", "IAL CORP"})
            QVERIFY2(looksLikeOrganisation(QString::fromUtf8(yes)), yes);
        for (const char* no : {"WHITE JEFF", "CICERO JOHN M", "SHEARER SCOTT S, SHEARER SUSAN M", "CANCELLED/NOT ASSIGNED",
                               "HENRY MICHAEL TODD TRUSTEE", ""})
            QVERIFY2(!looksLikeOrganisation(QString::fromUtf8(no)), no);
    }

    void buildAndLookup()
    {
        QTemporaryDir dir;
        writeFile(dir.filePath(QStringLiteral("MASTER.txt")), kMaster);
        writeFile(dir.filePath(QStringLiteral("ACFTREF.txt")), kAcftref);
        QString err;
        int count = 0;
        const QByteArray data = AircraftDb::buildFromFaa(dir.filePath(QStringLiteral("MASTER.txt")),
                                                         dir.filePath(QStringLiteral("ACFTREF.txt")), &err, &count);
        QVERIFY2(!data.isEmpty(), qPrintable(err));
        QCOMPARE(count, 4);
        AircraftDb db;
        QVERIFY2(db.load(data, &err), qPrintable(err));
        QCOMPARE(db.size(), 4);
        QCOMPARE(db.dataDate(), QStringLiteral("2026-11-17"));

        auto a = db.lookup(0xA00001);
        QVERIFY(a);
        QCOMPARE(a->registration, QStringLiteral("N1"));
        QCOMPARE(a->aircraft(), QStringLiteral("CESSNA 172S"));
        QCOMPARE(a->year, 1998);
        QCOMPARE(a->owner, QStringLiteral("SKYWAYS CHARTER LLC"));   // company: kept
        QVERIFY(!a->rotorcraft());

        a = db.lookup(0xADF7C7);
        QVERIFY(a);
        QVERIFY(a->owner.isEmpty());   // private owner: never stored
        QVERIFY(!data.contains("DOE JOHN"));

        a = db.lookup(0xA004B3);
        QVERIFY(a);
        QVERIFY(a->rotorcraft());
        QCOMPARE(a->aircraft(), QStringLiteral("BELL 407"));
        QCOMPARE(faaEngineName(a->engineType), QStringLiteral("Turboshaft"));

        // amateur-built: the builder's name is replaced by the kit maker
        a = db.lookup(0xA00725);
        QVERIFY(a);
        QCOMPARE(a->aircraft(), QStringLiteral("VANS AIRCRAFT RV-7"));
        QVERIFY(a->owner.isEmpty());
        QVERIFY(!data.contains("SMITH JANE"));

        QVERIFY(!db.lookup(0xA00004));
        QVERIFY(!db.load(QByteArray("garbage"), &err));
    }

    void builtinAndTracker()
    {
        AircraftDb::loadDefault(QString());
        const auto db = AircraftDb::current();
        QVERIFY(db);
        QVERIFY(db->size() > 250000);
        QVERIFY(!db->dataDate().isEmpty());

        // the tracker adds the registry entry to its events
        const auto known = db->lookup(0xA004B3);   // N100 in the real registry
        QVERIFY(known);
        AircraftTracker t;
        Decoder d;
        const QByteArray f = buildIdentification(0xA004B3, QStringLiteral("TEST1"));
        auto m = d.decode(reinterpret_cast<const uint8_t*>(f.constData()), 0);
        QVERIFY(m);
        const QList<Event> ev = t.update(*m, 0);
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].payload.value(QStringLiteral("registration")).toString(), QStringLiteral("N100"));
        QCOMPARE(ev[0].payload.value(QStringLiteral("aircraft")).toString(), known->aircraft());
        QVERIFY(ev[0].summary.contains(known->aircraft()));
    }

    void learnedAircraft()
    {
        AircraftDb::loadDefault(QString());
        LearnedAircraftDb& l = LearnedAircraftDb::instance();
        l.clear();
        // a US military C-17 (not in the FAA registry)
        LearnedAircraft c17;
        c17.registration = QStringLiteral("05-5140");
        c17.typeCode = QStringLiteral("c17");
        c17.description = QStringLiteral("BOEING C-17A  Globemaster III");
        c17.owner = QStringLiteral("United States Air Force");
        c17.military = true;
        c17.source = QStringLiteral("adsb.fi");
        c17.learnedMs = 1795000000000LL;
        QVERIFY(l.learn(0xAE07E1, c17));
        QVERIFY(!l.learn(0xAE07E1, c17));   // nothing new
        // an army helicopter
        LearnedAircraft h60;
        h60.typeCode = QStringLiteral("H60");
        h60.military = true;
        h60.source = QStringLiteral("adsb.fi");
        QVERIFY(l.learn(0xAE1F45, h60));
        // a foreign civil aircraft: kept, but never its owner
        LearnedAircraft dl;
        dl.registration = QStringLiteral("D-EABC");
        dl.typeCode = QStringLiteral("C172");
        dl.owner = QStringLiteral("Max Mustermann");
        dl.source = QStringLiteral("adsb.lol");
        QVERIFY(l.learn(0x3C0001, dl));
        QVERIFY(l.lookup(0x3C0001)->owner.isEmpty());
        // US civil aircraft come from the FAA registry instead
        LearnedAircraft n100;
        n100.typeCode = QStringLiteral("B407");
        QVERIFY(!l.learn(0xA004B3, n100));
        QVERIFY(!l.learn(0x123456, LearnedAircraft{}));   // nothing to learn
        QCOMPARE(l.size(), 3);
        QCOMPARE(l.militaryCount(), 2);

        // combined offline lookup
        auto r = lookupAircraft(0xAE07E1);
        QVERIFY(r);
        QCOMPARE(r->registration, QStringLiteral("05-5140"));
        QCOMPARE(r->aircraft(), QStringLiteral("BOEING C-17A Globemaster III"));
        QCOMPARE(r->typeCode, QStringLiteral("C17"));
        QVERIFY(r->military);
        QVERIFY(r->source.startsWith(QStringLiteral("learned from adsb.fi on ")));
        QVERIFY(lookupAircraft(0xAE1F45)->rotorcraft());
        QCOMPARE(lookupAircraft(0xA004B3)->source, QStringLiteral("FAA registry"));
        QVERIFY(!lookupAircraft(0x777777));

        // saved and loaded again
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("learned_aircraft.json"));
        QVERIFY(l.isDirty());
        QVERIFY(l.save(path));
        QVERIFY(!l.isDirty());
        l.clear();
        QVERIFY(l.load(path));
        QCOMPARE(l.size(), 3);
        QCOMPARE(l.lookup(0xAE07E1)->owner, QStringLiteral("United States Air Force"));

        // the tracker names it and marks a learned-military aircraft with a
        // civil-looking address as military
        LearnedAircraft gaf;
        gaf.typeCode = QStringLiteral("A400");
        gaf.description = QStringLiteral("AIRBUS A-400M Atlas");
        gaf.military = true;
        gaf.source = QStringLiteral("adsb.fi");
        QVERIFY(l.learn(0x3F4567, gaf));
        AircraftTracker t;
        Decoder d;
        const QByteArray f = buildIdentification(0x3F4567, QStringLiteral("XYZ123"));
        auto m = d.decode(reinterpret_cast<const uint8_t*>(f.constData()), 1000);
        QVERIFY(m);
        const QList<Event> ev = t.update(*m, 1000);
        QCOMPARE(ev.size(), 1);
        QCOMPARE(ev[0].payload.value(QStringLiteral("aircraft")).toString(), QStringLiteral("AIRBUS A-400M Atlas"));
        QVERIFY(ev[0].payload.value(QStringLiteral("military")).toBool());
        QVERIFY(ev[0].payload.value(QStringLiteral("aircraft_source")).toString().contains(QStringLiteral("adsb.fi")));
        l.clear();
    }
};

QTEST_GUILESS_MAIN(TestAircraftDb)
#include "test_aircraftdb.moc"
