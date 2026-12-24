// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The Contacts tab: each station / aircraft / node / sensor / radio / analog
// channel once (only those with something to them: a position, weather, a
// message, somebody talking, ...; see isContact()), with packet count and
// first / last seen, sortable, plus the offline aircraft lookup (FAA registry,
// worldwide database, learned aircraft). Double-click: all about it
// (ContactDialog); the packets themselves are on the Data tab. A second tab,
// Analog Voice: each time somebody talked on an analog channel listened to.
#pragma once

#include "core/event.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QTableView;
class QTimer;
class QVBoxLayout;

namespace sdrint::ui {

class AppContext;
class EntityFilterProxy;
class EntityTableModel;
class PacketList;
class SourceChips;

class StationsPage : public QWidget {
    Q_OBJECT
public:
    explicit StationsPage(AppContext* ctx, QWidget* parent = nullptr);

signals:
    void showOnMap(const QString& source, const QString& sourceId, double lat, double lon);
    void eventActivated(const sdrint::Event& e);
    void showDetails(const sdrint::EntityState& e);
    void showPackets(const QString& source, const QString& sourceId, const QString& name);   // on the Data tab

protected:
    void showEvent(QShowEvent* e) override;

private:
    void reload();
    void updateCount();
    void lookup();
    void updateDbInfo();
    void contextMenu(const QPoint& pos);
    void activateRow(int sourceRow);

    AppContext* m_ctx;
    EntityTableModel* m_model;
    EntityFilterProxy* m_proxy;
    QTableView* m_table;
    SourceChips* m_chips;
    QLineEdit* m_text;
    QCheckBox* m_position;
    PacketList* m_voice;
    QLabel* m_count;
    QTimer* m_refresh;
    QTimer* m_soon;
    int m_request = 0;

    QLineEdit* m_query;
    QLabel* m_dbInfo;
    QWidget* m_results;
    QVBoxLayout* m_resultsBox;
    QString m_lastQuery;
};

} // namespace sdrint::ui
