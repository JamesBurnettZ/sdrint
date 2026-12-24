// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/settings_page.h"

#include "app_context.h"
#include "device/dongle_label.h"
#include "core/app_paths.h"
#include "helpers.h"
#include "lora/meshtastic.h"
#include "lora/meshtastic_crypto.h"
#include "map/coords.h"
#include "services/aircraft_update.h"
#include "services/airports.h"
#include "services/notifier.h"
#include "theme.h"
#include "widgets/codec_card.h"

#include <QAbstractButton>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>
#include <functional>

namespace sdrint::ui {

namespace {

constexpr double kMinFreqMHz = 24;
constexpr double kMaxFreqMHz = 1766;

QString num(qint64 n)
{
    return QLocale().toString(n);
}

// "Auto" check box + gain in dB. tenths() == -1 means automatic.
class GainEdit : public QWidget {
public:
    explicit GainEdit(QWidget* parent = nullptr) : QWidget(parent)
    {
        auto* h = new QHBoxLayout(this);
        h->setContentsMargins(0, 0, 0, 0);
        m_auto = new QCheckBox(QObject::tr("Automatic"), this);
        m_db = new QDoubleSpinBox(this);
        m_db->setRange(0, 49.6);
        m_db->setDecimals(1);
        m_db->setSingleStep(0.1);
        m_db->setSuffix(QStringLiteral(" dB"));
        m_db->setValue(30);
        h->addWidget(m_auto);
        h->addWidget(m_db);
        h->addStretch();
        QObject::connect(m_auto, &QCheckBox::toggled, m_db, [this](bool on) { m_db->setEnabled(!on); });
    }
    int tenths() const { return m_auto->isChecked() ? -1 : int(std::lround(m_db->value() * 10)); }
    void setTenths(int t)
    {
        m_auto->setChecked(t < 0);
        m_db->setEnabled(t >= 0);
        if (t >= 0)
            m_db->setValue(t / 10.0);
    }

private:
    QCheckBox* m_auto;
    QDoubleSpinBox* m_db;
};

// A dongle: "Automatic", each connected dongle, and a saved one that is not connected.
class DongleCombo : public QComboBox {
public:
    explicit DongleCombo(QWidget* parent = nullptr) : QComboBox(parent)
    {
        setSizeAdjustPolicy(QComboBox::AdjustToContents);
        addItem(QObject::tr("Automatic"), QString());
    }
    QString id() const { return currentData().toString(); }
    void setId(const QString& id)
    {
        m_wanted = id;
        fill(m_devices);
    }
    void fill(const QList<device::DongleInfo>& devices)
    {
        m_devices = devices;
        const QString keep = m_wanted;
        const QSignalBlocker block(this);
        clear();
        addItem(QObject::tr("Automatic"), QString());
        bool found = keep.isEmpty();
        const QHash<QString, QString> labels = device::dongleLabels(devices);
        for (const auto& d : devices) {
            addItem(labels.value(d.id), d.id);
            setItemData(count() - 1, d.displayName(), Qt::ToolTipRole);
            if (d.id == keep)
                found = true;
        }
        if (!found)
            addItem(QObject::tr("%1 (not connected)").arg(keep), keep);
        setCurrentIndex(std::max(0, findData(keep)));
    }
    // the user's choice is kept across refills
    void remember() { m_wanted = id(); }

private:
    QString m_wanted;
    QList<device::DongleInfo> m_devices;
};

// Map icon preview: the marker shape of a source in its colour and size.
class IconPreview : public QWidget {
public:
    IconPreview(const QString& kind, QWidget* parent = nullptr) : QWidget(parent), m_kind(kind) { setFixedSize(56, 56); }
    void set(const QColor& c, double size)
    {
        m_color = c;
        m_size = size;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const ThemeColors& t = theme();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(t.border, 1));
        p.setBrush(t.mapLand);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);
        p.translate(width() / 2.0, height() / 2.0);
        const double k = m_size * 8.5;   // ~ map pixels
        QColor outline = t.dark ? QColor(0, 0, 0, 200) : QColor(0, 0, 0, 150);
        p.setPen(QPen(outline, 1.2));
        p.setBrush(m_color);
        if (m_kind.startsWith(QLatin1String("adsb"))) {
            p.rotate(45);
            QPainterPath plane;
            if (m_kind.endsWith(QLatin1String("heli"))) {
                p.drawEllipse(QPointF(0, 0), k * 0.45, k * 0.7);
                p.drawRect(QRectF(-k * 0.08, k * 0.5, k * 0.16, k * 0.9));
                p.setPen(QPen(m_color, 1.6));
                p.drawLine(QPointF(-k, -k * 0.2), QPointF(k, -k * 0.2));
                p.drawLine(QPointF(0, -k * 1.1), QPointF(0, k * 0.7));
                return;
            }
            plane.moveTo(0, -k * 1.2);
            plane.lineTo(k * 0.18, -k * 0.4);
            plane.lineTo(k * 1.1, k * 0.15);
            plane.lineTo(k * 1.1, k * 0.35);
            plane.lineTo(k * 0.18, k * 0.1);
            plane.lineTo(k * 0.15, k * 0.75);
            plane.lineTo(k * 0.45, k * 1.0);
            plane.lineTo(k * 0.45, k * 1.15);
            plane.lineTo(0, k * 1.0);
            plane.lineTo(-k * 0.45, k * 1.15);
            plane.lineTo(-k * 0.45, k * 1.0);
            plane.lineTo(-k * 0.15, k * 0.75);
            plane.lineTo(-k * 0.18, k * 0.1);
            plane.lineTo(-k * 1.1, k * 0.35);
            plane.lineTo(-k * 1.1, k * 0.15);
            plane.lineTo(-k * 0.18, -k * 0.4);
            plane.closeSubpath();
            p.drawPath(plane);
        } else if (m_kind == QLatin1String("aprs")) {
            p.drawRoundedRect(QRectF(-k * 0.45, -k * 0.6, k * 0.9, k * 1.4), k * 0.2, k * 0.2);
            p.drawLine(QPointF(k * 0.25, -k * 0.6), QPointF(k * 0.25, -k * 1.3));
        } else {
            // mesh nodes: a diamond
            QPolygonF d{{0, -k}, {k, 0}, {0, k}, {-k, 0}};
            p.drawPolygon(d);
        }
    }

private:
    QString m_kind;
    QColor m_color = Qt::white;
    double m_size = 1.3;
};

// Colour swatch button + size + preview(s).
class IconEdit : public QWidget {
public:
    IconEdit(const QStringList& previewKinds, std::function<void()> changed, QWidget* parent = nullptr)
        : QWidget(parent), m_changed(std::move(changed))
    {
        auto* h = new QHBoxLayout(this);
        h->setContentsMargins(0, 0, 0, 0);
        m_button = new QPushButton(this);
        m_button->setToolTip(QObject::tr("Icon colour"));
        m_button->setFixedWidth(110);
        m_size = new QDoubleSpinBox(this);
        m_size->setRange(AppSettings::kMinIconSize, AppSettings::kMaxIconSize);
        m_size->setSingleStep(0.1);
        m_size->setDecimals(1);
        m_size->setSuffix(QStringLiteral("×"));
        m_size->setToolTip(QObject::tr("Icon size"));
        h->addWidget(m_button);
        h->addWidget(m_size);
        for (const QString& k : previewKinds) {
            auto* pv = new IconPreview(k, this);
            m_previews << pv;
            h->addWidget(pv);
        }
        h->addStretch();
        QObject::connect(m_button, &QPushButton::clicked, this, [this] {
            const QColor c = QColorDialog::getColor(m_color, this, QObject::tr("Icon colour"));
            if (c.isValid() && c != m_color) {
                setColor(c);
                if (m_changed)
                    m_changed();
            }
        });
        QObject::connect(m_size, &QDoubleSpinBox::valueChanged, this, [this] { sync(); });
    }
    void set(const AppSettings::MapIcon& icon)
    {
        m_size->setValue(icon.size);
        setColor(QColor(icon.color));
    }
    AppSettings::MapIcon get() const
    {
        return {m_color.name().toLower(), std::round(m_size->value() * 10) / 10};
    }
    void sync()
    {
        const QColor fg = m_color.lightness() > 140 ? QColor(Qt::black) : QColor(Qt::white);
        m_button->setText(m_color.name());
        m_button->setStyleSheet(QStringLiteral("QPushButton { background: %1; color: %2; border: 1px solid %3; "
                                               "border-radius: 5px; padding: 4px 8px; font-family: monospace; }")
                                    .arg(m_color.name(), fg.name(), theme().border.name()));
        for (IconPreview* p : m_previews)
            p->set(m_color, m_size->value());
    }

private:
    void setColor(const QColor& c)
    {
        m_color = c;
        sync();
    }
    std::function<void()> m_changed;
    QPushButton* m_button;
    QDoubleSpinBox* m_size;
    QList<IconPreview*> m_previews;
    QColor m_color = Qt::white;
};

QDoubleSpinBox* freqBox(QWidget* parent)
{
    auto* b = new QDoubleSpinBox(parent);
    b->setRange(kMinFreqMHz, kMaxFreqMHz);
    b->setDecimals(4);
    b->setSingleStep(0.001);
    b->setSuffix(QStringLiteral(" MHz"));
    b->setMinimumWidth(150);
    return b;
}

QSpinBox* ppmBox(QWidget* parent)
{
    auto* b = new QSpinBox(parent);
    b->setRange(-200, 200);
    b->setSuffix(QStringLiteral(" ppm"));
    return b;
}

QSpinBox* secondsBox(int lo, int hi, QWidget* parent)
{
    auto* b = new QSpinBox(parent);
    b->setRange(lo, hi);
    b->setSuffix(QStringLiteral(" s"));
    return b;
}

QLabel* note(const QString& text)
{
    auto* l = mutedLabel(text);
    l->setWordWrap(true);
    l->setTextFormat(Qt::RichText);
    l->setOpenExternalLinks(true);
    l->setMinimumWidth(480);
    return l;
}

struct MeshcorePreset {
    const char* label;
    double mhz;
    int sf;
    double bwKHz;
};
const MeshcorePreset kMeshcorePresets[] = {
    {"USA / Canada (910.525 MHz, SF7, 62.5 kHz)", 910.525, 7, 62.5},
    {"Europe / UK legacy (869.525 MHz, SF11, 250 kHz)", 869.525, 11, 250},
    {"Australia (916.575 MHz, SF7, 62.5 kHz)", 916.575, 7, 62.5},
    {"New Zealand (917.375 MHz, SF7, 62.5 kHz)", 917.375, 7, 62.5},
};

} // namespace

struct SettingsPage::Ui {
    // appearance
    QComboBox* theme;
    QComboBox* fftSize;
    QSpinBox* rowsPerSecond;
    QCheckBox* waterfall;
    QCheckBox* autoScale;
    QDoubleSpinBox* minDb;
    QDoubleSpinBox* maxDb;
    IconEdit *aprsIcon, *adsbIcon, *adsbMilIcon, *meshIcon, *meshcoreIcon;
    // APRS
    QDoubleSpinBox* aprsFreq;
    QDoubleSpinBox* aprsOffset;
    GainEdit* aprsGain;
    QSpinBox* aprsPpm;
    DongleCombo* aprsDongle;
    // ADS-B
    GainEdit* adsbGain;
    QSpinBox* adsbPpm;
    DongleCombo* adsbDongle;
    // Meshtastic
    QComboBox* meshPreset;
    QDoubleSpinBox* meshFreq;
    GainEdit* meshGain;
    QSpinBox* meshPpm;
    DongleCombo* meshDongle;
    QCheckBox* meshPublic;
    QTableWidget* meshChannels;
    // MeshCore
    QComboBox* mcPreset;
    QDoubleSpinBox* mcFreq;
    QComboBox* mcSf;
    QComboBox* mcBw;
    GainEdit* mcGain;
    QSpinBox* mcPpm;
    DongleCombo* mcDongle;
    // location & general
    QLineEdit* home;
    QLabel* homeInfo;
    std::optional<double> homeLat, homeLon;
    bool homeError = false;
    QSpinBox* alternateSec;
    QCheckBox* resumeLast;
    QCheckBox* staleEnabled;
    QSpinBox *aprsStale, *adsbStale, *meshStale;
    // online
    QCheckBox* ntfyEnabled;
    QLineEdit* ntfyServer;
    QLineEdit* ntfyTopic;
    QLineEdit* ntfyToken;
    QPushButton* ntfyClearToken;
    bool ntfyTokenCleared = false;
    QCheckBox* ntfyMilAircraft;
    QCheckBox* ntfyMilHeli;
    QSpinBox* ntfyMinCount;
    QPushButton* ntfyTest;
    QLabel* ntfyStatus;
    QLabel* acdbInfo;
    QLabel* acdbStatus;
    QPushButton* acdbUpdate;
    QPushButton* acdbImport;
    QPushButton* acdbRemove;
    QTimer* acdbPoll;
    QLabel* airportsInfo;
    QLabel* airportsStatus;
    QPushButton* airportsUpdate;
    // save bar
    QLabel* message;
    QPushButton* revert;
    QPushButton* applyButton;
    QList<QWidget*> cards;
};

SettingsPage::SettingsPage(AppContext* ctx, QWidget* parent) : QWidget(parent), m_ctx(ctx), m_ui(std::make_unique<Ui>())
{
    Ui& u = *m_ui;
    auto changed = [this] { markDirty(); };

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto* scroll = new QScrollArea(this);
    m_scroll = scroll;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll, 1);
    auto* body = new QWidget;
    scroll->setWidget(body);
    auto* centerRow = new QHBoxLayout(body);
    centerRow->setContentsMargins(16, 16, 16, 16);
    auto* column = new QWidget(body);
    column->setMaximumWidth(920);
    centerRow->addStretch(1);
    centerRow->addWidget(column, 100);
    centerRow->addStretch(1);
    auto* v = new QVBoxLayout(column);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(12);

    auto makeCard = [&](const QString& title, const QString& subtitle) {
        auto* f = new QFrame(column);
        f->setProperty("card", true);
        auto* cv = new QVBoxLayout(f);
        cv->setContentsMargins(16, 12, 16, 14);
        auto* hh = new QHBoxLayout;
        hh->addWidget(heading(title, f));
        if (!subtitle.isEmpty())
            hh->addWidget(mutedLabel(subtitle, f));
        hh->addStretch();
        cv->addLayout(hh);
        auto* form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->setHorizontalSpacing(14);
        form->setVerticalSpacing(8);
        cv->addLayout(form);
        v->addWidget(f);
        u.cards << f;
        return std::pair<QFrame*, QFormLayout*>{f, form};
    };
    auto section = [&](const QString& text) {
        auto* l = mutedLabel(text.toUpper());
        QFont f = l->font();
        f.setPointSizeF(f.pointSizeF() * 0.85);
        f.setBold(true);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
        l->setFont(f);
        l->setContentsMargins(4, 10, 0, 0);
        v->addWidget(l);
    };

    // ------------------------------------------------------------ appearance
    section(tr("Appearance"));
    {
        auto [card, form] = makeCard(tr("Theme"), QString());
        u.theme = new QComboBox(card);
        u.theme->addItem(tr("System (follow the operating system)"), themeModeName(ThemeMode::System));
        u.theme->addItem(tr("Dark"), themeModeName(ThemeMode::Dark));
        u.theme->addItem(tr("Black"), themeModeName(ThemeMode::Black));
        u.theme->addItem(tr("Light"), themeModeName(ThemeMode::Light));
        form->addRow(tr("Theme"), u.theme);
        // the theme applies at once, without Apply
        connect(u.theme, &QComboBox::activated, this, [this] {
            const QString t = m_ui->theme->currentData().toString();
            if (t == m_ctx->settings().theme)
                return;
            const bool wasDirty = m_dirty;
            // Only the theme changes in the stored settings: other edits on
            // this page stay pending until Apply.
            m_ctx->settings().theme = t;
            m_ctx->settingsChanged();
            setDirty(wasDirty);
        });
    }
    {
        auto [card, form] = makeCard(tr("Spectrum"), QString());
        u.fftSize = new QComboBox(card);
        for (int n : {256, 512, 1024, 2048, 4096, 8192})
            u.fftSize->addItem(QString::number(n), n);
        form->addRow(tr("Resolution (FFT size)"), u.fftSize);
        u.rowsPerSecond = new QSpinBox(card);
        u.rowsPerSecond->setRange(1, 50);
        u.rowsPerSecond->setSuffix(tr(" rows/s"));
        form->addRow(tr("Update rate"), u.rowsPerSecond);
        u.waterfall = new QCheckBox(tr("Show a waterfall under the spectrum"), card);
        form->addRow(QString(), u.waterfall);
        u.autoScale = new QCheckBox(tr("Automatic level range"), card);
        form->addRow(QString(), u.autoScale);
        auto* range = new QWidget(card);
        auto* rh = new QHBoxLayout(range);
        rh->setContentsMargins(0, 0, 0, 0);
        u.minDb = new QDoubleSpinBox(range);
        u.maxDb = new QDoubleSpinBox(range);
        for (QDoubleSpinBox* b : {u.minDb, u.maxDb}) {
            b->setRange(-160, 20);
            b->setDecimals(0);
            b->setSuffix(QStringLiteral(" dB"));
        }
        rh->addWidget(u.minDb);
        rh->addWidget(new QLabel(QStringLiteral("…"), range));
        rh->addWidget(u.maxDb);
        rh->addStretch();
        form->addRow(tr("Fixed range"), range);
        connect(u.autoScale, &QCheckBox::toggled, range, [range](bool on) { range->setEnabled(!on); });
    }
    {
        auto [card, form] = makeCard(tr("Map icons"), QString());
        u.aprsIcon = new IconEdit({QStringLiteral("aprs")}, changed, card);
        form->addRow(tr("APRS stations"), u.aprsIcon);
        u.adsbIcon = new IconEdit({QStringLiteral("adsb"), QStringLiteral("adsbheli")}, changed, card);
        form->addRow(tr("Civil aircraft"), u.adsbIcon);
        u.adsbMilIcon = new IconEdit({QStringLiteral("adsbmil"), QStringLiteral("adsbmilheli")}, changed, card);
        form->addRow(tr("Military aircraft"), u.adsbMilIcon);
        u.meshIcon = new IconEdit({QStringLiteral("mesh")}, changed, card);
        form->addRow(tr("Meshtastic nodes"), u.meshIcon);
        u.meshcoreIcon = new IconEdit({QStringLiteral("meshcore")}, changed, card);
        form->addRow(tr("MeshCore nodes"), u.meshcoreIcon);
    }

    // ------------------------------------------------------------ receivers
    section(tr("Receivers"));
    {
        auto [card, form] = makeCard(tr("APRS"), tr("144 MHz packet radio"));
        u.aprsFreq = freqBox(card);
        form->addRow(tr("Frequency"), u.aprsFreq);
        u.aprsOffset = new QDoubleSpinBox(card);
        u.aprsOffset->setRange(-1000, 1000);
        u.aprsOffset->setDecimals(1);
        u.aprsOffset->setSuffix(tr(" kHz"));
        u.aprsOffset->setToolTip(tr("Tune the dongle this far from the APRS frequency, away from its DC spike"));
        form->addRow(tr("Tuning offset"), u.aprsOffset);
        u.aprsGain = new GainEdit(card);
        form->addRow(tr("Gain"), u.aprsGain);
        u.aprsPpm = ppmBox(card);
        form->addRow(tr("Frequency correction"), u.aprsPpm);
        u.aprsDongle = new DongleCombo(card);
        form->addRow(tr("Dongle"), u.aprsDongle);
    }
    {
        auto [card, form] = makeCard(tr("ADS-B"), tr("1090 MHz aircraft"));
        u.adsbGain = new GainEdit(card);
        form->addRow(tr("Gain"), u.adsbGain);
        u.adsbPpm = ppmBox(card);
        form->addRow(tr("Frequency correction"), u.adsbPpm);
        u.adsbDongle = new DongleCombo(card);
        form->addRow(tr("Dongle"), u.adsbDongle);
    }
    {
        auto [card, form] = makeCard(tr("Meshtastic"), tr("LoRa mesh (headers; public channel decrypted)"));
        u.meshPreset = new QComboBox(card);
        for (const lora::MeshPreset& p : lora::meshPresets())
            u.meshPreset->addItem(QStringLiteral("%1 (SF%2, %3 kHz)").arg(p.name).arg(p.sf).arg(p.bandwidth / 1e3), p.name);
        form->addRow(tr("Preset"), u.meshPreset);
        auto* fr = new QWidget(card);
        auto* fh = new QHBoxLayout(fr);
        fh->setContentsMargins(0, 0, 0, 0);
        u.meshFreq = freqBox(fr);
        auto* def = new QPushButton(tr("Default for preset"), fr);
        def->setToolTip(tr("The preset's default channel in the US 902–928 MHz band"));
        fh->addWidget(u.meshFreq);
        fh->addWidget(def);
        fh->addStretch();
        form->addRow(tr("Frequency"), fr);
        connect(def, &QPushButton::clicked, this, [this] {
            const double hz = lora::meshDefaultFrequencyUs(m_ui->meshPreset->currentData().toString());
            if (hz > 0)
                m_ui->meshFreq->setValue(hz / 1e6);
        });
        u.meshGain = new GainEdit(card);
        form->addRow(tr("Gain"), u.meshGain);
        u.meshPpm = ppmBox(card);
        form->addRow(tr("Frequency correction"), u.meshPpm);
        u.meshDongle = new DongleCombo(card);
        form->addRow(tr("Dongle"), u.meshDongle);
        u.meshPublic = new QCheckBox(tr("Decrypt the public default channel"), card);
        form->addRow(QString(), u.meshPublic);

        auto* chw = new QWidget(card);
        auto* chv = new QVBoxLayout(chw);
        chv->setContentsMargins(0, 0, 0, 0);
        u.meshChannels = new QTableWidget(0, 2, chw);
        u.meshChannels->setHorizontalHeaderLabels({tr("Channel name"), tr("Key (base64 or hex)")});
        u.meshChannels->horizontalHeader()->setStretchLastSection(true);
        u.meshChannels->horizontalHeader()->resizeSection(0, 160);
        u.meshChannels->verticalHeader()->hide();
        u.meshChannels->setMinimumWidth(460);
        u.meshChannels->setMaximumHeight(150);
        u.meshChannels->setSelectionBehavior(QAbstractItemView::SelectRows);
        chv->addWidget(u.meshChannels);
        auto* bh = new QHBoxLayout;
        auto* add = new QPushButton(tr("Add channel"), chw);
        auto* del = new QPushButton(tr("Remove"), chw);
        bh->addWidget(add);
        bh->addWidget(del);
        bh->addStretch();
        chv->addLayout(bh);
        chv->addWidget(note(tr("Your own channels, as the Meshtastic app shows them. The keys are stored encrypted.")));
        form->addRow(tr("Own channels"), chw);
        connect(add, &QPushButton::clicked, this, [this] {
            QTableWidget* t = m_ui->meshChannels;
            t->insertRow(t->rowCount());
            t->setItem(t->rowCount() - 1, 0, new QTableWidgetItem);
            t->setItem(t->rowCount() - 1, 1, new QTableWidgetItem);
            t->editItem(t->item(t->rowCount() - 1, 0));
            markDirty();
        });
        connect(del, &QPushButton::clicked, this, [this] {
            QTableWidget* t = m_ui->meshChannels;
            const int r = t->currentRow();
            if (r >= 0) {
                t->removeRow(r);
                markDirty();
            }
        });
        connect(u.meshChannels, &QTableWidget::itemChanged, this, [this] { markDirty(); });
    }
    {
        auto [card, form] = makeCard(tr("MeshCore"), tr("LoRa mesh node adverts: name, type and position"));
        u.mcPreset = new QComboBox(card);
        for (const MeshcorePreset& p : kMeshcorePresets)
            u.mcPreset->addItem(tr(p.label), int(&p - kMeshcorePresets));
        u.mcPreset->addItem(tr("Custom"), -1);
        form->addRow(tr("Preset"), u.mcPreset);
        u.mcFreq = freqBox(card);
        form->addRow(tr("Frequency"), u.mcFreq);
        u.mcSf = new QComboBox(card);
        for (int sf = 7; sf <= 12; ++sf)
            u.mcSf->addItem(QStringLiteral("SF%1").arg(sf), sf);
        form->addRow(tr("Spreading factor"), u.mcSf);
        u.mcBw = new QComboBox(card);
        for (double bw : {62.5, 125.0, 250.0, 500.0})
            u.mcBw->addItem(QStringLiteral("%1 kHz").arg(bw), bw);
        form->addRow(tr("Bandwidth"), u.mcBw);
        u.mcGain = new GainEdit(card);
        form->addRow(tr("Gain"), u.mcGain);
        u.mcPpm = ppmBox(card);
        form->addRow(tr("Frequency correction"), u.mcPpm);
        u.mcDongle = new DongleCombo(card);
        form->addRow(tr("Dongle"), u.mcDongle);
        form->addRow(QString(), note(tr("Nodes announce themselves with adverts, sent in the clear; repeaters and "
                                        "companions that share a location appear on the map. Messages stay encrypted "
                                        "and are not shown. The coding rate is read from each packet.")));
        connect(u.mcPreset, &QComboBox::activated, this, [this] {
            const int i = m_ui->mcPreset->currentData().toInt();
            if (i < 0)
                return;
            const MeshcorePreset& p = kMeshcorePresets[i];
            m_ui->mcFreq->setValue(p.mhz);
            m_ui->mcSf->setCurrentIndex(m_ui->mcSf->findData(p.sf));
            m_ui->mcBw->setCurrentIndex(m_ui->mcBw->findData(p.bwKHz));
        });
        connect(u.mcFreq, &QDoubleSpinBox::valueChanged, this, &SettingsPage::syncMeshcorePreset);
        connect(u.mcSf, &QComboBox::currentIndexChanged, this, &SettingsPage::syncMeshcorePreset);
        connect(u.mcBw, &QComboBox::currentIndexChanged, this, &SettingsPage::syncMeshcorePreset);
    }

    // ------------------------------------------------------------ location & general
    section(tr("General"));
    {
        auto [card, form] = makeCard(tr("Home location"), tr("centre of the map and distances"));
        auto* hw = new QWidget(card);
        auto* hh = new QHBoxLayout(hw);
        hh->setContentsMargins(0, 0, 0, 0);
        u.home = new QLineEdit(hw);
        u.home->setPlaceholderText(tr("e.g. 38.8895, -77.0353  ·  38°53'22\"N 77°02'07\"W  ·  FM18lv"));
        u.home->setMinimumWidth(380);
        u.home->setClearButtonEnabled(true);
        hh->addWidget(u.home);
        hh->addStretch();
        form->addRow(tr("Position"), hw);
        u.homeInfo = mutedLabel(QString(), card);
        u.homeInfo->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(QString(), u.homeInfo);
        connect(u.home, &QLineEdit::textEdited, this, [this] { refreshLocationLabel(); });
    }
    {
        auto [card, form] = makeCard(tr("Receivers"), QString());
        u.alternateSec = secondsBox(5, 3600, card);
        form->addRow(tr("Turn length when sharing a dongle"), u.alternateSec);
        u.resumeLast = new QCheckBox(tr("Start the receivers that were on when sdrint was closed"), card);
        form->addRow(QString(), u.resumeLast);
        u.staleEnabled = new QCheckBox(tr("Mark stations as stale when not heard for a while"), card);
        form->addRow(QString(), u.staleEnabled);
        u.aprsStale = secondsBox(0, 86400, card);
        u.adsbStale = secondsBox(0, 86400, card);
        u.meshStale = secondsBox(0, 86400, card);
        for (QSpinBox* b : {u.aprsStale, u.adsbStale, u.meshStale})
            b->setSpecialValueText(tr("never"));
        form->addRow(tr("APRS stale after"), u.aprsStale);
        form->addRow(tr("ADS-B stale after"), u.adsbStale);
        form->addRow(tr("Mesh stale after"), u.meshStale);
        connect(u.staleEnabled, &QCheckBox::toggled, this, [this](bool on) {
            for (QSpinBox* b : {m_ui->aprsStale, m_ui->adsbStale, m_ui->meshStale})
                b->setEnabled(on);
        });
    }

    // ------------------------------------------------------------ online
    // ------------------------------------------------------------ voice codecs (applied at once, not with Apply)
    section(tr("Voice codecs"));
    m_codecs = new CodecCard(ctx, column);
    v->addWidget(m_codecs);

    section(tr("Online services (optional, need Internet)"));
    v->addWidget(note(tr("sdrint works completely offline. The services below are off until you turn them on, and "
                         "only connect to the Internet when they are on or when you press their buttons.")));
    {
        auto [card, form] = makeCard(tr("Notifications"), tr("push alerts to your phone with ntfy"));
        u.ntfyEnabled = new QCheckBox(tr("Send notifications"), card);
        form->addRow(QString(), u.ntfyEnabled);
        u.ntfyServer = new QLineEdit(card);
        u.ntfyServer->setPlaceholderText(QStringLiteral("https://ntfy.sh"));
        u.ntfyServer->setMinimumWidth(300);
        form->addRow(tr("ntfy server"), u.ntfyServer);
        u.ntfyTopic = new QLineEdit(card);
        u.ntfyTopic->setPlaceholderText(tr("e.g. sdrint-k7x2q9"));
        u.ntfyTopic->setMinimumWidth(300);
        form->addRow(tr("Topic (your key)"), u.ntfyTopic);
        auto* tw = new QWidget(card);
        auto* th = new QHBoxLayout(tw);
        th->setContentsMargins(0, 0, 0, 0);
        u.ntfyToken = new QLineEdit(tw);
        u.ntfyToken->setEchoMode(QLineEdit::Password);
        u.ntfyToken->setMinimumWidth(220);
        u.ntfyClearToken = new QPushButton(tr("Clear"), tw);
        th->addWidget(u.ntfyToken);
        th->addWidget(u.ntfyClearToken);
        th->addStretch();
        form->addRow(tr("Access token (optional)"), tw);
        connect(u.ntfyClearToken, &QPushButton::clicked, this, [this] {
            m_ui->ntfyToken->clear();
            m_ui->ntfyTokenCleared = true;
            m_ui->ntfyToken->setPlaceholderText(tr("none"));
            m_ui->ntfyClearToken->setEnabled(false);
            markDirty();
        });
        u.ntfyMilAircraft = new QCheckBox(tr("Military aircraft"), card);
        u.ntfyMilHeli = new QCheckBox(tr("Military helicopters"), card);
        form->addRow(tr("Alert on"), u.ntfyMilAircraft);
        form->addRow(QString(), u.ntfyMilHeli);
        u.ntfyMinCount = new QSpinBox(card);
        u.ntfyMinCount->setRange(1, 50);
        form->addRow(tr("When at least this many are heard within 10 min"), u.ntfyMinCount);
        auto* sw = new QWidget(card);
        auto* sh = new QHBoxLayout(sw);
        sh->setContentsMargins(0, 0, 0, 0);
        u.ntfyTest = new QPushButton(tr("Send test notification"), sw);
        u.ntfyStatus = mutedLabel(QString(), sw);
        u.ntfyStatus->setWordWrap(true);
        sh->addWidget(u.ntfyTest);
        sh->addWidget(u.ntfyStatus, 1);
        form->addRow(QString(), sw);
        form->addRow(QString(), note(tr("Subscribe to the same topic in the ntfy app on your phone. On the public ntfy.sh "
                                        "server anyone who knows a topic can read it, so pick one that is hard to guess. "
                                        "Each aircraft is reported once, and again only after it has not been heard for an "
                                        "hour; at most one alert a minute.")));
        connect(u.ntfyTest, &QPushButton::clicked, this, [this] {
            if (m_dirty && !apply())
                return;
            QString err;
            if (!m_ctx->notifier()->sendTest(&err)) {
                m_ui->ntfyStatus->setText(err);
                m_ui->ntfyStatus->setStyleSheet(QStringLiteral("color: %1").arg(theme().bad.name()));
                return;
            }
            m_ui->ntfyStatus->setStyleSheet(QString());
            m_ui->ntfyStatus->setText(tr("Sending…"));
            for (int s = 1; s <= 20; ++s)
                QTimer::singleShot(s * 1000, this, [this] { refreshNtfyStatus(); });
        });
    }
    {
        auto [card, form] = makeCard(tr("Aircraft database"), tr("type, registration and operator"));
        u.acdbInfo = new QLabel(card);
        u.acdbInfo->setWordWrap(true);
        form->addRow(u.acdbInfo);
        auto* bw = new QWidget(card);
        auto* bh = new QHBoxLayout(bw);
        bh->setContentsMargins(0, 0, 0, 0);
        u.acdbUpdate = new QPushButton(tr("Download worldwide database"), bw);
        u.acdbImport = new QPushButton(tr("Import from file…"), bw);
        u.acdbImport->setToolTip(tr("Install basic-ac-db.json.gz (ADS-B Exchange) or aircraft.csv.gz (tar1090-db) "
                                    "downloaded on another computer. Works offline."));
        u.acdbRemove = new QPushButton(tr("Remove"), bw);
        bh->addWidget(u.acdbUpdate);
        bh->addWidget(u.acdbImport);
        bh->addWidget(u.acdbRemove);
        bh->addStretch();
        form->addRow(bw);
        u.acdbStatus = mutedLabel(QString(), card);
        u.acdbStatus->setWordWrap(true);
        form->addRow(u.acdbStatus);
        form->addRow(note(tr("The FAA registry of US aircraft is built in. The worldwide database (about 650,000 civil "
                             "and military aircraft from every country, with a military flag) comes from "
                             "<a href=\"https://www.adsbexchange.com/data/\">ADS-B Exchange</a>, or the "
                             "<a href=\"https://github.com/wiedehopf/tar1090-db\">tar1090-db</a> copy if that fails. Its "
                             "terms do not allow it to be shipped with sdrint, so it is downloaded (about 16 MB) only when "
                             "you press the button, and used offline after that. For personal, non-commercial use. "
                             "Without Internet here: download <code>basic-ac-db.json.gz</code> elsewhere and use "
                             "<b>Import from file</b>. Private owners' names are not kept.")));
        u.acdbPoll = new QTimer(this);
        u.acdbPoll->setInterval(1000);
        connect(u.acdbPoll, &QTimer::timeout, this, &SettingsPage::refreshAircraftInfo);
        connect(u.acdbUpdate, &QPushButton::clicked, this, [this] {
            if (m_ctx->aircraftDb()->startUpdate())
                m_ui->acdbPoll->start();
            refreshAircraftInfo();
        });
        connect(u.acdbImport, &QPushButton::clicked, this, [this] {
            const QString path = QFileDialog::getOpenFileName(
                this, tr("Import aircraft database"), QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
                tr("Aircraft databases (*.json.gz *.csv.gz *.json *.csv);;All files (*)"));
            if (path.isEmpty())
                return;
            QString err;
            if (!m_ctx->aircraftDb()->startImport(path, &err)) {
                QMessageBox::warning(this, tr("Import aircraft database"), err);
                return;
            }
            m_ui->acdbPoll->start();
            refreshAircraftInfo();
        });
        connect(u.acdbRemove, &QPushButton::clicked, this, [this] {
            if (QMessageBox::question(this, tr("Remove aircraft database"),
                                      tr("Remove the worldwide aircraft database? The built-in FAA registry stays."))
                != QMessageBox::Yes)
                return;
            QString err;
            if (!m_ctx->aircraftDb()->remove(&err))
                QMessageBox::warning(this, tr("Remove aircraft database"), err);
            refreshAircraftInfo();
        });
        connect(ctx->aircraftDb(), &services::AircraftDbStore::updateFinished, this, [this] {
            m_ui->acdbPoll->stop();
            refreshAircraftInfo();
        });
    }
    {
        auto [card, form] = makeCard(tr("Map data"), tr("airports and military airfields (OurAirports, public domain)"));
        u.airportsInfo = new QLabel(card);
        u.airportsInfo->setWordWrap(true);
        form->addRow(u.airportsInfo);
        auto* bw = new QWidget(card);
        auto* bh = new QHBoxLayout(bw);
        bh->setContentsMargins(0, 0, 0, 0);
        u.airportsUpdate = new QPushButton(tr("Update airport data"), bw);
        u.airportsStatus = mutedLabel(QString(), bw);
        u.airportsStatus->setWordWrap(true);
        bh->addWidget(u.airportsUpdate);
        bh->addWidget(u.airportsStatus, 1);
        form->addRow(bw);
        form->addRow(note(tr("Built into sdrint, so the map works without Internet. Updating downloads the current data "
                             "only when you press the button, and replaces the saved copy only if the whole update "
                             "succeeds.")));
        connect(u.airportsUpdate, &QPushButton::clicked, this, [this] {
            m_ctx->airports()->startUpdate();
            refreshAirportsInfo();
        });
        connect(ctx->airports(), &services::AirportsStore::updateFinished, this, &SettingsPage::refreshAirportsInfo);
    }
    v->addStretch();

    // ------------------------------------------------------------ save bar
    auto* bar = new QFrame(this);
    bar->setFrameShape(QFrame::NoFrame);
    bar->setAutoFillBackground(true);
    bar->setBackgroundRole(QPalette::Base);
    auto* bl = new QHBoxLayout(bar);
    bl->setContentsMargins(16, 8, 16, 8);
    u.message = new QLabel(bar);
    u.message->setWordWrap(true);
    u.revert = new QPushButton(tr("Revert"), bar);
    u.applyButton = new QPushButton(tr("Apply"), bar);
    u.applyButton->setProperty("role", QStringLiteral("primary"));
    u.applyButton->setDefault(true);
    bl->addWidget(u.message, 1);
    bl->addWidget(u.revert);
    bl->addWidget(u.applyButton);
    auto* line = new QFrame(this);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Plain);
    outer->addWidget(line);
    outer->addWidget(bar);
    connect(u.revert, &QPushButton::clicked, this, [this] {
        load();
        m_ui->message->setText(tr("Changes discarded."));
        m_ui->message->setStyleSheet(QString());
    });
    connect(u.applyButton, &QPushButton::clicked, this, [this] { apply(); });

    // ------------------------------------------------------------ live updates
    connect(ctx->engine()->deviceMonitor, &device::DeviceMonitor::devicesChanged, this, [this] { refreshDongles(); });
    connect(ctx, &AppContext::settingsApplied, this, [this] {
        // e.g. the theme chosen in the View menu
        const int i = m_ui->theme->findData(m_ctx->settings().theme);
        if (i >= 0)
            m_ui->theme->setCurrentIndex(i);
        if (!m_dirty)
            load();
    });
    connect(ThemeManager::instance(), &ThemeManager::changed, this, [this] {
        for (IconEdit* e : {m_ui->aprsIcon, m_ui->adsbIcon, m_ui->adsbMilIcon, m_ui->meshIcon, m_ui->meshcoreIcon})
            e->sync();
        refreshLocationLabel();
        refreshAircraftInfo();
        refreshAirportsInfo();
        refreshNtfyStatus();
    });

    load();
    watchEdits(column);
}

void SettingsPage::showCodecs()
{
    QTimer::singleShot(0, this, [this] { m_scroll->ensureWidgetVisible(m_codecs, 0, 0); });
}

SettingsPage::~SettingsPage() = default;

void SettingsPage::watchEdits(QWidget* root)
{
    for (QLineEdit* w : root->findChildren<QLineEdit*>())
        if (w != m_ui->home && !m_codecs->isAncestorOf(w))   // the codec card does not wait for Apply
            connect(w, &QLineEdit::textEdited, this, &SettingsPage::markDirty);
    connect(m_ui->home, &QLineEdit::textEdited, this, &SettingsPage::markDirty);
    for (QSpinBox* w : root->findChildren<QSpinBox*>())
        connect(w, &QSpinBox::valueChanged, this, &SettingsPage::markDirty);
    for (QDoubleSpinBox* w : root->findChildren<QDoubleSpinBox*>())
        connect(w, &QDoubleSpinBox::valueChanged, this, &SettingsPage::markDirty);
    for (QComboBox* w : root->findChildren<QComboBox*>())
        if (w != m_ui->theme)
            connect(w, &QComboBox::activated, this, &SettingsPage::markDirty);
    for (QCheckBox* w : root->findChildren<QCheckBox*>())
        connect(w, &QCheckBox::toggled, this, &SettingsPage::markDirty);
}

void SettingsPage::markDirty()
{
    if (!m_loading)
        setDirty(true);
}

void SettingsPage::setDirty(bool dirty)
{
    m_dirty = dirty;
    m_ui->applyButton->setEnabled(dirty);
    m_ui->revert->setEnabled(dirty);
    if (dirty) {
        m_ui->message->setStyleSheet(QString());
        m_ui->message->setText(tr("Unsaved changes."));
    }
}

void SettingsPage::load()
{
    m_loading = true;
    Ui& u = *m_ui;
    const AppSettings& s = m_ctx->settings();

    u.theme->setCurrentIndex(std::max(0, u.theme->findData(themeModeName(themeModeFromName(s.theme)))));
    {
        const int i = u.fftSize->findData(s.fftSize);
        u.fftSize->setCurrentIndex(i >= 0 ? i : u.fftSize->findData(1024));
    }
    u.rowsPerSecond->setValue(s.rowsPerSecond);
    u.waterfall->setChecked(s.showWaterfall);
    u.autoScale->setChecked(s.autoScale);
    u.minDb->setValue(s.minDb);
    u.maxDb->setValue(s.maxDb);
    u.minDb->parentWidget()->setEnabled(!s.autoScale);
    u.aprsIcon->set(s.aprsIcon);
    u.adsbIcon->set(s.adsbIcon);
    u.adsbMilIcon->set(s.adsbMilIcon);
    u.meshIcon->set(s.meshIcon);
    u.meshcoreIcon->set(s.radio(kSourceMeshcore).icon);

    u.aprsFreq->setValue(s.aprsFreqHz / 1e6);
    u.aprsOffset->setValue(s.aprsOffsetHz / 1e3);
    u.aprsGain->setTenths(s.aprsGainTenths);
    u.aprsPpm->setValue(s.aprsPpm);
    u.aprsDongle->setId(s.aprsDeviceId);
    u.adsbGain->setTenths(s.adsbGainTenths);
    u.adsbPpm->setValue(s.adsbPpm);
    u.adsbDongle->setId(s.adsbDeviceId);

    u.meshPreset->setCurrentIndex(std::max(0, u.meshPreset->findData(s.meshPreset)));
    u.meshFreq->setValue(s.meshFreqHz / 1e6);
    u.meshGain->setTenths(s.meshGainTenths);
    u.meshPpm->setValue(s.meshPpm);
    u.meshDongle->setId(s.meshDeviceId);
    u.meshPublic->setChecked(s.meshDecodePublic);
    {
        const QSignalBlocker b(u.meshChannels);
        u.meshChannels->setRowCount(0);
        for (const QString& c : s.meshChannels) {
            const int bar = int(c.lastIndexOf(QLatin1Char('|')));
            if (bar < 0)
                continue;
            const int r = u.meshChannels->rowCount();
            u.meshChannels->insertRow(r);
            u.meshChannels->setItem(r, 0, new QTableWidgetItem(c.left(bar)));
            u.meshChannels->setItem(r, 1, new QTableWidgetItem(c.mid(bar + 1)));
        }
    }

    const AppSettings::Radio mc = s.radio(kSourceMeshcore);
    u.mcFreq->setValue(mc.freqsHz.value(0, 910.525e6) / 1e6);
    u.mcSf->setCurrentIndex(std::max(0, u.mcSf->findData(s.meshcoreSf)));
    u.mcBw->setCurrentIndex(std::max(0, u.mcBw->findData(s.meshcoreBwHz / 1e3)));
    u.mcGain->setTenths(mc.gainTenths);
    u.mcPpm->setValue(mc.ppm);
    u.mcDongle->setId(mc.deviceId);
    syncMeshcorePreset();

    u.homeLat = s.homeLat;
    u.homeLon = s.homeLon;
    u.home->setText(s.homeLat && s.homeLon ? map::formatDecimal(*s.homeLat, *s.homeLon) : QString());
    refreshLocationLabel();
    u.alternateSec->setValue(s.alternateSec);
    u.resumeLast->setChecked(s.resumeLastMode);
    u.staleEnabled->setChecked(s.staleEnabled);
    u.aprsStale->setValue(s.aprsStaleSec);
    u.adsbStale->setValue(s.adsbStaleSec);
    u.meshStale->setValue(s.meshStaleSec);
    for (QSpinBox* b : {u.aprsStale, u.adsbStale, u.meshStale})
        b->setEnabled(s.staleEnabled);

    u.ntfyEnabled->setChecked(s.ntfyEnabled);
    u.ntfyServer->setText(s.ntfyServer);
    u.ntfyTopic->setText(s.ntfyTopic);
    u.ntfyToken->clear();
    u.ntfyTokenCleared = false;
    u.ntfyToken->setPlaceholderText(s.ntfyToken.isEmpty() ? tr("none") : tr("saved (type to replace)"));
    u.ntfyClearToken->setEnabled(!s.ntfyToken.isEmpty());
    u.ntfyMilAircraft->setChecked(s.ntfyMilAircraft);
    u.ntfyMilHeli->setChecked(s.ntfyMilHelicopters);
    u.ntfyMinCount->setValue(s.ntfyMinCount);

    refreshDongles();
    refreshAircraftInfo();
    refreshAirportsInfo();
    refreshNtfyStatus();
    m_loading = false;
    setDirty(false);
    u.message->clear();
}

bool SettingsPage::apply()
{
    Ui& u = *m_ui;
    AppSettings s = m_ctx->settings();
    QString err;
    auto fail = [&](const QString& e, QWidget* focus) {
        if (err.isEmpty()) {
            err = e;
            if (focus)
                focus->setFocus();
        }
    };

    s.theme = u.theme->currentData().toString();
    s.fftSize = u.fftSize->currentData().toInt();
    s.rowsPerSecond = u.rowsPerSecond->value();
    s.showWaterfall = u.waterfall->isChecked();
    s.autoScale = u.autoScale->isChecked();
    if (!s.autoScale && u.minDb->value() >= u.maxDb->value())
        fail(tr("The fixed spectrum range needs a minimum below the maximum."), u.minDb);
    s.minDb = u.minDb->value();
    s.maxDb = u.maxDb->value();
    s.aprsIcon = u.aprsIcon->get();
    s.adsbIcon = u.adsbIcon->get();
    s.adsbMilIcon = u.adsbMilIcon->get();
    s.meshIcon = u.meshIcon->get();

    s.aprsFreqHz = std::round(u.aprsFreq->value() * 1e6);
    s.aprsOffsetHz = std::round(u.aprsOffset->value() * 1e3);
    s.aprsGainTenths = u.aprsGain->tenths();
    s.aprsPpm = u.aprsPpm->value();
    s.aprsDeviceId = u.aprsDongle->id();
    s.adsbGainTenths = u.adsbGain->tenths();
    s.adsbPpm = u.adsbPpm->value();
    s.adsbDeviceId = u.adsbDongle->id();

    if (const auto p = lora::meshPreset(u.meshPreset->currentData().toString()))
        s.meshPreset = p->name;
    else
        fail(tr("Unknown Meshtastic preset."), u.meshPreset);
    s.meshFreqHz = std::round(u.meshFreq->value() * 1e6);
    s.meshGainTenths = u.meshGain->tenths();
    s.meshPpm = u.meshPpm->value();
    s.meshDeviceId = u.meshDongle->id();
    s.meshDecodePublic = u.meshPublic->isChecked();
    s.meshChannels.clear();
    for (int r = 0; r < u.meshChannels->rowCount(); ++r) {
        const QString name = u.meshChannels->item(r, 0) ? u.meshChannels->item(r, 0)->text().trimmed() : QString();
        const QString key = u.meshChannels->item(r, 1) ? u.meshChannels->item(r, 1)->text().trimmed() : QString();
        if (name.isEmpty() && key.isEmpty())
            continue;
        if (name.isEmpty() || name.contains(QLatin1Char('|')) || name.size() > 32)
            fail(tr("Meshtastic channel %1: the name must be 1 to 32 characters, without “|”.").arg(r + 1), u.meshChannels);
        else if (!lora::meshParsePskText(key))
            fail(tr("Meshtastic channel “%1”: the key must be base64 (e.g. AQ==, 24 or 44 characters) or hex.").arg(name),
                 u.meshChannels);
        else
            s.meshChannels << name + QLatin1Char('|') + key;
    }

    {
        AppSettings::Radio& r = s.radio(kSourceMeshcore);
        const QList<double> f{std::round(u.mcFreq->value() * 1e6)};
        const QString ferr = AppSettings::radioFreqError(kSourceMeshcore, f);
        if (ferr.isEmpty())
            r.freqsHz = f;
        else
            fail(tr("MeshCore: %1").arg(ferr), u.mcFreq);
        r.gainTenths = u.mcGain->tenths();
        r.ppm = u.mcPpm->value();
        r.deviceId = u.mcDongle->id();
        r.icon = u.meshcoreIcon->get();
        s.meshcoreSf = u.mcSf->currentData().toInt();
        const double bw = u.mcBw->currentData().toDouble() * 1e3;
        if (AppSettings::isMeshcoreBandwidth(bw))
            s.meshcoreBwHz = bw;
        else
            fail(tr("MeshCore bandwidth must be 62.5, 125, 250 or 500 kHz."), u.mcBw);
    }

    if (u.homeError)
        fail(tr("The home position is not understood. Use e.g. 38.8895, -77.0353 or a grid square like FM18lv, or "
                "leave it empty."),
             u.home);
    s.homeLat = u.homeLat;
    s.homeLon = u.homeLon;
    s.alternateSec = u.alternateSec->value();
    s.resumeLastMode = u.resumeLast->isChecked();
    s.staleEnabled = u.staleEnabled->isChecked();
    s.aprsStaleSec = u.aprsStale->value();
    s.adsbStaleSec = u.adsbStale->value();
    s.meshStaleSec = u.meshStale->value();

    s.ntfyEnabled = u.ntfyEnabled->isChecked();
    s.ntfyMilAircraft = u.ntfyMilAircraft->isChecked();
    s.ntfyMilHelicopters = u.ntfyMilHeli->isChecked();
    s.ntfyMinCount = u.ntfyMinCount->value();
    {
        QString url = u.ntfyServer->text().trimmed();
        while (url.endsWith(QLatin1Char('/')))
            url.chop(1);
        if (url.isEmpty())
            url = AppSettings().ntfyServer;
        if (services::isValidNtfyServer(url))
            s.ntfyServer = url;
        else
            fail(tr("The ntfy server must look like https://ntfy.sh"), u.ntfyServer);
        const QString t = u.ntfyTopic->text().trimmed();
        if (t.isEmpty() || services::isValidNtfyTopic(t))
            s.ntfyTopic = t;
        else
            fail(tr("The ntfy topic may only use letters, digits, - and _ (up to 64)."), u.ntfyTopic);
        if (!u.ntfyToken->text().trimmed().isEmpty())
            s.ntfyToken = u.ntfyToken->text().trimmed().left(256);
        else if (u.ntfyTokenCleared)
            s.ntfyToken.clear();
        if (s.ntfyEnabled && s.ntfyTopic.isEmpty())
            fail(tr("Set an ntfy topic to turn notifications on."), u.ntfyTopic);
    }

    if (!err.isEmpty()) {
        u.message->setText(err);
        u.message->setStyleSheet(QStringLiteral("color: %1").arg(theme().bad.name()));
        return false;
    }

    const AppSettings old = m_ctx->settings();
    const bool retune =
        old.aprsFreqHz != s.aprsFreqHz || old.aprsOffsetHz != s.aprsOffsetHz || old.aprsGainTenths != s.aprsGainTenths
        || old.aprsPpm != s.aprsPpm || old.adsbGainTenths != s.adsbGainTenths || old.adsbPpm != s.adsbPpm
        || old.meshFreqHz != s.meshFreqHz || old.meshPreset != s.meshPreset || old.meshGainTenths != s.meshGainTenths
        || old.meshPpm != s.meshPpm || old.aprsDeviceId != s.aprsDeviceId || old.adsbDeviceId != s.adsbDeviceId
        || old.meshDeviceId != s.meshDeviceId || old.meshcoreSf != s.meshcoreSf || old.meshcoreBwHz != s.meshcoreBwHz
        || old.fftSize != s.fftSize || old.rowsPerSecond != s.rowsPerSecond
        || std::any_of(AppSettings::radioSources().begin(), AppSettings::radioSources().end(), [&](const QString& src) {
               const AppSettings::Radio a = old.radio(src), b = s.radio(src);
               return a.freqsHz != b.freqsHz || a.gainTenths != b.gainTenths || a.ppm != b.ppm || a.deviceId != b.deviceId;
           });
    m_ctx->settings() = s;
    m_ctx->settingsChanged();
    if (retune)
        m_ctx->engine()->controller->restartRunning();
    load();
    u.message->setStyleSheet(QStringLiteral("color: %1").arg(theme().ok.name()));
    u.message->setText(tr("Saved %1.").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss"))));
    return true;
}

void SettingsPage::refreshDongles()
{
    const QList<device::DongleInfo> devices = m_ctx->engine()->controller->devices();
    for (DongleCombo* c : {m_ui->aprsDongle, m_ui->adsbDongle, m_ui->meshDongle, m_ui->mcDongle}) {
        c->remember();
        c->fill(devices);
    }
}

void SettingsPage::refreshLocationLabel()
{
    Ui& u = *m_ui;
    const QString text = u.home->text().trimmed();
    u.homeError = false;
    if (text.isEmpty()) {
        u.homeLat.reset();
        u.homeLon.reset();
        u.homeInfo->setStyleSheet(QString());
        u.homeInfo->setText(tr("Not set: the map starts over the continental US."));
        return;
    }
    const auto p = map::parseCoordinates(text);
    if (!p) {
        u.homeError = true;
        u.homeInfo->setStyleSheet(QStringLiteral("color: %1").arg(theme().bad.name()));
        u.homeInfo->setText(tr("Not understood. Examples: 38.8895, -77.0353 · 38 53.37 N, 77 02.12 W · FM18lv"));
        return;
    }
    u.homeLat = p->lat;
    u.homeLon = p->lon;
    u.homeInfo->setStyleSheet(QString());
    u.homeInfo->setText(QStringLiteral("%1   ·   %2   ·   %3")
                            .arg(map::formatDecimal(p->lat, p->lon), map::formatDms(p->lat, p->lon),
                                 map::maidenhead(p->lat, p->lon)));
}

void SettingsPage::syncMeshcorePreset()
{
    Ui& u = *m_ui;
    const double f = u.mcFreq->value();
    const int sf = u.mcSf->currentData().toInt();
    const double bw = u.mcBw->currentData().toDouble();
    int found = -1;
    for (const MeshcorePreset& p : kMeshcorePresets)
        if (std::abs(p.mhz - f) < 0.0005 && p.sf == sf && p.bwKHz == bw)
            found = int(&p - kMeshcorePresets);
    u.mcPreset->setCurrentIndex(u.mcPreset->findData(found));
}

void SettingsPage::refreshAircraftInfo()
{
    Ui& u = *m_ui;
    const ThemeColors& t = theme();
    const QJsonObject i = m_ctx->aircraftDb()->info();
    QStringList parts;
    const QJsonObject faa = i.value(QStringLiteral("faa")).toObject();
    if (!faa.isEmpty())
        parts << tr("FAA registry built in: %1 US aircraft (%2)")
                     .arg(num(faa.value(QStringLiteral("count")).toInteger()), faa.value(QStringLiteral("date")).toString());
    const QJsonObject w = i.value(QStringLiteral("world")).toObject();
    const bool installed = w.value(QStringLiteral("installed")).toBool();
    if (installed)
        parts << tr("worldwide: %1 aircraft, %2 military (%3, %4)")
                     .arg(num(w.value(QStringLiteral("count")).toInteger()), num(w.value(QStringLiteral("military")).toInteger()),
                          w.value(QStringLiteral("source")).toString(), w.value(QStringLiteral("date")).toString());
    else
        parts << tr("worldwide database not installed");
    const qint64 learned = i.value(QStringLiteral("learned")).toInteger();
    if (learned)
        parts << tr("%1 learned").arg(num(learned));
    u.acdbInfo->setText(parts.join(QStringLiteral(" · ")) + QLatin1Char('.'));
    const bool updating = i.value(QStringLiteral("updating")).toBool();
    u.acdbUpdate->setText(installed ? tr("Update worldwide database") : tr("Download worldwide database"));
    u.acdbUpdate->setEnabled(!updating);
    u.acdbImport->setEnabled(!updating);
    u.acdbRemove->setVisible(installed);
    u.acdbRemove->setEnabled(!updating);
    if (updating) {
        u.acdbStatus->setStyleSheet(QString());
        u.acdbStatus->setText(i.value(QStringLiteral("progress")).toString() + QStringLiteral("…"));
        if (!u.acdbPoll->isActive())
            u.acdbPoll->start();
    } else if (i.contains(QStringLiteral("last"))) {
        const QJsonObject last = i.value(QStringLiteral("last")).toObject();
        const bool ok = last.value(QStringLiteral("ok")).toBool();
        u.acdbStatus->setStyleSheet(QStringLiteral("color: %1").arg((ok ? t.ok : t.bad).name()));
        u.acdbStatus->setText((ok ? QStringLiteral("✓ ") : tr("Not updated: ")) + last.value(QStringLiteral("message")).toString());
    } else {
        u.acdbStatus->clear();
    }
}

void SettingsPage::refreshAirportsInfo()
{
    Ui& u = *m_ui;
    const ThemeColors& t = theme();
    const QJsonObject i = m_ctx->airports()->info();
    u.airportsInfo->setText(tr("%1 from %2: %3 large and %4 medium airports, %5 military airfields.")
                                .arg(i.value(QStringLiteral("source")).toString() == QLatin1String("updated") ? tr("Updated copy")
                                                                                                         : tr("Built-in copy"),
                                     i.value(QStringLiteral("generated")).toString(),
                                     num(i.value(QStringLiteral("large")).toInteger()),
                                     num(i.value(QStringLiteral("medium")).toInteger()),
                                     num(i.value(QStringLiteral("military")).toInteger())));
    const bool updating = i.value(QStringLiteral("updating")).toBool();
    u.airportsUpdate->setEnabled(!updating);
    if (updating) {
        u.airportsStatus->setStyleSheet(QString());
        u.airportsStatus->setText(tr("Downloading and checking…"));
    } else if (i.contains(QStringLiteral("last"))) {
        const QJsonObject last = i.value(QStringLiteral("last")).toObject();
        const bool ok = last.value(QStringLiteral("ok")).toBool();
        u.airportsStatus->setStyleSheet(QStringLiteral("color: %1").arg((ok ? t.ok : t.bad).name()));
        u.airportsStatus->setText((ok ? QStringLiteral("✓ ") : tr("Not updated: ")) + last.value(QStringLiteral("message")).toString());
    } else {
        u.airportsStatus->clear();
    }
}

void SettingsPage::refreshNtfyStatus()
{
    Ui& u = *m_ui;
    const QJsonObject st = m_ctx->notifier()->status();
    if (!st.contains(QStringLiteral("last")))
        return;
    const QJsonObject last = st.value(QStringLiteral("last")).toObject();
    const bool ok = last.value(QStringLiteral("ok")).toBool();
    QDateTime when = QDateTime::fromString(last.value(QStringLiteral("time")).toString(), Qt::ISODate);
    u.ntfyStatus->setStyleSheet(QStringLiteral("color: %1").arg((ok ? theme().ok : theme().bad).name()));
    u.ntfyStatus->setText(QStringLiteral("%1: %2").arg(when.isValid() ? when.toLocalTime().toString(QStringLiteral("HH:mm:ss"))
                                                                      : QString(),
                                                       last.value(QStringLiteral("message")).toString()));
}

} // namespace sdrint::ui
