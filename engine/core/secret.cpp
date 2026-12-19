// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "core/secret.h"

#include <QByteArray>
#include <QDir>
#include <QStandardPaths>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QSaveFile>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

namespace sdrint {

namespace {

constexpr int kKeyLen = 32;   // AES-256
constexpr int kIvLen = 12;    // GCM nonce
constexpr int kTagLen = 16;

// Per-user random key, outside the (possibly portable) settings folder, so a
// copied settings file alone does not reveal the stored keys.
QString keyFilePath()
{
    // Linux ~/.config, Windows %LOCALAPPDATA%, macOS ~/Library/Preferences
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    return base + QStringLiteral("/sdrint/secret.key");
}

QByteArray userKey(bool create)
{
    const QString path = keyFilePath();
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        const QByteArray k = f.readAll();
        if (k.size() == kKeyLen)
            return k;
        if (!create)
            return {};
    }
    if (!create)
        return {};
    QByteArray k(kKeyLen, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(k.data()), kKeyLen) != 1)
        return {};
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return {};
    out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    out.write(k);
    if (!out.commit())
        return {};
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return k;
}

QByteArray gcm(bool encrypt, const QByteArray& key, const QByteArray& iv, const QByteArray& in, QByteArray& tag)
{
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return {};
    const auto* k = reinterpret_cast<const unsigned char*>(key.constData());
    const auto* v = reinterpret_cast<const unsigned char*>(iv.constData());
    QByteArray out(in.size(), '\0');
    int len = 0, fin = 0;
    bool ok = (encrypt ? EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr)
                       : EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr)) == 1;
    ok = ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, kIvLen, nullptr) == 1;
    ok = ok && (encrypt ? EVP_EncryptInit_ex(ctx, nullptr, nullptr, k, v)
                        : EVP_DecryptInit_ex(ctx, nullptr, nullptr, k, v)) == 1;
    auto* o = reinterpret_cast<unsigned char*>(out.data());
    const auto* i = reinterpret_cast<const unsigned char*>(in.constData());
    if (encrypt) {
        ok = ok && EVP_EncryptUpdate(ctx, o, &len, i, int(in.size())) == 1;
        ok = ok && EVP_EncryptFinal_ex(ctx, o + len, &fin) == 1;
        tag.resize(kTagLen);
        ok = ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, kTagLen, tag.data()) == 1;
    } else {
        ok = ok && EVP_DecryptUpdate(ctx, o, &len, i, int(in.size())) == 1;
        ok = ok && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, kTagLen, tag.data()) == 1;
        ok = ok && EVP_DecryptFinal_ex(ctx, o + len, &fin) == 1;   // fails on a wrong key / tampering
    }
    EVP_CIPHER_CTX_free(ctx);
    if (!ok)
        return {};
    out.resize(len + fin);
    return out;
}

} // namespace

QString protectSecret(const QString& plain)
{
    if (plain.isEmpty())
        return {};
    const QByteArray key = userKey(true);
    if (!key.isEmpty()) {
        QByteArray iv(kIvLen, '\0');
        if (RAND_bytes(reinterpret_cast<unsigned char*>(iv.data()), kIvLen) == 1) {
            QByteArray tag;
            const QByteArray ct = gcm(true, key, iv, plain.toUtf8(), tag);
            if (!ct.isEmpty())
                return QStringLiteral("aesgcm:") + QString::fromLatin1((iv + tag + ct).toBase64());
        }
    }
    return QStringLiteral("plain:") + plain;
}

QString unprotectSecret(const QString& stored)
{
    if (stored.startsWith(QLatin1String("plain:")))
        return stored.mid(6);
    if (stored.startsWith(QLatin1String("aesgcm:"))) {
        const QByteArray in = QByteArray::fromBase64(stored.mid(7).toLatin1());
        if (in.size() <= kIvLen + kTagLen)
            return {};
        const QByteArray key = userKey(false);
        if (key.isEmpty())
            return {};   // another user / another computer
        QByteArray tag = in.mid(kIvLen, kTagLen);
        QByteArray pt = gcm(false, key, in.left(kIvLen), in.mid(kIvLen + kTagLen), tag);
        const QString out = QString::fromUtf8(pt);
        OPENSSL_cleanse(pt.data(), size_t(pt.size()));
        return out;
    }
    return {};
}

} // namespace sdrint
