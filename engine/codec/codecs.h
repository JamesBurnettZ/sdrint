// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The voice codecs sdrint does not ship as machine code, AMBE+2 for now:
// their source is fetched (or picked from a file) at the user's request,
// compiled on this computer and kept in the data folder as source. sdrint
// compiles it again each time it starts.
#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

namespace sdrint::codec {

// The systems whose voice is AMBE+2.
bool usesAmbe2(const QString& protocol);
// The voice codec of a system, for people ("AMBE+2", "IMBE", ...); empty: not known or none.
QString voiceCodec(const QString& protocol);

class Codecs : public QObject {
    Q_OBJECT
public:
    explicit Codecs(QObject* parent = nullptr);

    static QString sourcePath();   // where the source is kept
    static QUrl defaultUrl();      // set when sdrint is built (SDRINT_CODEC_URL); may be empty
    QUrl url() const;              // where to download it from
    void setUrl(const QUrl& u);

    bool installed() const;
    QString version() const;
    QString problem() const;       // why the kept source could not be used, or why decoding failed

    void loadInstalled();          // at start
    bool installFile(const QString& path, QString* error);
    bool installSource(const QByteArray& source, QString* error);
    void download();
    bool downloading() const;
    void remove();

    static constexpr qint64 kMaxBytes = 4 * 1024 * 1024;

signals:
    void changed();
    void finished(bool ok, const QString& message);   // of a download

private:
    QNetworkAccessManager* m_net = nullptr;
    QPointer<QNetworkReply> m_reply;
    QString m_problem;
};

} // namespace sdrint::codec
