#include "dusktune/widgets/accent_settings.hpp"
#include "dusktune/accents.hpp"
#include "dusktune/app_info.hpp"
#include "dusktune/dialogs/color_picker_dialog.hpp"
#include "dusktune/theme.hpp"
#include "dusktune/widgets/settings_card.hpp"
#include "dusktune/widgets/toggle_switch.hpp"
#include "dusktune/windows_accent.hpp"

#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>

namespace dusktune {

ColorSwatch::ColorSwatch(const QColor& color, QWidget* parent) : QAbstractButton(parent), m_color(color)
{
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setFixedSize(sizeHint());
}

void ColorSwatch::setColor(const QColor& color)
{
    m_color = color;
    update();
}

void ColorSwatch::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor text = palette().color(QPalette::WindowText);
    const QRectF outer = QRectF(rect()).adjusted(1, 1, -1, -1);

    // The ring around the chosen (or focused) one leaves a gap, so it shows on any colour.
    if (isChecked() || hasFocus())
    {
        QColor ring = text;
        ring.setAlpha(isChecked() ? 255 : 120);
        p.setPen(QPen(ring, 2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(outer);
    }
    const QRectF disc = outer.adjusted(4, 4, -4, -4);
    const QPointF c = disc.center();
    if (!m_color.isValid())
    {
        QColor edge = palette().color(QPalette::PlaceholderText);
        p.setPen(QPen(underMouse() ? text : edge, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(disc);
        p.drawLine(QPointF(c.x() - 4.5, c.y()), QPointF(c.x() + 4.5, c.y()));
        p.drawLine(QPointF(c.x(), c.y() - 4.5), QPointF(c.x(), c.y() + 4.5));
        return;
    }
    // A faint edge, for a colour close to the card's.
    QColor edge = text;
    edge.setAlpha(underMouse() ? 140 : 50);
    p.setPen(QPen(edge, 1));
    p.setBrush(m_color);
    p.drawEllipse(disc);
    if (isChecked())
    {
        QPainterPath tick;
        tick.moveTo(c + QPointF(-4.5, 0.2));
        tick.lineTo(c + QPointF(-1.4, 3.4));
        tick.lineTo(c + QPointF(4.7, -3.2));
        p.setPen(QPen(theme::readableOn(m_color), 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(tick);
    }
}

void ColorSwatch::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
    {
        click();
        return;
    }
    QAbstractButton::keyPressEvent(event);
}

AccentSettings::AccentSettings(QWidget* window)
    : QObject(window), m_window(window), m_windowsAccent(new WindowsAccent(this))
{
    const QSettings settings = AppSettings();
    m_pureBlack = settings.value("pureBlack", false).toBool();
    m_source = static_cast<Source>(qBound(0, settings.value("accentSource", 0).toInt(), 2));
    if (m_source == Windows && !WindowsAccent::isSupported())
    {
        m_source = Default;
    }
    m_custom = QColor(settings.value("accentColor").toString());
    if (!m_custom.isValid())
    {
        m_custom = theme::accentSwatches().first().color;
    }
    connect(m_windowsAccent, &WindowsAccent::changed, this, [this]() {
        if (m_source == Windows)
        {
            apply();
        }
    });
    apply();
}

void AccentSettings::apply()
{
    theme::Look look;
    look.pureBlack = m_pureBlack;
    look.accent = m_source == Custom ? m_custom : m_source == Windows ? m_windowsAccent->color() : QColor();
    theme::setLook(look);
    emit lookChanged();
}

void AccentSettings::addRows(const SettingsCard& card)
{
    auto* blackSwitch = new ToggleSwitch();
    blackSwitch->setAccessibleName(tr("Pure black"));
    blackSwitch->setChecked(m_pureBlack);
    connect(blackSwitch, &QAbstractButton::toggled, this, [this](bool on) {
        m_pureBlack = on;
        AppSettings().setValue("pureBlack", on);
        apply();
    });
    m_blackRow = MakeSettingsRow(tr("Pure black in dark mode"), blackSwitch);
    AddSettingsRow(card, m_blackRow);

    m_sourceCombo = new QComboBox();
    m_sourceCombo->setAccessibleName(tr("Accent colour"));
    m_sourceCombo->setMinimumWidth(130);
    m_sourceCombo->addItem(tr("Default"), Default);
    if (WindowsAccent::isSupported())
    {
        m_sourceCombo->addItem(tr("Windows"), Windows);
    }
    m_sourceCombo->addItem(tr("Custom"), Custom);
    m_sourceCombo->setCurrentIndex(m_sourceCombo->findData(m_source));
    connect(m_sourceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() {
        m_source = static_cast<Source>(m_sourceCombo->currentData().toInt());
        AppSettings().setValue("accentSource", static_cast<int>(m_source));
        updateRows();
        apply();
    });
    AddSettingsRow(card, MakeSettingsRow(tr("Accent colour"), m_sourceCombo));

    m_swatchRow = new QWidget();
    auto* layout = new QHBoxLayout(m_swatchRow);
    layout->setContentsMargins(12, 8, 16, 10);
    layout->setSpacing(6);
    for (const theme::AccentSwatch& swatch : theme::accentSwatches())
    {
        auto* button = new ColorSwatch(swatch.color);
        button->setAccessibleName(swatch.name);
        button->setToolTip(swatch.name);
        connect(button, &QAbstractButton::clicked, this, [this, button]() { choose(button->color()); });
        layout->addWidget(button);
        m_swatches << button;
    }
    m_ownSwatch = new ColorSwatch(QColor());
    m_ownSwatch->setAccessibleName(tr("Pick another colour"));
    m_ownSwatch->setToolTip(tr("Pick another colour"));
    connect(m_ownSwatch, &QAbstractButton::clicked, this, &AccentSettings::pickColor);
    layout->addWidget(m_ownSwatch);
    layout->addStretch();
    AddSettingsRow(card, m_swatchRow);
    updateRows();
}

void AccentSettings::setThemeMode(int mode)
{
    m_blackRow->setEnabled(mode != 1);
}

void AccentSettings::choose(const QColor& color)
{
    m_custom = color;
    AppSettings().setValue("accentColor", color.name());
    updateRows();
    apply();
}

void AccentSettings::pickColor()
{
    ColorPickerDialog dialog(m_custom, m_window);
    if (dialog.exec() == QDialog::Accepted)
    {
        choose(dialog.color());
    }
    else
    {
        updateRows(); // the click ticked it
    }
}

void AccentSettings::updateRows()
{
    SetRowVisible(m_swatchRow, m_source == Custom);
    bool own = true;
    for (ColorSwatch* swatch : m_swatches)
    {
        const bool chosen = swatch->color() == m_custom;
        swatch->setChecked(chosen);
        own = own && !chosen;
    }
    m_ownSwatch->setColor(own ? m_custom : QColor());
    m_ownSwatch->setChecked(own);
}

}
