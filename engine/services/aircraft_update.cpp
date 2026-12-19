// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "services/aircraft_update.h"

#include "adsb/aircraft_db.h"
#include "adsb/learned_db.h"
#include "adsb/world_db.h"

#include <QDate>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QScopeGuard>
#include <QThread>
#include <QTimer>
#include <functional>
#include <memory>
#ifdef __GLIBC__
#include <malloc.h>
#endif

namespace sdrint::services {

namespace {
struct Source {
    const char* name;
    const char* url;
};
// tried in order: ADS-B Exchange's daily database, then the tar1090-db copy
const Source kSources[] = {
    {"ADS-B Exchange", "https://downloads.adsbexchange.com/downloads/basic-ac-db.json.gz"},
    {"tar1090-db", "https://github.com/wiedehopf/tar1090-db/raw/refs/heads/csv/aircraft.csv.gz"},
};
constexpr int kSourceCount = int(sizeof(kSources) / sizeof(kSources[0]));
} // namespace

AircraftDbStore::AircraftDbStore(const QString& dataDir, QObject* parent) : QObject(parent), m_dataDir(dataDir) {}

AircraftDbStore::~AircraftDbStore()
{
    if (m_reply)
        m_reply->abort();
}

QJsonObject AircraftDbStore::info() const
{
    QJsonObject o;
    if (const auto faa = adsb::AircraftDb::current())
        o.insert(QStringLiteral("faa"), QJsonObject{{QStringLiteral("count"), faa->size()}, {QStringLiteral("date"), faa->dataDate()}});
    QJsonObject w{{QStringLiteral("installed"), false}};
    if (const auto world = adsb::WorldAircraftDb::current()) {
        w = {{QStringLiteral("installed"), true},
             {QStringLiteral("count"), world->size()},
             {QStringLiteral("military"), world->militaryCount()},
             {QStringLiteral("source"), world->source()},
             {QStringLiteral("date"), world->date()},
             {QStringLiteral("bytes"), double(QFileInfo(adsb::WorldAircraftDb::savedPath(m_dataDir)).size())}};
    }
    o.insert(QStringLiteral("world"), w);
    o.insert(QStringLiteral("learned"), adsb::LearnedAircraftDb::instance().size());
    o.insert(QStringLiteral("updating"), m_updating);
    if (m_updating)
        o.insert(QStringLiteral("progress"), m_progress);
    if (m_lastTime.isValid())
        o.insert(QStringLiteral("last"), QJsonObject{{QStringLiteral("ok"), m_lastOk},
                                                     {QStringLiteral("message"), m_lastMessage},
                                                     {QStringLiteral("time"), m_lastTime.toString(Qt::ISODate)}});
    return o;
}

bool AircraftDbStore::startUpdate()
{
    if (m_updating)
        return false;
    m_updating = true;
    download(0, QString());
    return true;
}

void AircraftDbStore::download(int i, const QString& earlierProblem)
{
    if (!m_nam)
        m_nam = new QNetworkAccessManager(this);
    QNetworkRequest req{QUrl(QString::fromLatin1(kSources[i].url))};
    req.setTransferTimeout(180000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setHeader(QNetworkRequest::UserAgentHeader, QByteArrayLiteral("sdrint"));
    m_progress = QStringLiteral("downloading from %1").arg(QString::fromLatin1(kSources[i].name));
    QNetworkReply* reply = m_nam->get(req);
    m_reply = reply;
    connect(reply, &QNetworkReply::downloadProgress, reply, [this, reply, i](qint64 got, qint64 total) {
        if (got > kMaxDownloadBytes) {
            reply->abort();
            return;
        }
        m_progress = total > 0 ? QStringLiteral("downloading from %1: %2 of %3 MB")
                                     .arg(QString::fromLatin1(kSources[i].name))
                                     .arg(got / 1e6, 0, 'f', 1)
                                     .arg(total / 1e6, 0, 'f', 1)
                               : QStringLiteral("downloading from %1: %2 MB").arg(QString::fromLatin1(kSources[i].name)).arg(got / 1e6, 0, 'f', 1);
    });
    connect(reply, &QNetworkReply::finished, this, [this, i, reply, earlierProblem] { downloaded(i, reply, earlierProblem); });
}

void AircraftDbStore::downloaded(int i, QNetworkReply* reply, const QString& earlierProblem)
{
    m_reply = nullptr;
    reply->deleteLater();
    const QString name = QString::fromLatin1(kSources[i].name);
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QString problem;
    if (reply->error() == QNetworkReply::OperationCanceledError)
        problem = QStringLiteral("%1: the download was too large or was cancelled").arg(name);
    else if (reply->error() != QNetworkReply::NoError)
        problem = QStringLiteral("%1: %2").arg(name, reply->errorString());
    else if (status != 200)
        problem = QStringLiteral("%1: HTTP %2").arg(name).arg(status);
    const QByteArray body = problem.isEmpty() ? reply->readAll() : QByteArray();
    const QString problems = earlierProblem.isEmpty() ? problem : earlierProblem + QStringLiteral("; ") + problem;
    if (!problem.isEmpty()) {
        if (i + 1 < kSourceCount)
            download(i + 1, problems);
        else
            finish(false, QStringLiteral("download failed (%1)").arg(problems));
        return;
    }

    m_progress = QStringLiteral("converting %1 MB from %2").arg(body.size() / 1e6, 0, 'f', 1).arg(name);
    convert(body, name, QDate::currentDate().toString(Qt::ISODate), true, [this, i, problems](const QString& problem) {
        const QString all = problems.isEmpty() ? problem : problems + QStringLiteral("; ") + problem;
        if (i + 1 < kSourceCount)
            download(i + 1, all);
        else
            finish(false, QStringLiteral("kept the current data (%1)").arg(all));
    });
}

bool AircraftDbStore::startImport(const QString& filePath, QString* error)
{
    if (m_updating) {
        if (error)
            *error = QStringLiteral("an update is already running");
        return false;
    }
    QFile in(filePath);
    if (in.size() > kMaxDownloadBytes * 4) {
        if (error)
            *error = QStringLiteral("%1 is too large for an aircraft database").arg(QFileInfo(filePath).fileName());
        return false;
    }
    if (!in.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("cannot open %1: %2").arg(filePath, in.errorString());
        return false;
    }
    const QByteArray body = in.readAll();
    m_updating = true;
    const QString name = QFileInfo(filePath).fileName();
    m_progress = QStringLiteral("converting %1").arg(name);
    const QString date = QFileInfo(filePath).lastModified().date().toString(Qt::ISODate);
    // A local file may be a partial or regional database: accept any size.
    convert(body, QString(), date, false, [this, name](const QString& problem) {
        finish(false, QStringLiteral("%1: kept the current data (%2)").arg(name, problem));
    });
    return true;
}

void AircraftDbStore::convert(const QByteArray& body, const QString& name, const QString& date, bool requireFull,
                              std::function<void(const QString&)> onFail)
{
    // convert on a worker thread (a few seconds; longer on a Pi)
    struct Result {
        QByteArray bin;
        QString error;
        adsb::WorldAircraftDb::BuildStats stats;
        std::shared_ptr<adsb::WorldAircraftDb> db;
    };
    auto res = std::make_shared<Result>();
    QThread* t = QThread::create([res, body, name, date] {
        res->bin = adsb::WorldAircraftDb::build(body, name, date, &res->error, &res->stats);
        if (res->bin.isEmpty())
            return;
        auto db = std::make_shared<adsb::WorldAircraftDb>();
        if (db->load(res->bin, &res->error))
            res->db = db;
    });
    connect(t, &QThread::finished, this, [this, t, res, name, requireFull, onFail] {
        t->deleteLater();
        // the conversion briefly needs ~150 MB; give it back to the system
        const auto trim = qScopeGuard([res] {
            res->bin.clear();
            res->bin.squeeze();
#ifdef __GLIBC__
            QTimer::singleShot(0, [] { malloc_trim(0); });
#endif
        });
        const QString label = name.isEmpty() ? QStringLiteral("file") : name;
        if (!res->db) {
            onFail(QStringLiteral("%1: conversion failed: %2").arg(label, res->error));
            return;
        }
        if (requireFull && res->stats.records < adsb::WorldAircraftDb::kMinRecords) {
            onFail(QStringLiteral("%1: only %2 aircraft, which looks incomplete").arg(label).arg(res->stats.records));
            return;
        }
        const QString path = adsb::WorldAircraftDb::savedPath(m_dataDir);
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(res->bin) != res->bin.size() || !f.commit()) {
            finish(false, QStringLiteral("could not save %1: %2").arg(path, f.errorString()));
            return;
        }
        adsb::WorldAircraftDb::setCurrent(res->db);
        finish(true, QStringLiteral("installed %1 aircraft (%2 military) from the %3 data")
                         .arg(QLocale(QLocale::English).toString(res->stats.records),
                              QLocale(QLocale::English).toString(res->stats.military),
                              name.isEmpty() ? res->stats.format : name));
    });
    t->start();
}

bool AircraftDbStore::remove(QString* error)
{
    if (m_updating) {
        *error = QStringLiteral("a download is running");
        return false;
    }
    const QString path = adsb::WorldAircraftDb::savedPath(m_dataDir);
    if (QFile::exists(path) && !QFile::remove(path)) {
        *error = QStringLiteral("could not delete %1").arg(path);
        return false;
    }
    adsb::WorldAircraftDb::setCurrent(nullptr);
    return true;
}

void AircraftDbStore::finish(bool ok, const QString& message)
{
    m_updating = false;
    m_progress.clear();
    m_lastOk = ok;
    m_lastMessage = message;
    m_lastTime = QDateTime::currentDateTimeUtc();
    emit updateFinished(ok, message);
}

} // namespace sdrint::services
