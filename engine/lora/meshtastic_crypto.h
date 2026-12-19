// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Meshtastic channel encryption: AES-CTR (AES-128 for 16-byte keys, AES-256
// for 32-byte keys) with the nonce packetId (8 bytes LE) | fromNode (4 bytes LE)
// | 32-bit block counter, as in the Meshtastic firmware (CryptoEngine).
//
// SDRInt decrypts only with keys it is given: the public default channel key
// and channel keys the user enters for their own channels. It never guesses
// keys and does not touch direct messages encrypted to other people (PKI).
// AES comes from OpenSSL (libcrypto).
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <optional>

namespace sdrint::lora {

// The published default channel key ("AQ==" in the Meshtastic apps).
const QByteArray& meshDefaultKey();

// Channel PSK as configured -> AES key: 1 byte = shorthand (0 = no
// encryption, 1 = default key, n = default key with the last byte + n-1);
// shorter keys are zero-padded to 16 or 32 bytes.
QByteArray meshExpandPsk(const QByteArray& psk);
// Key text as the apps show it: base64 ("AQ==", 24 or 44 characters) or hex.
std::optional<QByteArray> meshParsePskText(const QString& text);
QString meshPskToText(const QByteArray& psk);   // base64

struct MeshChannelKey {
    QString name;          // channel name as configured ("LongFast" for the default)
    QByteArray psk;        // as entered (before expansion)
    bool builtin = false;  // the public default channel
    QByteArray aesKey() const { return meshExpandPsk(psk); }
    uint8_t hash() const;  // header channel byte: xor(name) ^ xor(expanded key)
};

// The keys SDRInt decodes with: the public default key under every preset's
// channel name (when decodePublic), then the user's own channels given as
// "name|base64 key" (see AppSettings::meshChannels).
QList<MeshChannelKey> meshChannelList(bool decodePublic, const QStringList& userChannels);

// AES-ECB encryption of whole 16-byte blocks (test vectors, CTR keystream).
QByteArray aesEncryptBlocks(const QByteArray& key, const QByteArray& blocks);
// Meshtastic AES-CTR; encryption and decryption are the same operation.
// Returns an empty array when the key length is not 16 or 32.
QByteArray meshCrypt(const QByteArray& aesKey, quint32 fromNode, quint32 packetId, const QByteArray& data);

} // namespace sdrint::lora
