// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "lora/meshtastic_crypto.h"

#include <QRegularExpression>

#include <openssl/evp.h>

namespace sdrint::lora {

const QByteArray& meshDefaultKey()
{
    static const QByteArray k = QByteArray::fromHex("d4f1bb3a20290759f0bcffabcf4e6901");
    return k;
}

QByteArray meshExpandPsk(const QByteArray& psk)
{
    if (psk.isEmpty())
        return {};
    if (psk.size() == 1) {
        const int index = uint8_t(psk[0]);
        if (index == 0)
            return {};   // channel without encryption
        QByteArray k = meshDefaultKey();
        k[15] = char(uint8_t(k[15]) + index - 1);
        return k;
    }
    QByteArray k = psk;
    if (k.size() < 16)
        k.append(QByteArray(16 - k.size(), '\0'));
    else if (k.size() > 16 && k.size() < 32)
        k.append(QByteArray(32 - k.size(), '\0'));
    else if (k.size() > 32)
        k.truncate(32);
    return k;
}

std::optional<QByteArray> meshParsePskText(const QString& text)
{
    QString t = text.trimmed();
    if (t.startsWith(QLatin1String("base64:")))
        t = t.mid(7);
    if (t.isEmpty())
        return std::nullopt;
    static const QRegularExpression hex(QStringLiteral("^(0x)?([0-9a-fA-F]{2})+$"));
    if (hex.match(t).hasMatch() && (t.size() == 32 || t.size() == 64 || t.size() == 34 || t.size() == 66)) {
        if (t.startsWith(QLatin1String("0x")))
            t = t.mid(2);
        return QByteArray::fromHex(t.toLatin1());
    }
    const auto r = QByteArray::fromBase64Encoding(t.toLatin1(), QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
    if (r) {
        const QByteArray k = *r;
        if (k.size() == 1 || k.size() == 16 || k.size() == 32)
            return k;
        return std::nullopt;
    }
    const auto u = QByteArray::fromBase64Encoding(t.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (u && (u.decoded.size() == 1 || u.decoded.size() == 16 || u.decoded.size() == 32))
        return u.decoded;
    return std::nullopt;
}

QString meshPskToText(const QByteArray& psk) { return QString::fromLatin1(psk.toBase64()); }

uint8_t MeshChannelKey::hash() const
{
    uint8_t h = 0;
    for (char c : name.toUtf8())
        h ^= uint8_t(c);
    for (char c : aesKey())
        h ^= uint8_t(c);
    return h;
}

QByteArray aesEncryptBlocks(const QByteArray& key, const QByteArray& blocks)
{
    if ((key.size() != 16 && key.size() != 32) || blocks.size() % 16 != 0)
        return {};
    // OpenSSL libcrypto
    const EVP_CIPHER* cipher = key.size() == 16 ? EVP_aes_128_ecb() : EVP_aes_256_ecb();
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return {};
    QByteArray out(blocks.size(), '\0');
    int written = 0;
    bool ok = EVP_EncryptInit_ex(ctx, cipher, nullptr, reinterpret_cast<const unsigned char*>(key.constData()),
                                 nullptr) == 1;
    ok = ok && EVP_CIPHER_CTX_set_padding(ctx, 0) == 1;
    ok = ok && EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char*>(out.data()), &written,
                                 reinterpret_cast<const unsigned char*>(blocks.constData()), int(blocks.size())) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok || written != int(blocks.size()))
        return {};
    return out;
}

QByteArray meshCrypt(const QByteArray& aesKey, quint32 fromNode, quint32 packetId, const QByteArray& data)
{
    if (aesKey.size() != 16 && aesKey.size() != 32)
        return {};
    if (data.isEmpty())
        return data;
    // counter blocks: packetId (u64 LE) | fromNode (u32 LE) | counter (u32, big-endian)
    const int nBlocks = int((data.size() + 15) / 16);
    QByteArray ctr(nBlocks * 16, '\0');
    for (int b = 0; b < nBlocks; ++b) {
        char* blk = ctr.data() + b * 16;
        for (int i = 0; i < 4; ++i) {
            blk[i] = char((packetId >> (8 * i)) & 0xFF);   // bytes 4..7 stay 0 (32-bit packet id)
            blk[8 + i] = char((fromNode >> (8 * i)) & 0xFF);
        }
        blk[12] = char((quint32(b) >> 24) & 0xFF);
        blk[13] = char((quint32(b) >> 16) & 0xFF);
        blk[14] = char((quint32(b) >> 8) & 0xFF);
        blk[15] = char(quint32(b) & 0xFF);
    }
    const QByteArray stream = aesEncryptBlocks(aesKey, ctr);
    if (stream.size() != ctr.size())
        return {};
    QByteArray out = data;
    for (qsizetype i = 0; i < out.size(); ++i)
        out[i] = char(out[i] ^ stream[i]);
    return out;
}

QList<MeshChannelKey> meshChannelList(bool decodePublic, const QStringList& userChannels)
{
    QList<MeshChannelKey> out;
    // the user's own channels first: their names take precedence in the table
    for (const QString& c : userChannels) {
        const int bar = int(c.lastIndexOf(QLatin1Char('|')));
        if (bar < 0)
            continue;
        const auto psk = meshParsePskText(c.mid(bar + 1));
        if (!psk)
            continue;
        MeshChannelKey k;
        k.name = c.left(bar);
        k.psk = *psk;
        out << k;
    }
    if (decodePublic) {
        // an unnamed primary channel is hashed with its preset's name
        for (const char* preset : {"LongFast", "LongModerate", "LongSlow", "LongTurbo", "MediumFast", "MediumSlow",
                                   "ShortFast", "ShortSlow", "ShortTurbo"}) {
            MeshChannelKey k;
            k.name = QString::fromLatin1(preset);
            k.psk = QByteArray(1, '\x01');
            k.builtin = true;
            out << k;
        }
    }
    return out;
}

} // namespace sdrint::lora
