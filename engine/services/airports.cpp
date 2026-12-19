// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "services/airports.h"

#include <QDate>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <vector>
#include <memory>

namespace sdrint::services {

namespace {

const char* const kAirportsUrl = "https://davidmegginson.github.io/ourairports-data/airports.csv";
const char* const kRunwaysUrl = "https://davidmegginson.github.io/ourairports-data/runways.csv";
const char* const kBuiltin = ":/airports/airports.json";
constexpr double kMinMilRunwayFt = 1000;

// An update must look like the real thing before it replaces anything.
constexpr int kMinTotal = 2000, kMinLarge = 300, kMinMilitary = 200;

double round5(double v)
{
    return std::round(v * 1e5) / 1e5;
}

// column name -> index, from the header row
QHash<QString, int> columns(const QStringList& header)
{
    QHash<QString, int> c;
    for (int i = 0; i < header.size(); ++i)
        c.insert(header[i].trimmed(), i);
    return c;
}

} // namespace

QList<QStringList> parseCsv(const QByteArray& data)
{
    QList<QStringList> rows;
    QStringList row;
    QByteArray field;
    bool quoted = false, fieldStarted = false;
    auto endField = [&] {
        row << QString::fromUtf8(field);
        field.clear();
        fieldStarted = false;
    };
    auto endRow = [&] {
        endField();
        if (!(row.size() == 1 && row[0].isEmpty()))
            rows << row;
        row.clear();
    };
    const qsizetype n = data.size();
    for (qsizetype i = 0; i < n; ++i) {
        const char ch = data[i];
        if (quoted) {
            if (ch == '"') {
                if (i + 1 < n && data[i + 1] == '"') {
                    field += '"';
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                field += ch;
            }
        } else if (ch == '"' && !fieldStarted) {
            quoted = true;
            fieldStarted = true;
        } else if (ch == ',') {
            endField();
        } else if (ch == '\n') {
            endRow();
        } else if (ch != '\r') {
            field += ch;
            fieldStarted = true;
        }
    }
    if (!field.isEmpty() || !row.isEmpty())
        endRow();
    return rows;
}

bool looksMilitary(const QString& name, const QString& keywords)
{
    static const QRegularExpression byName(
        QStringLiteral("\\b(air force base|afb|air base|airbase|air reserve base|arb|air national guard|ang base|"
                       "naval air station|nas|naval air ?field|naval air facility|naval outlying|nolf|naval auxiliary|"
                       "naval station|marine corps air\\w*|mcas|mcaf|army air ?field|aaf|joint base|jrb|raf|military|"
                       "air station|coast guard|base a[ée]rea|fliegerhorst|luftwaffe|a[ée]ronaval|militar|air force)\\b"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression byKeyword(
        QStringLiteral("\\b(military|air force|afb|navy|naval|army|marine corps|usaf|usn|usmc|raf)\\b"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return byName.match(name).hasMatch() || (!keywords.isEmpty() && byKeyword.match(keywords).hasMatch());
}

bool buildAirports(const QByteArray& airportsCsv, const QByteArray& runwaysCsv, const QString& generated,
                   AirportsData* out, QString* error)
{
    auto fail = [&](const QString& m) {
        if (error)
            *error = m;
        return false;
    };
    const QList<QStringList> rw = parseCsv(runwaysCsv);
    const QList<QStringList> ap = parseCsv(airportsCsv);
    if (rw.size() < 2 || ap.size() < 2)
        return fail(QStringLiteral("the downloaded files are empty"));

    // runways: open ones only; longest per airport; geometry where both ends are known
    const QHash<QString, int> rc = columns(rw.first());
    for (const char* k : {"airport_ident", "length_ft", "width_ft", "closed", "le_latitude_deg", "le_longitude_deg",
                          "he_latitude_deg", "he_longitude_deg"})
        if (!rc.contains(QLatin1String(k)))
            return fail(QStringLiteral("runways.csv has no column %1").arg(QLatin1String(k)));
    const int rIdent = rc.value(QStringLiteral("airport_ident")), rLen = rc.value(QStringLiteral("length_ft")),
              rWidth = rc.value(QStringLiteral("width_ft")), rClosed = rc.value(QStringLiteral("closed"));
    const int rPts[4] = {rc.value(QStringLiteral("le_latitude_deg")), rc.value(QStringLiteral("le_longitude_deg")),
                         rc.value(QStringLiteral("he_latitude_deg")), rc.value(QStringLiteral("he_longitude_deg"))};
    const int rMax = *std::max_element(std::begin(rPts), std::end(rPts));
    QHash<QString, QJsonArray> runways;
    QHash<QString, double> longest;
    for (qsizetype i = 1; i < rw.size(); ++i) {
        const QStringList& r = rw[i];
        if (r.size() <= std::max({rIdent, rLen, rWidth, rClosed, rMax}))
            continue;
        if (r[rClosed] == QLatin1String("1"))
            continue;
        const QString& ident = r[rIdent];
        double& lg = longest[ident];
        lg = std::max(lg, r[rLen].toDouble());
        double p[4];
        bool all = true;
        for (int k = 0; k < 4; ++k) {
            bool ok = false;
            p[k] = r[rPts[k]].toDouble(&ok);
            all = all && ok;
        }
        if (!all)
            continue;
        bool wok = false;
        double width = r[rWidth].toDouble(&wok);
        if (!wok || width <= 0)
            width = 100;
        runways[ident].append(QJsonArray{round5(p[0]), round5(p[1]), round5(p[2]), round5(p[3]), int(std::min(width, 400.0))});
    }

    // airports
    const QHash<QString, int> ac = columns(ap.first());
    for (const char* k : {"ident", "type", "name", "latitude_deg", "longitude_deg", "elevation_ft", "icao_code",
                          "iata_code", "gps_code", "keywords"})
        if (!ac.contains(QLatin1String(k)))
            return fail(QStringLiteral("airports.csv has no column %1").arg(QLatin1String(k)));
    const int aIdent = ac.value(QStringLiteral("ident")), aType = ac.value(QStringLiteral("type")),
              aName = ac.value(QStringLiteral("name")), aLat = ac.value(QStringLiteral("latitude_deg")),
              aLon = ac.value(QStringLiteral("longitude_deg")), aElev = ac.value(QStringLiteral("elevation_ft")),
              aIcao = ac.value(QStringLiteral("icao_code")), aIata = ac.value(QStringLiteral("iata_code")),
              aGps = ac.value(QStringLiteral("gps_code")), aKw = ac.value(QStringLiteral("keywords"));
    const int aMax = std::max({aIdent, aType, aName, aLat, aLon, aElev, aIcao, aIata, aGps, aKw});

    struct Row {
        int size;
        QString code;
        QJsonArray json;
    };
    std::vector<Row> rows;
    AirportsData d;
    for (qsizetype i = 1; i < ap.size(); ++i) {
        const QStringList& a = ap[i];
        if (a.size() <= aMax)
            continue;
        int size;
        if (a[aType] == QLatin1String("large_airport"))
            size = 0;
        else if (a[aType] == QLatin1String("medium_airport"))
            size = 1;
        else if (a[aType] == QLatin1String("small_airport"))
            size = 2;
        else
            continue;   // heliports, seaplane bases, balloonports, closed
        const QString name = a[aName].trimmed();
        const QString& ident = a[aIdent];
        bool mil = looksMilitary(name, a[aKw]);
        if (mil && longest.value(ident) < kMinMilRunwayFt)
            mil = false;   // military, but no usable runway
        if (!mil && size == 2)
            continue;      // small civil fields: far too many
        bool okLat = false, okLon = false;
        const double lat = a[aLat].toDouble(&okLat), lon = a[aLon].toDouble(&okLon);
        if (!okLat || !okLon)
            continue;
        const QString code = !a[aIcao].isEmpty() ? a[aIcao] : !a[aGps].isEmpty() ? a[aGps] : ident;
        bool okElev = false;
        const double elev = a[aElev].toDouble(&okElev);
        rows.push_back({size, code,
                        QJsonArray{code, a[aIata], name, round5(lat), round5(lon), size, mil ? 1 : 0,
                                   okElev ? QJsonValue(int(elev)) : QJsonValue(), runways.value(ident)}});
        if (mil)
            ++d.military;
        else if (size == 0)
            ++d.large;
        else
            ++d.medium;
    }
    // large first, so they are drawn last (on top) and win label space
    std::sort(rows.begin(), rows.end(), [](const Row& x, const Row& y) {
        return x.size != y.size ? x.size < y.size : x.code < y.code;
    });
    QJsonArray list;
    for (const Row& r : rows)
        list.append(r.json);
    d.total = int(rows.size());
    d.generated = generated;
    const QJsonObject doc{
        {QStringLiteral("v"), 1},
        {QStringLiteral("source"), QStringLiteral("OurAirports (public domain), https://ourairports.com/data/")},
        {QStringLiteral("generated"), generated},
        {QStringLiteral("fields"), QJsonArray{QStringLiteral("code"), QStringLiteral("iata"), QStringLiteral("name"),
                                              QStringLiteral("lat"), QStringLiteral("lon"),
                                              QStringLiteral("size(0 large,1 medium,2 small)"), QStringLiteral("military"),
                                              QStringLiteral("elevation_ft"),
                                              QStringLiteral("runways [[lat1,lon1,lat2,lon2,width_ft],...]")}},
        {QStringLiteral("airports"), list},
    };
    d.json = QJsonDocument(doc).toJson(QJsonDocument::Compact);
    *out = d;
    return true;
}

// ------------------------------------------------------------------ store

AirportsStore::AirportsStore(const QString& savedFile, QObject* parent) : QObject(parent), m_savedFile(savedFile)
{
    if (QFileInfo::exists(m_savedFile) && loadFile(m_savedFile, &m_current)) {
        m_currentIsUpdate = true;
    } else if (!loadFile(QString::fromLatin1(kBuiltin), &m_current)) {
        m_current = {};
        m_current.json = QByteArrayLiteral("{\"v\":1,\"airports\":[]}");
    }
}

AirportsStore::~AirportsStore()
{
    for (QNetworkReply* r : {m_airportsReply, m_runwaysReply})
        if (r)
            r->abort();
}

bool AirportsStore::loadFile(const QString& path, AirportsData* out) const
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray bytes = f.readAll();
    const QJsonObject o = QJsonDocument::fromJson(bytes).object();
    const QJsonArray list = o.value(QStringLiteral("airports")).toArray();
    if (o.value(QStringLiteral("v")).toInt() != 1 || list.size() < kMinTotal)
        return false;
    AirportsData d;
    d.json = bytes;
    d.generated = o.value(QStringLiteral("generated")).toString();
    d.total = int(list.size());
    for (const QJsonValue& v : list) {
        const QJsonArray a = v.toArray();
        if (a.at(6).toInt())
            ++d.military;
        else if (a.at(5).toInt() == 0)
            ++d.large;
        else
            ++d.medium;
    }
    *out = d;
    return true;
}

QJsonObject AirportsStore::info() const
{
    QJsonObject o{
        {QStringLiteral("source"), m_currentIsUpdate ? QStringLiteral("updated") : QStringLiteral("built-in")},
        {QStringLiteral("generated"), m_current.generated},
        {QStringLiteral("total"), m_current.total},
        {QStringLiteral("large"), m_current.large},
        {QStringLiteral("medium"), m_current.medium},
        {QStringLiteral("military"), m_current.military},
        {QStringLiteral("updating"), m_updating},
    };
    if (m_lastTime.isValid())
        o.insert(QStringLiteral("last"), QJsonObject{{QStringLiteral("ok"), m_lastOk},
                                                     {QStringLiteral("message"), m_lastMessage},
                                                     {QStringLiteral("time"), m_lastTime.toString(Qt::ISODate)}});
    return o;
}

bool AirportsStore::startUpdate()
{
    if (m_updating)
        return false;
    m_updating = true;
    if (!m_nam)
        m_nam = new QNetworkAccessManager(this);
    auto get = [this](const char* url) {
        QNetworkRequest req{QUrl(QString::fromLatin1(url))};
        req.setTransferTimeout(120000);
        req.setHeader(QNetworkRequest::UserAgentHeader, QByteArrayLiteral("sdrint"));
        QNetworkReply* reply = m_nam->get(req);
        connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 got, qint64) {
            if (got > kMaxDownloadBytes)
                reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this] {
            if (--m_pending == 0)
                downloadsDone();
        });
        return reply;
    };
    m_pending = 2;
    m_airportsReply = get(kAirportsUrl);
    m_runwaysReply = get(kRunwaysUrl);
    return true;
}

void AirportsStore::downloadsDone()
{
    QNetworkReply* replies[2] = {m_airportsReply, m_runwaysReply};
    m_airportsReply = m_runwaysReply = nullptr;
    QByteArray body[2];
    QString problem;
    for (int i = 0; i < 2; ++i) {
        QNetworkReply* r = replies[i];
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (problem.isEmpty() && r->error() != QNetworkReply::NoError)
            problem = r->error() == QNetworkReply::OperationCanceledError
                          ? QStringLiteral("the download was too large or was cancelled")
                          : QStringLiteral("download failed: %1").arg(r->errorString());
        else if (problem.isEmpty() && status != 200)
            problem = QStringLiteral("download failed: HTTP %1").arg(status);
        else
            body[i] = r->readAll();
        r->deleteLater();
    }
    if (!problem.isEmpty()) {
        finish(false, problem);
        return;
    }

    // convert in a worker thread (a few hundred ms; longer on a Pi)
    auto result = std::make_shared<AirportsData>();
    auto err = std::make_shared<QString>();
    auto ok = std::make_shared<bool>(false);
    const QString today = QDate::currentDate().toString(Qt::ISODate);
    QThread* t = QThread::create([=, a = body[0], rw = body[1]] { *ok = buildAirports(a, rw, today, result.get(), err.get()); });
    connect(t, &QThread::finished, this, [this, t, result, err, ok] {
        t->deleteLater();
        if (!*ok) {
            finish(false, QStringLiteral("conversion failed: %1").arg(*err));
            return;
        }
        if (result->total < kMinTotal || result->large < kMinLarge || result->military < kMinMilitary) {
            finish(false, QStringLiteral("the new data looks incomplete (%1 airfields, %2 large, %3 military); kept the current data")
                              .arg(result->total).arg(result->large).arg(result->military));
            return;
        }
        // atomic: the old file stays untouched unless the new one is written completely
        QSaveFile f(m_savedFile);
        if (!f.open(QIODevice::WriteOnly) || f.write(result->json) != result->json.size() || !f.commit()) {
            finish(false, QStringLiteral("could not save %1: %2").arg(m_savedFile, f.errorString()));
            return;
        }
        m_current = *result;
        m_currentIsUpdate = true;
        finish(true, QStringLiteral("updated: %1 airfields (%2 large, %3 medium, %4 military)")
                         .arg(m_current.total).arg(m_current.large).arg(m_current.medium).arg(m_current.military));
    });
    t->start();
}

void AirportsStore::finish(bool ok, const QString& message)
{
    m_updating = false;
    m_lastOk = ok;
    m_lastMessage = message;
    m_lastTime = QDateTime::currentDateTimeUtc();
    emit updateFinished(ok, message);
}

} // namespace sdrint::services
