// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
//
// Settings: appearance (theme, spectrum, map icons), the receivers
// (frequencies, gain, ppm, dongle), Meshtastic and MeshCore presets and
// channels, home location and general behaviour, and the optional online
// services (ntfy alerts, worldwide aircraft database, airports update),
// which are all off by default. Changes are checked with the same rules as
// before and applied with "Apply"; the theme applies at once.
#pragma once

#include <QWidget>
#include <memory>

class QScrollArea;

namespace sdrint::ui {

class AppContext;

class SettingsPage : public QWidget {
    Q_OBJECT
public:
    explicit SettingsPage(AppContext* ctx, QWidget* parent = nullptr);
    ~SettingsPage() override;
    void showCodecs();   // scrolls to Voice codecs

private:
    struct Ui;

    void load();            // settings -> form
    bool apply();           // form -> settings (validated); false with an inline error
    void markDirty();
    void setDirty(bool dirty);
    void refreshDongles();
    void refreshAircraftInfo();
    void refreshAirportsInfo();
    void refreshNtfyStatus();
    void refreshLocationLabel();
    void syncMeshcorePreset();
    void watchEdits(QWidget* root);

    AppContext* m_ctx;
    std::unique_ptr<Ui> m_ui;
    QWidget* m_codecs = nullptr;
    QScrollArea* m_scroll = nullptr;
    bool m_loading = false;
    bool m_dirty = false;
};

} // namespace sdrint::ui
