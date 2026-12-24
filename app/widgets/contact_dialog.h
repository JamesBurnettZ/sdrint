// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Everything about one contact (station, aircraft, node, sensor or radio) as
// plain text that can be selected and copied: what it is, where and when it
// was heard, and its latest packets in full. One window for every protocol:
// double-clicking another contact shows that one in it.
#pragma once

#include "core/event.h"

#include <QDialog>

class QPlainTextEdit;
class QPushButton;

namespace sdrint::ui {

class AppContext;

class ContactDialog : public QDialog {
    Q_OBJECT
public:
    explicit ContactDialog(AppContext* ctx, QWidget* parent = nullptr);
    void showContact(const EntityState& e);

signals:
    void showOnMap(const QString& source, const QString& sourceId, double lat, double lon);

private:
    void render();

    AppContext* m_ctx;
    EntityState m_entity;
    QList<Event> m_events;
    int m_request = 0;
    QPlainTextEdit* m_text;
    QPushButton* m_map;
};

} // namespace sdrint::ui
