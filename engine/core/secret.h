// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Secrets in the settings file are encrypted with AES-256-GCM under a random
// per-user key in <OS config folder>/sdrint/secret.key (owner-only), so a copied
// settings file does not reveal them.
#pragma once

#include <QString>

namespace sdrint {

QString protectSecret(const QString& plain);      // "dpapi:" / "aesgcm:" + base64 (or "plain:<text>")
QString unprotectSecret(const QString& stored);   // empty if it cannot be decrypted

} // namespace sdrint
