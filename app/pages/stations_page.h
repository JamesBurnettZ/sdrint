// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// The Contacts tab. Above: each station / aircraft / node once, with packet
// count and first / last seen, sortable, plus the offline aircraft lookup (FAA
// registry, worldwide database, learned aircraft). Below: the packets of all of
// them, or of the one that was clicked. One filter for both.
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

protected:
    void showEvent(QShowEvent* e) override;

private:
    void showPackets(const QString& source, const QString& sourceId);
    void applyFilter();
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
    QComboBox* m_window;
    QCheckBox* m_position;
    PacketList* m_packets;
    QTimer* m_textDelay;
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
