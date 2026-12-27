#include "dusktune/device_sound_controller.hpp"
#include "dusktune/app_info.hpp"
#include "dusktune/widgets/toggle_switch.hpp"

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariant>

namespace dusktune {

namespace {

// The name over a muted details line, and an optional button on the right.
QWidget* MakeDeviceRow(const QString& heading, QWidget* trailing, QLabel** nameOut, QLabel** detailsOut)
{
    auto* row = new QWidget();
    row->setMinimumHeight(54);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(16, 8, 16, 8);
    layout->setSpacing(12);
    auto* text = new QVBoxLayout();
    text->setSpacing(2);
    auto* name = new QLabel(heading);
    name->setTextFormat(Qt::PlainText); // device names come from drivers and phones
    name->setWordWrap(true);
    auto* details = new QLabel();
    details->setObjectName("SettingsValue");
    details->setTextFormat(Qt::PlainText);
    details->setWordWrap(true);
    text->addWidget(name);
    text->addWidget(details);
    layout->addLayout(text, 1);
    if (trailing)
    {
        layout->addWidget(trailing, 0, Qt::AlignVCenter);
    }
    *nameOut = name;
    *detailsOut = details;
    return row;
}

}

DeviceSoundController::DeviceSoundController(QObject* parent) : QObject(parent)
{
    // A slider drag changes the sound many times a second; the file is written once it rests.
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(500);
    connect(m_saveTimer, &QTimer::timeout, this, &DeviceSoundController::saveNow);
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this]() {
        if (m_saveTimer->isActive())
        {
            saveNow(); // Windows shutting down may not leave time for the destructor
        }
    });

    QSettings settings = AppSettings();
    m_list.load(settings);
}

DeviceSoundController::~DeviceSoundController()
{
    if (m_saveTimer->isActive())
    {
        saveNow();
    }
}

void DeviceSoundController::addCard(QVBoxLayout* page)
{
    m_card = AddSettingsSection(page, tr("A separate EQ for each device"));

    m_switch = new ToggleSwitch();
    m_switch->setAccessibleName(tr("Remember the sound of each device"));
    m_switch->setChecked(m_list.enabled);
    connect(m_switch, &QAbstractButton::toggled, this, &DeviceSoundController::setEnabled);
    AddSettingsRow(m_card, MakeSettingsRow(tr("Remember the sound of each device"), m_switch));

    AddSettingsRow(m_card, MakeDeviceRow(QString(), nullptr, &m_currentName, &m_currentSummary));
    AddSettingsFooter(page, tr("Speakers, headphones and Bluetooth devices each keep their own equalizer and headphone "
                               "correction. Dusktune switches when Windows plays through another device. "
                               "A new device starts with the sound you have now."));
    updateCurrentRow();
    rebuildList();
}

void DeviceSoundController::start(const std::optional<OutputDevice>& device)
{
    m_started = true;
    m_device = device;
    applyRemembered();
    updateCurrentRow();
    rebuildList();
}

void DeviceSoundController::setDevice(const std::optional<OutputDevice>& device)
{
    if (!m_started || device == m_device)
    {
        return;
    }
    // The old device's entry is up to date already: rememberLive() runs on every change.
    m_device = device;
    applyRemembered();
    updateCurrentRow();
    rebuildList();
}

void DeviceSoundController::applyRemembered()
{
    if (!m_list.enabled || !m_device)
    {
        return;
    }
    const DeviceSound* saved = m_list.find(*m_device);
    if (!saved)
    {
        rememberLive(); // a new device keeps the sound it was first heard with
        return;
    }
    const DeviceSound sound = *saved;
    m_applying = true;
    if (applyEq)
    {
        applyEq(sound);
    }
    if (setHeadphoneProfileId && (!headphoneProfileId || headphoneProfileId() != sound.headphoneProfile))
    {
        setHeadphoneProfileId(sound.headphoneProfile);
    }
    m_applying = false;
}

void DeviceSoundController::rememberLive()
{
    if (!m_started || m_applying || !m_list.enabled || !m_device)
    {
        return;
    }
    const DeviceSound* saved = m_list.find(*m_device);
    DeviceSound sound = saved ? *saved : DeviceSound();
    if (readEq)
    {
        readEq(sound);
    }
    if (headphoneProfileId)
    {
        sound.headphoneProfile = headphoneProfileId();
    }
    if (m_list.remember(*m_device, sound))
    {
        updateCurrentRow();
        saveSoon();
    }
}

void DeviceSoundController::eqChanged()
{
    rememberLive();
}

void DeviceSoundController::headphoneProfileChanged()
{
    rememberLive();
}

void DeviceSoundController::setEnabled(bool enabled)
{
    if (m_list.enabled == enabled)
    {
        return;
    }
    m_list.enabled = enabled;
    if (m_switch)
    {
        const QSignalBlocker blocker(m_switch);
        m_switch->setChecked(enabled);
    }
    rememberLive(); // turning it on never changes what's playing: this device gets the current sound
    saveSoon();
    updateCurrentRow();
    rebuildList();
    emit enabledChanged(enabled);
}

void DeviceSoundController::forget(const QString& key)
{
    if (m_device && m_device->key() == key)
    {
        return; // it would be remembered again at once
    }
    if (m_list.forget(key))
    {
        saveSoon();
        rebuildList();
    }
}

void DeviceSoundController::saveSoon()
{
    m_saveTimer->start();
}

void DeviceSoundController::saveNow()
{
    m_saveTimer->stop();
    QSettings settings = AppSettings();
    m_list.save(settings);
}

QString DeviceSoundController::summary(const OutputDevice& device, const DeviceSound* sound) const
{
    QStringList parts;
    if (!device.name.isEmpty())
    {
        parts << OutputKindName(device.kind);
    }
    if (sound)
    {
        parts << (sound->eqEnabled ? tr("EQ on") : tr("EQ off"));
        if (sound->eqPostGain != 0)
        {
            parts << tr("Post-gain %1 dB").arg((sound->eqPostGain > 0 ? "+" : "") + QString::number(sound->eqPostGain / 10.0, 'f', 1));
        }
        if (!sound->headphoneProfile.isEmpty())
        {
            const QString name = headphoneProfileName ? headphoneProfileName(sound->headphoneProfile) : QString();
            parts << (name.isEmpty() ? tr("Headphone correction on") : name);
        }
    }
    return parts.join(QStringLiteral(" · "));
}

void DeviceSoundController::updateCurrentRow()
{
    if (!m_currentName)
    {
        return;
    }
    if (!m_device)
    {
        m_currentName->setText(tr("No output device found"));
        m_currentSummary->hide();
        return;
    }
    m_currentName->setText(tr("Playing through: %1").arg(OutputDeviceName(*m_device)));
    const QString details = summary(*m_device, m_list.enabled ? m_list.find(*m_device) : nullptr);
    m_currentSummary->setText(details);
    m_currentSummary->setVisible(!details.isEmpty());
}

void DeviceSoundController::rebuildList()
{
    if (!m_card.rows)
    {
        return;
    }
    for (QWidget* row : m_rows)
    {
        // Later, not now: the click on one of these rows' own buttons may have brought us here.
        for (QWidget* widget : {qobject_cast<QWidget*>(row->property("divider").value<QObject*>()), row})
        {
            if (widget)
            {
                widget->hide();
                m_card.rows->removeWidget(widget);
                widget->deleteLater();
            }
        }
    }
    m_rows.clear();
    if (!m_list.enabled)
    {
        return;
    }
    for (const RememberedDevice& entry : m_list.devices())
    {
        if (m_device && entry.device == *m_device)
        {
            continue;
        }
        const QString name = OutputDeviceName(entry.device);
        auto* button = new QPushButton(tr("Forget"));
        button->setObjectName("LinkButton");
        button->setCursor(Qt::PointingHandCursor);
        button->setAccessibleName(tr("Forget %1").arg(name));
        const QString key = entry.device.key();
        connect(button, &QPushButton::clicked, this, [this, key]() { forget(key); });
        QLabel* nameLabel = nullptr;
        QLabel* details = nullptr;
        QWidget* row = MakeDeviceRow(name, button, &nameLabel, &details);
        details->setText(summary(entry.device, &entry.sound));
        AddSettingsRow(m_card, row);
        m_rows << row;
    }
}

}
