// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "codec/codecs.h"

#include "core/app_paths.h"
#include "scl/ambe2.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QSettings>

#ifndef SDRINT_CODEC_URL
#define SDRINT_CODEC_URL ""
#endif

namespace sdrint::codec {

bool usesAmbe2(const QString& p)
{
    return p == QLatin1String("DMR") || p.startsWith(QLatin1String("NXDN")) || p == QLatin1String("dPMR") || p == QLatin1String("P25 Phase 2")
           || p == QLatin1String("X2-TDMA") || p == QLatin1String("Yaesu System Fusion");
}

QString voiceCodec(const QString& p)
{
    if (usesAmbe2(p))
        return QStringLiteral("AMBE+2");
    if (p == QLatin1String("P25 Phase 1") || p == QLatin1String("ProVoice"))
        return QStringLiteral("IMBE");
    if (p == QLatin1String("D-STAR"))
        return QStringLiteral("AMBE");
    if (p == QLatin1String("M17"))
        return QStringLiteral("Codec 2");
    return {};
}

Codecs::Codecs(QObject* parent) : QObject(parent) {}

QString Codecs::sourcePath() { return QDir(AppPaths::dataDir()).filePath(QStringLiteral("codecs/ambe2.scl")); }

QUrl Codecs::defaultUrl() { return QUrl(QStringLiteral(SDRINT_CODEC_URL)); }

QUrl Codecs::url() const
{
    const QUrl u(AppPaths::settings()->value(QStringLiteral("codecs/ambe2Url")).toString());
    return u.isValid() && !u.isEmpty() ? u : defaultUrl();
}

void Codecs::setUrl(const QUrl& u)
{
    auto s = AppPaths::settings();
    if (u.isEmpty() || u == defaultUrl())
        s->remove(QStringLiteral("codecs/ambe2Url"));
    else
        s->setValue(QStringLiteral("codecs/ambe2Url"), u.toString());
}

bool Codecs::installed() const { return ambe2Ready(); }

QString Codecs::version() const { return QString::fromStdString(ambe2Version()); }

QString Codecs::problem() const
{
    const QString run = QString::fromStdString(ambe2RunError());
    return run.isEmpty() ? m_problem : tr("It failed while decoding: %1").arg(run);
}

void Codecs::loadInstalled()
{
    QFile f(sourcePath());
    if (!f.exists() || !f.open(QIODevice::ReadOnly))
        return;
    std::string error;
    if (!installAmbe2(f.read(kMaxBytes).toStdString(), &error, nullptr))
        m_problem = tr("The AMBE+2 source kept in %1 does not compile: %2").arg(QDir::toNativeSeparators(sourcePath()), QString::fromStdString(error));
    emit changed();
}

bool Codecs::installSource(const QByteArray& source, QString* error)
{
    std::string why;
    if (source.size() > kMaxBytes) {
        why = "the file is too large";
    } else if (installAmbe2(source.toStdString(), &why, nullptr)) {
        QDir().mkpath(QFileInfo(sourcePath()).absolutePath());
        QSaveFile out(sourcePath());
        if (out.open(QIODevice::WriteOnly) && out.write(source) == source.size() && out.commit()) {
            m_problem.clear();
            emit changed();
            return true;
        }
        why = tr("it compiled, but could not be saved in %1").arg(QDir::toNativeSeparators(sourcePath())).toStdString();
    }
    if (error)
        *error = QString::fromStdString(why);
    emit changed();
    return false;
}

bool Codecs::installFile(const QString& path, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return false;
    }
    return installSource(f.read(kMaxBytes + 1), error);
}

bool Codecs::downloading() const { return !m_reply.isNull(); }

void Codecs::download()
{
    if (m_reply)
        return;
    const QUrl u = url();
    if (!u.isValid() || u.isEmpty() || (u.scheme() != QLatin1String("https") && u.scheme() != QLatin1String("http"))) {
        emit finished(false, tr("No web address to download it from."));
        return;
    }
    if (!m_net)
        m_net = new QNetworkAccessManager(this);
    QNetworkRequest req(u);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("sdrint"));
    req.setTransferTimeout(30000);
    m_reply = m_net->get(req);
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64) {
        if (got > kMaxBytes && m_reply)
            m_reply->abort();
    });
    connect(m_reply, &QNetworkReply::finished, this, [this] {
        QNetworkReply* r = m_reply;
        m_reply = nullptr;
        r->deleteLater();
        if (r->error() != QNetworkReply::NoError) {
            emit finished(false, tr("The download failed: %1").arg(r->errorString()));
            emit changed();
            return;
        }
        QString error;
        if (installSource(r->readAll(), &error))
            emit finished(true, tr("AMBE+2 %1 was downloaded and compiled.").arg(version()));
        else
            emit finished(false, tr("It was downloaded, but does not compile: %1").arg(error));
    });
    emit changed();
}

void Codecs::remove()
{
    removeAmbe2();
    QFile::remove(sourcePath());
    m_problem.clear();
    emit changed();
}

} // namespace sdrint::codec
