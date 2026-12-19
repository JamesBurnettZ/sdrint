// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Downloads the worldwide aircraft database (see adsb/world_db.h) when the
// user asks for it in Settings, converts it on a worker thread and keeps it
// in <data dir>/world_aircraft.bin. From then on it is used offline. The
// saved copy is replaced only when the download, the conversion and the
// sanity checks all succeed.
#pragma once

#include <functional>

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;

namespace sdrint::services {

class AircraftDbStore : public QObject {
    Q_OBJECT
public:
    explicit AircraftDbStore(const QString& dataDir, QObject* parent = nullptr);
    ~AircraftDbStore() override;

    // {"faa": {count, date}, "world": {installed, count, military, source, date, bytes},
    //  "learned": n, "updating", "progress", "last": {ok, message, time}}
    QJsonObject info() const;
    bool startUpdate();   // false if one is already running
    // Installs a database file downloaded elsewhere (ADS-B Exchange
    // basic-ac-db.json.gz or tar1090-db aircraft.csv.gz). Works offline;
    // asynchronous, the result comes with updateFinished().
    bool startImport(const QString& filePath, QString* error = nullptr);
    bool remove(QString* error);

    static constexpr qint64 kMaxDownloadBytes = 96LL * 1024 * 1024;

signals:
    void updateFinished(bool ok, const QString& message);

private:
    void download(int sourceIndex, const QString& earlierProblem);
    void downloaded(int sourceIndex, QNetworkReply* reply, const QString& earlierProblem);
    void finish(bool ok, const QString& message);
    void convert(const QByteArray& body, const QString& name, const QString& date, bool requireFull,
                 std::function<void(const QString&)> onFail);

    QString m_dataDir;
    QNetworkAccessManager* m_nam = nullptr;
    QNetworkReply* m_reply = nullptr;
    bool m_updating = false;
    QString m_progress;
    bool m_lastOk = false;
    QString m_lastMessage;
    QDateTime m_lastTime;
};

} // namespace sdrint::services
