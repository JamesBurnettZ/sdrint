// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "core/database.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace sdrint {

namespace {

QVariant optToVar(const std::optional<double>& v)
{
    return v ? QVariant(*v) : QVariant(QMetaType(QMetaType::Double));
}

std::optional<double> varToOpt(const QVariant& v)
{
    if (v.isNull())
        return std::nullopt;
    return v.toDouble();
}

QString escapeLike(QString s)
{
    s.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    s.replace(QLatin1Char('%'), QStringLiteral("\\%"));
    s.replace(QLatin1Char('_'), QStringLiteral("\\_"));
    return s;
}

Event eventFromQuery(const QSqlQuery& q)
{
    Event e;
    e.id = q.value(0).toLongLong();
    e.tsMs = parseIsoUtc(q.value(1).toString());
    e.source = q.value(2).toString();
    e.sourceId = q.value(3).toString();
    e.lat = varToOpt(q.value(4));
    e.lon = varToOpt(q.value(5));
    e.altitudeM = varToOpt(q.value(6));
    e.speedKmh = varToOpt(q.value(7));
    e.headingDeg = varToOpt(q.value(8));
    e.freqMhz = q.value(9).toDouble();
    e.summary = q.value(10).toString();
    e.payload = QJsonDocument::fromJson(q.value(11).toByteArray()).object();
    e.name = e.payload.value(QStringLiteral("name")).toString();
    return e;
}

EntityState entityFromQuery(const QSqlQuery& q)
{
    EntityState s;
    s.source = q.value(0).toString();
    s.sourceId = q.value(1).toString();
    s.name = q.value(2).toString();
    s.lat = varToOpt(q.value(3));
    s.lon = varToOpt(q.value(4));
    s.altitudeM = varToOpt(q.value(5));
    s.speedKmh = varToOpt(q.value(6));
    s.headingDeg = varToOpt(q.value(7));
    s.firstSeenMs = parseIsoUtc(q.value(8).toString());
    s.lastSeenMs = parseIsoUtc(q.value(9).toString());
    s.eventCount = q.value(10).toLongLong();
    s.lastSummary = q.value(11).toString();
    // "<ts_utc>|<payload>" of the latest weather report
    const QString wx = q.value(12).toString();
    const qsizetype bar = wx.indexOf(QLatin1Char('|'));
    if (bar > 0) {
        s.weather = QJsonDocument::fromJson(wx.mid(bar + 1).toUtf8()).object().value(QStringLiteral("weather")).toObject();
        if (!s.weather.isEmpty())
            s.weatherMs = parseIsoUtc(wx.left(bar));
    }
    return s;
}

const char* kEntityColumns =
    "source, source_id, name, lat, lon, altitude_m, speed_kmh, heading_deg, "
    "first_seen, last_seen, event_count, last_summary, "
    // the latest weather report: a weather station also sends status and
    // telemetry packets in between, so last_summary is not enough
    "CASE WHEN source = 'aprs' THEN (SELECT ev.ts_utc || '|' || ev.payload FROM events ev"
    " WHERE ev.source = entities.source AND ev.source_id = entities.source_id"
    " AND (ev.summary = 'Weather' OR ev.summary LIKE 'Weather,%') ORDER BY ev.ts_utc DESC LIMIT 1) END";

} // namespace

Database::Database(const QString& connectionName) : m_conn(connectionName) {}

Database::~Database() { close(); }

QSqlDatabase Database::db() const { return QSqlDatabase::database(m_conn, false); }

bool Database::open(const QString& path, QString* error)
{
    close();
    QDir().mkpath(QFileInfo(path).absolutePath());
    {
        QSqlDatabase d = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_conn);
        d.setDatabaseName(path);
        // The UI reads on a second connection while the
        // worker writes: wait for a lock instead of failing with SQLITE_BUSY.
        d.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=5000"));
        if (!d.open()) {
            if (error)
                *error = d.lastError().text();
            d = QSqlDatabase();
            QSqlDatabase::removeDatabase(m_conn);
            return false;
        }
    }
    m_open = true;
    if (!createSchema(error)) {
        close();
        return false;
    }
    return true;
}

void Database::close()
{
    if (!QSqlDatabase::contains(m_conn))
        return;
    {
        QSqlDatabase d = QSqlDatabase::database(m_conn, false);
        if (d.isOpen())
            d.close();
    }
    QSqlDatabase::removeDatabase(m_conn);
    m_open = false;
}

bool Database::isOpen() const { return m_open; }

QString Database::journalMode() const
{
    QSqlQuery q(db());
    if (q.exec(QStringLiteral("PRAGMA journal_mode")) && q.next())
        return q.value(0).toString();
    return {};
}

bool Database::createSchema(QString* error)
{
    QSqlQuery q(db());
    const char* stmts[] = {
        "PRAGMA journal_mode=WAL",
        "PRAGMA synchronous=NORMAL",
        "CREATE TABLE IF NOT EXISTS events ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " ts_utc TEXT NOT NULL,"
        " source TEXT NOT NULL,"
        " source_id TEXT NOT NULL,"
        " lat REAL, lon REAL,"
        " altitude_m REAL, speed_kmh REAL, heading_deg REAL,"
        " freq_mhz REAL,"
        " summary TEXT,"
        " payload TEXT)",
        "CREATE INDEX IF NOT EXISTS idx_events_ts ON events(ts_utc)",
        "CREATE INDEX IF NOT EXISTS idx_events_src ON events(source, source_id, ts_utc)",
        "CREATE TABLE IF NOT EXISTS entities ("
        " source TEXT NOT NULL,"
        " source_id TEXT NOT NULL,"
        " name TEXT,"
        " lat REAL, lon REAL,"
        " altitude_m REAL, speed_kmh REAL, heading_deg REAL,"
        " first_seen TEXT NOT NULL,"
        " last_seen TEXT NOT NULL,"
        " event_count INTEGER NOT NULL DEFAULT 0,"
        " last_summary TEXT,"
        " PRIMARY KEY (source, source_id))",
        "CREATE INDEX IF NOT EXISTS idx_entities_seen ON entities(last_seen)",
    };
    for (const char* s : stmts) {
        if (!q.exec(QString::fromLatin1(s))) {
            if (error)
                *error = q.lastError().text();
            return false;
        }
    }
    return true;
}

bool Database::insertEvents(QList<Event>& events, QString* error)
{
    if (!m_open || events.isEmpty())
        return m_open;
    QSqlDatabase d = db();
    if (!d.transaction()) {
        if (error)
            *error = d.lastError().text();
        return false;
    }
    QSqlQuery ins(d);
    ins.prepare(QStringLiteral(
        "INSERT INTO events (ts_utc, source, source_id, lat, lon, altitude_m, speed_kmh,"
        " heading_deg, freq_mhz, summary, payload) VALUES (?,?,?,?,?,?,?,?,?,?,?)"));
    QSqlQuery up(d);
    up.prepare(QStringLiteral(
        "INSERT INTO entities (source, source_id, name, lat, lon, altitude_m, speed_kmh,"
        " heading_deg, first_seen, last_seen, event_count, last_summary)"
        " VALUES (?,?,?,?,?,?,?,?,?,?,1,?)"
        " ON CONFLICT(source, source_id) DO UPDATE SET"
        "  name = COALESCE(NULLIF(excluded.name, ''), entities.name),"
        "  lat = COALESCE(excluded.lat, entities.lat),"
        "  lon = COALESCE(excluded.lon, entities.lon),"
        "  altitude_m = COALESCE(excluded.altitude_m, entities.altitude_m),"
        "  speed_kmh = COALESCE(excluded.speed_kmh, entities.speed_kmh),"
        "  heading_deg = COALESCE(excluded.heading_deg, entities.heading_deg),"
        "  first_seen = MIN(entities.first_seen, excluded.first_seen),"
        "  last_seen = MAX(entities.last_seen, excluded.last_seen),"
        "  event_count = entities.event_count + 1,"
        "  last_summary = excluded.last_summary"));

    for (Event& e : events) {
        const QString ts = isoUtc(e.tsMs);
        ins.addBindValue(ts);
        ins.addBindValue(e.source);
        ins.addBindValue(e.sourceId);
        ins.addBindValue(optToVar(e.lat));
        ins.addBindValue(optToVar(e.lon));
        ins.addBindValue(optToVar(e.altitudeM));
        ins.addBindValue(optToVar(e.speedKmh));
        ins.addBindValue(optToVar(e.headingDeg));
        ins.addBindValue(e.freqMhz);
        ins.addBindValue(e.summary);
        QJsonObject payload = e.payload;
        if (!e.name.isEmpty() && !payload.contains(QStringLiteral("name")))
            payload.insert(QStringLiteral("name"), e.name);
        ins.addBindValue(QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact)));
        if (!ins.exec()) {
            if (error)
                *error = ins.lastError().text();
            d.rollback();
            return false;
        }
        e.id = ins.lastInsertId().toLongLong();
        if (!isContact(e))
            continue;   // a packet, not a contact

        up.addBindValue(e.source);
        up.addBindValue(e.sourceId);
        up.addBindValue(e.name);
        up.addBindValue(optToVar(e.lat));
        up.addBindValue(optToVar(e.lon));
        up.addBindValue(optToVar(e.altitudeM));
        up.addBindValue(optToVar(e.speedKmh));
        up.addBindValue(optToVar(e.headingDeg));
        up.addBindValue(ts);
        up.addBindValue(ts);
        up.addBindValue(e.summary);
        if (!up.exec()) {
            if (error)
                *error = up.lastError().text();
            d.rollback();
            return false;
        }
    }
    if (!d.commit()) {
        if (error)
            *error = d.lastError().text();
        return false;
    }
    return true;
}

QList<Event> Database::queryEvents(const EventFilter& f, qint64 nowMs) const
{
    QList<Event> out;
    if (!m_open)
        return out;
    QString sql = QStringLiteral(
        "SELECT id, ts_utc, source, source_id, lat, lon, altitude_m, speed_kmh, heading_deg,"
        " freq_mhz, summary, payload FROM events WHERE 1=1");
    QVariantList binds;
    if ((f.sources & EventFilter::All) == 0)
        return out;
    {   // always restrict to known sources: rows from removed sources stay hidden
        QStringList in;
        for (const QString& src : eventSourceIds())
            if (f.sources & sourceBit(src))
                in << src;
        sql += QStringLiteral(" AND source IN (%1)").arg(QStringList(in.size(), QStringLiteral("?")).join(QLatin1Char(',')));
        for (const QString& s : in)
            binds << s;
    }
    if (f.windowMs > 0) {
        sql += QStringLiteral(" AND ts_utc >= ?");
        binds << isoUtc(nowMs - f.windowMs);
    }
    if (f.sinceMs > 0) {
        sql += QStringLiteral(" AND ts_utc > ?");
        binds << isoUtc(f.sinceMs);
    }
    if (f.onlyWithPosition)
        sql += QStringLiteral(" AND lat IS NOT NULL AND lon IS NOT NULL");
    if (!f.station.isEmpty()) {
        sql += QStringLiteral(" AND source_id = ? AND source = ?");
        binds << f.station << f.stationSource;
    }
    if (!f.text.isEmpty()) {
        sql += QStringLiteral(" AND (source_id LIKE ? ESCAPE '\\' OR summary LIKE ? ESCAPE '\\')");
        const QString pat = QLatin1Char('%') + escapeLike(f.text) + QLatin1Char('%');
        binds << pat << pat;
    }
    sql += QStringLiteral(" ORDER BY ts_utc DESC, id DESC LIMIT ?");
    binds << (f.limit > 0 ? f.limit : 5000);

    QSqlQuery q(db());
    q.setForwardOnly(true);
    q.prepare(sql);
    for (const QVariant& b : binds)
        q.addBindValue(b);
    if (!q.exec())
        return out;
    while (q.next())
        out.append(eventFromQuery(q));
    return out;
}

QList<EntityState> Database::queryEntities(qint64 sinceMs, qint64 nowMs) const
{
    QList<EntityState> out;
    if (!m_open)
        return out;
    QSqlQuery q(db());
    q.setForwardOnly(true);
    // rows from removed sources stay hidden
    QString sql = QStringLiteral("SELECT %1 FROM entities WHERE source IN (%2)")
                      .arg(QLatin1String(kEntityColumns), QStringList(eventSourceIds().size(), QStringLiteral("?")).join(QLatin1Char(',')));
    if (sinceMs > 0)
        sql += QStringLiteral(" AND last_seen >= ?");
    sql += QStringLiteral(" ORDER BY last_seen DESC");
    q.prepare(sql);
    for (const QString& s : eventSourceIds())
        q.addBindValue(s);
    if (sinceMs > 0)
        q.addBindValue(isoUtc(nowMs - sinceMs));
    if (!q.exec())
        return out;
    while (q.next())
        out.append(entityFromQuery(q));
    return out;
}

std::optional<EntityState> Database::entity(const QString& source, const QString& sourceId) const
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("SELECT %1 FROM entities WHERE source = ? AND source_id = ?")
                  .arg(QLatin1String(kEntityColumns)));
    q.addBindValue(source);
    q.addBindValue(sourceId);
    if (q.exec() && q.next())
        return entityFromQuery(q);
    return std::nullopt;
}

qint64 Database::totalEvents() const
{
    QSqlQuery q(db());
    if (q.exec(QStringLiteral("SELECT COUNT(*) FROM events")) && q.next())
        return q.value(0).toLongLong();
    return 0;
}

qint64 Database::eventsSince(qint64 sinceTsMs) const
{
    QSqlQuery q(db());
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM events WHERE ts_utc >= ?"));
    q.addBindValue(isoUtc(sinceTsMs));
    if (q.exec() && q.next())
        return q.value(0).toLongLong();
    return 0;
}

// ------------------------------------------------------------ DatabaseWorker

DatabaseWorker::DatabaseWorker(QObject* parent) : QObject(parent) {}

DatabaseWorker::~DatabaseWorker() { delete m_db; }

void DatabaseWorker::openDatabase(const QString& path)
{
    if (!m_flushTimer) {
        m_flushTimer = new QTimer(this);
        m_flushTimer->setInterval(200);
        connect(m_flushTimer, &QTimer::timeout, this, &DatabaseWorker::flush);
    }
    delete m_db;
    m_db = new Database(QStringLiteral("sdrint-worker-%1").arg(quintptr(this)));
    QString err;
    const bool ok = m_db->open(path, &err);
    if (ok)
        m_flushTimer->start();
    emit opened(ok, err);
    if (ok)
        requestStats();
}

void DatabaseWorker::submit(const Event& event)
{
    m_pending.append(event);
    if (m_pending.size() >= 500)
        flush();
}

void DatabaseWorker::flush()
{
    if (m_pending.isEmpty() || !m_db)
        return;
    QList<Event> batch;
    batch.swap(m_pending);
    QString err;
    if (!m_db->insertEvents(batch, &err)) {
        emit error(QStringLiteral("Database write failed: %1").arg(err));
        return;
    }
    emit eventsStored(batch);
}

void DatabaseWorker::requestEvents(int requestId, const EventFilter& filter)
{
    flush();
    emit eventsResult(requestId, m_db ? m_db->queryEvents(filter, nowUtcMs()) : QList<Event>{});
}

void DatabaseWorker::requestEntities(int requestId, qint64 sinceMs)
{
    flush();
    emit entitiesResult(requestId,
                        m_db ? m_db->queryEntities(sinceMs, nowUtcMs()) : QList<EntityState>{});
}

void DatabaseWorker::requestStats()
{
    if (!m_db)
        return;
    flush();
    emit stats(m_db->totalEvents(), m_db->eventsSince(nowUtcMs() - 60000));
}

void DatabaseWorker::shutdown()
{
    flush();
    if (m_flushTimer)
        m_flushTimer->stop();
    delete m_db;
    m_db = nullptr;
}

// ------------------------------------------------------------ DatabaseService

void registerMetaTypes()
{
    qRegisterMetaType<Event>();
    qRegisterMetaType<EntityState>();
    qRegisterMetaType<EventFilter>();
    qRegisterMetaType<QList<Event>>();
    qRegisterMetaType<QList<EntityState>>();
}

DatabaseService::DatabaseService(QObject* parent) : QObject(parent)
{
    registerMetaTypes();
    m_worker = new DatabaseWorker;
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &DatabaseWorker::opened, this, &DatabaseService::opened);
    connect(m_worker, &DatabaseWorker::eventsStored, this, &DatabaseService::eventsStored);
    connect(m_worker, &DatabaseWorker::eventsResult, this, &DatabaseService::eventsResult);
    connect(m_worker, &DatabaseWorker::entitiesResult, this, &DatabaseService::entitiesResult);
    connect(m_worker, &DatabaseWorker::stats, this, &DatabaseService::stats);
    connect(m_worker, &DatabaseWorker::error, this, &DatabaseService::error);
    m_thread.setObjectName(QStringLiteral("SDRInt database"));
    m_thread.start();
}

DatabaseService::~DatabaseService() { stop(); }

void DatabaseService::open(const QString& path)
{
    QMetaObject::invokeMethod(m_worker, "openDatabase", Qt::QueuedConnection, Q_ARG(QString, path));
}

void DatabaseService::submit(const Event& e)
{
    if (m_stopped)
        return;
    QMetaObject::invokeMethod(m_worker, "submit", Qt::QueuedConnection, Q_ARG(sdrint::Event, e));
}

void DatabaseService::flush()
{
    if (m_stopped)
        return;
    QMetaObject::invokeMethod(m_worker, "flush", Qt::QueuedConnection);
}

int DatabaseService::requestEvents(const EventFilter& f)
{
    const int id = m_nextRequest++;
    if (m_stopped)
        return id;   // no answer will come
    QMetaObject::invokeMethod(m_worker, "requestEvents", Qt::QueuedConnection, Q_ARG(int, id),
                              Q_ARG(sdrint::EventFilter, f));
    return id;
}

int DatabaseService::requestEntities(qint64 sinceMs)
{
    const int id = m_nextRequest++;
    if (m_stopped)
        return id;
    QMetaObject::invokeMethod(m_worker, "requestEntities", Qt::QueuedConnection, Q_ARG(int, id),
                              Q_ARG(qint64, sinceMs));
    return id;
}

void DatabaseService::requestStats()
{
    if (m_stopped)
        return;
    QMetaObject::invokeMethod(m_worker, "requestStats", Qt::QueuedConnection);
}

// After stop() the worker is gone (deleted when its thread ends): every
// later call is ignored instead of being sent to a deleted object.
void DatabaseService::stop()
{
    m_stopped = true;
    if (!m_thread.isRunning())
        return;
    QMetaObject::invokeMethod(m_worker, "shutdown", Qt::BlockingQueuedConnection);
    m_thread.quit();
    m_thread.wait();
}

} // namespace sdrint
