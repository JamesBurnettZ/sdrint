// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Settings > Voice codecs: getting the AMBE+2 source and compiling it here.
#pragma once

#include <QFrame>

class QLabel;
class QLineEdit;
class QPushButton;

namespace sdrint::ui {

class AppContext;

class CodecCard : public QFrame {
    Q_OBJECT
public:
    explicit CodecCard(AppContext* ctx, QWidget* parent = nullptr);

private:
    void refresh();
    AppContext* m_ctx;
    QLabel *m_state, *m_result;
    QLineEdit* m_url;
    QPushButton *m_download, *m_file, *m_remove;
};

} // namespace sdrint::ui
