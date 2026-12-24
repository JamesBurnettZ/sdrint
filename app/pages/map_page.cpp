// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 SDRInt contributors
#include "pages/map_page.h"

#include "app_context.h"
#include "helpers.h"
#include "map/coords.h"
#include "theme.h"
#include "widgets/map_view.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QShortcut>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

namespace sdrint::ui {

namespace {

QToolButton* toggle(const QString& text, const QString& tip, QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setText(text);
    b->setToolTip(tip);
    b->setCheckable(true);
    b->setFocusPolicy(Qt::NoFocus);
    return b;
}

// A button with a menu of check boxes, which stays open while they are clicked.
QMenu* menuButton(const QString& text, QWidget* parent, QHBoxLayout* to)
{
    auto* b = new QToolButton(parent);
    b->setText(text);
    b->setFocusPolicy(Qt::NoFocus);
    b->setPopupMode(QToolButton::InstantPopup);
    b->setProperty("action", true);
    auto* m = new QMenu(b);
    b->setMenu(m);
    to->addWidget(b);
    return m;
}

QCheckBox* menuCheck(const QString& text, const QString& tip, QMenu* menu)
{
    auto* box = new QWidget(menu);
    auto* h = new QHBoxLayout(box);
    h->setContentsMargins(10, 4, 16, 4);
    auto* c = new QCheckBox(text, box);
    c->setToolTip(tip);
    h->addWidget(c);
    auto* a = new QWidgetAction(menu);
    a->setDefaultWidget(box);
    menu->addAction(a);
    return c;
}

} // namespace

MapPage::MapPage(AppContext* ctx, QWidget* parent) : QWidget(parent), m_ctx(ctx)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);

    // tool bar
    auto* bar = new QWidget(this);
    m_bar = bar;
    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(10, 6, 10, 6);
    h->setSpacing(4);

    m_view = new MapView(ctx, false);
    MapModel* model = MapModel::of(ctx);

    // which map
    m_offline = toggle(tr("Offline"), tr("The built-in map: works without internet"), bar);
    m_online = toggle(tr("OpenMap"), tr("OpenStreetMap, with streets and buildings.\nNeeds internet; their server sees which area you look at."), bar);
    auto* kind = new QButtonGroup(this);
    kind->setExclusive(true);
    kind->addButton(m_offline);
    kind->addButton(m_online);
    (m_view->online() ? m_online : m_offline)->setChecked(true);
    connect(m_online, &QToolButton::toggled, m_view, &MapView::setOnline);
    auto* pair = new QHBoxLayout;
    pair->setSpacing(0);
    pair->addWidget(m_offline);
    pair->addWidget(m_online);
    h->addLayout(pair);

    // receivers
    QMenu* show = menuButton(tr("Show"), bar, h);
    for (const QString& src : {QString(kSourceAprs), QString(kSourceAdsb), QString(kSourceMesh), QString(kSourceMeshcore), QString(kSourceIsm), QString(kSourceRadio),
                               QStringLiteral("pins")}) {
        QCheckBox* b = menuCheck(src == QLatin1String("pins") ? tr("Pins") : sourceName(src), tr("Show or hide on the map"), show);
        b->setProperty("mapSource", src);
        connect(b, &QCheckBox::toggled, this, [this, src](bool on) { m_view->setSourceShown(src, on); });
        m_sourceBtns.append(b);
    }

    // time window
    auto* window = new QComboBox(bar);
    window->setFocusPolicy(Qt::NoFocus);
    window->setToolTip(tr("Show what was heard in this time"));
    const QList<QPair<int, QString>> windows{{1, tr("1 min")}, {5, tr("5 min")},   {15, tr("15 min")}, {60, tr("1 h")},
                                             {360, tr("6 h")}, {1440, tr("24 h")}, {0, tr("All")}};
    for (const auto& [min, label] : windows)
        window->addItem(label, min);
    int idx = window->findData(ctx->settings().mapWindowMin);
    if (idx < 0) {
        window->addItem(tr("%1 min").arg(ctx->settings().mapWindowMin), ctx->settings().mapWindowMin);
        idx = window->count() - 1;
    }
    window->setCurrentIndex(idx);
    // activated: picking the same time again also brings back a cleared map
    connect(window, &QComboBox::activated, this, [model, window](int i) { model->setWindowMinutes(window->itemData(i).toInt()); });
    h->addWidget(window);

    // layers
    QMenu* layerMenu = menuButton(tr("Layers"), bar, h);
    const QList<std::tuple<QString, QString, QString>> layers{
        {QStringLiteral("trails"), tr("Tracks"), tr("Recent tracks")},
        {QStringLiteral("labels"), tr("Labels"), tr("Station and airport names")},
        {QStringLiteral("places"), tr("Places"), tr("Cities and towns")},
        {QStringLiteral("roads"), tr("Roads"), tr("Interstates, US routes and highways")},
        {QStringLiteral("states"), tr("States"), tr("State and province lines")},
        {QStringLiteral("airports"), tr("Airports"), tr("Large and medium airports")},
        {QStringLiteral("military"), tr("Military bases"), tr("Military airfields")},
    };
    for (const auto& [id, text, tip] : layers) {
        QCheckBox* b = menuCheck(text, tip, layerMenu);
        b->setProperty("mapLayer", id);
        const QString layer = id;
        connect(b, &QCheckBox::toggled, this, [this, layer](bool on) { m_view->setLayerShown(layer, on); });
        m_layerBtns.append(b);
    }
    h->addStretch();

    m_pinBtn = toggle(tr("Pin"), tr("Click the map to place a pin (right-click a pin to remove it)"), bar);
    m_pinBtn->setProperty("action", true);
    connect(m_pinBtn, &QToolButton::toggled, m_view, &MapView::setPinMode);
    connect(m_view, &MapView::pinModeChanged, m_pinBtn, &QToolButton::setChecked);
    h->addWidget(m_pinBtn);
    auto* clear = new QToolButton(bar);
    clear->setText(tr("Clear"));
    clear->setToolTip(tr("Clear the map: what has been heard so far is hidden, and new positions appear as they come.\n"
                         "Nothing is deleted, and pins stay. Pick a time again to bring it back."));
    clear->setFocusPolicy(Qt::NoFocus);
    clear->setProperty("action", true);
    connect(clear, &QToolButton::clicked, model, &MapModel::clear);
    h->addWidget(clear);
    auto* fit = new QToolButton(bar);
    fit->setText(tr("Fit"));
    fit->setToolTip(tr("Show all stations"));
    fit->setFocusPolicy(Qt::NoFocus);
    fit->setProperty("action", true);
    connect(fit, &QToolButton::clicked, m_view, &MapView::fitAll);
    h->addWidget(fit);
    auto* full = new QToolButton(bar);
    full->setText(tr("Full"));
    full->setToolTip(tr("Full screen (F)"));
    full->setFocusPolicy(Qt::NoFocus);
    full->setProperty("action", true);
    connect(full, &QToolButton::clicked, this, &MapPage::toggleFullScreen);
    h->addWidget(full);
    m_layout->addWidget(bar);

    // map + status line
    m_mapBox = new QWidget(this);
    auto* mv = new QVBoxLayout(m_mapBox);
    mv->setContentsMargins(0, 0, 0, 0);
    mv->setSpacing(0);
    m_view->setParent(m_mapBox);
    mv->addWidget(m_view, 1);
    auto* status = new QWidget(m_mapBox);
    auto* sh = new QHBoxLayout(status);
    sh->setContentsMargins(10, 3, 10, 3);
    m_coords = mutedLabel(QString(), status);
    m_coords->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_coords->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_message = new QLabel(status);
    sh->addWidget(m_coords, 1);
    sh->addWidget(m_message);
    mv->addWidget(status);
    m_layout->addWidget(m_mapBox, 1);

    connect(m_view, &MapView::cursorMoved, this, [this](double lat, double lon, bool inside) {
        if (!inside) {
            m_coords->clear();
            return;
        }
        m_coords->setText(QStringLiteral("%1   %2   %3")
                              .arg(map::formatDecimal(lat, lon), map::formatDms(lat, lon), map::maidenhead(lat, lon)));
    });
    auto* msgTimer = new QTimer(this);
    msgTimer->setSingleShot(true);
    connect(msgTimer, &QTimer::timeout, m_message, &QLabel::clear);
    connect(m_view, &MapView::message, this, [this, msgTimer](const QString& t) {
        m_message->setText(t);
        msgTimer->start(5000);
    });

    auto* fs = new QShortcut(QKeySequence(Qt::Key_F), m_mapBox);
    fs->setContext(Qt::WidgetWithChildrenShortcut);
    connect(fs, &QShortcut::activated, this, &MapPage::toggleFullScreen);
    m_mapBox->installEventFilter(this);

    connect(model, &MapModel::changed, this, &MapPage::syncButtons);
    connect(ThemeManager::instance(), &ThemeManager::changed, this, &MapPage::styleButtons);
    styleButtons();
}

// Button colours: only when the theme changes (style sheets are slow to apply).
void MapPage::styleButtons()
{
    const ThemeColors& t = theme();
    m_bar->setStyleSheet(QStringLiteral("QToolButton { padding: 3px 7px; border: 1px solid %1; border-radius: 5px; color: %2; background: transparent; }"
                                        "QToolButton:hover { background: %3; }"
                                        "QToolButton:checked { color: %4; background: %3; border-color: %5; }"
                                        "QToolButton[action=\"true\"] { color: %4; }"
                                        "QToolButton[popupMode=\"2\"] { padding-right: 18px; }")
                             .arg(t.border.name(), t.muted.name(), t.panel2.name(), t.text.name(), t.accent.name()));
    for (QCheckBox* b : std::as_const(m_sourceBtns)) {
        const QString src = b->property("mapSource").toString();
        const QColor c = src == QLatin1String("pins") ? (t.dark ? QColor(0xff, 0xe0, 0x66) : QColor(0xc0, 0x8a, 0x00)) : t.source(src);
        b->setStyleSheet(QStringLiteral("color: %1; font-weight: 600;").arg(c.name()));
    }
    syncButtons();
}

// Checked state of the layer and source buttons.
void MapPage::syncButtons()
{
    for (QCheckBox* b : std::as_const(m_layerBtns)) {
        const bool on = m_view->layerShown(b->property("mapLayer").toString());
        if (b->isChecked() != on) {
            const QSignalBlocker block(b);
            b->setChecked(on);
        }
    }
    for (QCheckBox* b : std::as_const(m_sourceBtns)) {
        const bool on = m_view->sourceShown(b->property("mapSource").toString());
        if (b->isChecked() != on) {
            const QSignalBlocker block(b);
            b->setChecked(on);
        }
    }
}

void MapPage::focusOn(const QString& source, const QString& sourceId, double lat, double lon)
{
    m_view->focusOn(source, sourceId, lat, lon);
}

void MapPage::toggleFullScreen()
{
    if (m_mapBox->isWindow()) {
        m_mapBox->hide();
        m_mapBox->setWindowFlags(Qt::Widget);
        m_mapBox->setParent(this);
        m_layout->addWidget(m_mapBox, 1);
        m_mapBox->show();
    } else {
        m_layout->removeWidget(m_mapBox);
        m_mapBox->setParent(nullptr);
        m_mapBox->setWindowTitle(tr("sdrint – Map"));
        m_mapBox->setWindowFlags(Qt::Window);
        m_mapBox->showFullScreen();
    }
    m_view->setFocus();
}

bool MapPage::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_mapBox && m_mapBox->isWindow()) {
        if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
            toggleFullScreen();
            return true;
        }
        if (e->type() == QEvent::Close) {
            QTimer::singleShot(0, this, &MapPage::toggleFullScreen);
            e->ignore();
            return true;
        }
    }
    return QWidget::eventFilter(o, e);
}

} // namespace sdrint::ui
