// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#pragma once

#include "core/event.h"

#include <QObject>
#include <QSqlDatabase>
#include <QString>
#include <QThread>
#include <QTimer>

namespace sdrint {

// Synchronous SQLite storage. Every instance must be used from one thread only
// (the database worker thread in the app, the test thread in tests).
class Database {
public:
    explicit Database(const QString& connectionName = QStringLiteral("sdrint"));
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool open(const QString& path, QString* error = nullptr);
    void close();
    bool isOpen() const;
    QString journalMode() const;

    // Stores the events in one transaction, assigns their ids and updates the
    // per-entity latest state. Returns false on error.
    bool insertEvents(QList<Event>& events, QString* error = nullptr);

    QList<Event> queryEvents(const EventFilter& filter, qint64 nowMs) const;
    // Entities seen within the last sinceMs milliseconds (0 = all).
    QList<EntityState> queryEntities(qint64 sinceMs, qint64 nowMs) const;
    std::optional<EntityState> entity(const QString& source, const QString& sourceId) const;

    qint64 totalEvents() const;
    qint64 eventsSince(qint64 sinceTsMs) const;

private:
    bool createSchema(QString* error);
    QSqlDatabase db() const;

    QString m_conn;
    bool m_open = false;
};

// Owns a Database on its own thread. All calls are queued; results come back
// through signals. Incoming events are batched and written every 200 ms.
class DatabaseWorker : public QObject {
    Q_OBJECT
public:
    explicit DatabaseWorker(QObject* parent = nullptr);
    ~DatabaseWorker() override;

public slots:
    void openDatabase(const QString& path);
    void submit(const sdrint::Event& event);
    void flush();
    void requestEvents(int requestId, const sdrint::EventFilter& filter);
    void requestEntities(int requestId, qint64 sinceMs);
    void requestStats();
    void shutdown();

signals:
    void opened(bool ok, const QString& error);
    void eventsStored(const QList<sdrint::Event>& events);
    void eventsResult(int requestId, const QList<sdrint::Event>& events);
    void entitiesResult(int requestId, const QList<sdrint::EntityState>& entities);
    void stats(qint64 totalEvents, qint64 eventsLastMinute);
    void error(const QString& message);

private:
    Database* m_db = nullptr;
    QList<Event> m_pending;
    QTimer* m_flushTimer = nullptr;
};

// UI-thread facade: starts the worker thread and exposes queued calls.
class DatabaseService : public QObject {
    Q_OBJECT
public:
    explicit DatabaseService(QObject* parent = nullptr);
    ~DatabaseService() override;

    void open(const QString& path);
    void submit(const Event& e);
    void flush();
    int requestEvents(const EventFilter& f);
    int requestEntities(qint64 sinceMs);
    void requestStats();
    void stop();

    DatabaseWorker* worker() const { return m_worker; }

signals:
    void opened(bool ok, const QString& error);
    void eventsStored(const QList<sdrint::Event>& events);
    void eventsResult(int requestId, const QList<sdrint::Event>& events);
    void entitiesResult(int requestId, const QList<sdrint::EntityState>& entities);
    void stats(qint64 totalEvents, qint64 eventsLastMinute);
    void error(const QString& message);

private:
    QThread m_thread;
    DatabaseWorker* m_worker = nullptr;
    int m_nextRequest = 1;
    bool m_stopped = false;
};

void registerMetaTypes();

} // namespace sdrint
