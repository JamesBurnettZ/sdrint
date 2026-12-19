// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Map page: the full offline map with its tool bar (layers, receivers,
// time window, airports, pins, fit, full screen) and a coordinate readout.
#pragma once

#include <QWidget>

class QCheckBox;
class QLabel;
class QToolButton;
class QVBoxLayout;

namespace sdrint::ui {

class AppContext;
class MapView;

class MapPage : public QWidget {
    Q_OBJECT
public:
    explicit MapPage(AppContext* ctx, QWidget* parent = nullptr);
    MapView* view() const { return m_view; }
    void focusOn(const QString& source, const QString& sourceId, double lat, double lon);

    void toggleFullScreen();

protected:
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    void styleButtons();
    void syncButtons();

    AppContext* m_ctx;
    MapView* m_view = nullptr;
    QWidget* m_bar = nullptr;
    QWidget* m_mapBox = nullptr;     // the map and its status line (goes full screen)
    QVBoxLayout* m_layout = nullptr;
    QLabel* m_coords = nullptr;
    QLabel* m_message = nullptr;
    QToolButton *m_offline = nullptr, *m_online = nullptr;
    QToolButton* m_pinBtn = nullptr;
    QList<QCheckBox*> m_layerBtns;
    QList<QCheckBox*> m_sourceBtns;
};

} // namespace sdrint::ui
