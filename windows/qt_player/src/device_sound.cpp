#include "dusktune/device_sound.hpp"
#include "dusktune/translations.hpp"

#include <QRegularExpression>
#include <QSettings>
#include <QStringList>

#include <algorithm>

namespace dusktune {

namespace {

// Saved in the settings file: never rename these.
QString KindTag(OutputKind kind)
{
    switch (kind)
    {
        case OutputKind::Speaker:    return QStringLiteral("speaker");
        case OutputKind::Headphones: return QStringLiteral("headphones");
        case OutputKind::Bluetooth:  return QStringLiteral("bt");
        case OutputKind::Usb:        return QStringLiteral("usb");
        case OutputKind::Display:    return QStringLiteral("display");
        case OutputKind::Other:      break;
    }
    return QStringLiteral("other");
}

OutputKind KindFromTag(const QString& tag)
{
    for (OutputKind kind : {OutputKind::Speaker, OutputKind::Headphones, OutputKind::Bluetooth, OutputKind::Usb, OutputKind::Display})
    {
        if (tag == KindTag(kind))
        {
            return kind;
        }
    }
    return OutputKind::Other;
}

}

QString OutputDevice::key() const
{
    return KindTag(kind) + ':' + name;
}

QString OutputKindName(OutputKind kind)
{
    switch (kind)
    {
        case OutputKind::Speaker:    return Tr("Speakers");
        case OutputKind::Headphones: return Tr("Headphones");
        case OutputKind::Bluetooth:  return Tr("Bluetooth");
        case OutputKind::Usb:        return Tr("USB audio");
        case OutputKind::Display:    return Tr("Screen or TV");
        case OutputKind::Other:      break;
    }
    return Tr("Other output");
}

QString OutputDeviceName(const OutputDevice& device)
{
    return device.name.isEmpty() ? OutputKindName(device.kind) : device.name;
}

OutputKind ClassifyOutput(int formFactor, const QString& bus)
{
    if (bus.startsWith(QLatin1String("BTH"), Qt::CaseInsensitive))
    {
        return OutputKind::Bluetooth;
    }
    // The shape before the bus: many motherboards' own headphone jacks are USB inside.
    switch (formFactor)
    {
        case 1: return OutputKind::Speaker;
        case 3:                              // headphones
        case 5:                              // headset
        case 6: return OutputKind::Headphones; // handset
        case 9: return OutputKind::Display;  // HDMI, DisplayPort
        default: break;
    }
    return bus.compare(QLatin1String("USB"), Qt::CaseInsensitive) == 0 ? OutputKind::Usb : OutputKind::Other;
}

QString CleanOutputName(const QString& friendlyName)
{
    static const QRegularExpression number(QStringLiteral("\\(\\d+- "));
    QString name = friendlyName.trimmed();
    return name.replace(number, QStringLiteral("("));
}

const DeviceSound* DeviceSoundList::find(const OutputDevice& device) const
{
    for (const RememberedDevice& entry : m_devices)
    {
        if (entry.device == device)
        {
            return &entry.sound;
        }
    }
    return nullptr;
}

bool DeviceSoundList::remember(const OutputDevice& device, const DeviceSound& sound)
{
    for (RememberedDevice& entry : m_devices)
    {
        if (entry.device == device)
        {
            if (entry.sound == sound)
            {
                return false;
            }
            entry.sound = sound;
            return true;
        }
    }
    m_devices.append({device, sound});
    return true;
}

bool DeviceSoundList::forget(const QString& key)
{
    const auto end = std::remove_if(m_devices.begin(), m_devices.end(),
                                    [&key](const RememberedDevice& entry) { return entry.device.key() == key; });
    const bool found = end != m_devices.end();
    m_devices.erase(end, m_devices.end());
    return found;
}

void DeviceSoundList::load(QSettings& settings)
{
    enabled = settings.value("deviceSoundEnabled", false).toBool();
    m_devices.clear();
    const int count = settings.beginReadArray("deviceSounds");
    for (int i = 0; i < count; ++i)
    {
        settings.setArrayIndex(i);
        OutputDevice device;
        device.kind = KindFromTag(settings.value("kind").toString());
        device.name = settings.value("name").toString();
        DeviceSound sound;
        sound.eqEnabled = settings.value("eqEnabled", false).toBool();
        for (const QString& band : settings.value("eqBands").toStringList())
        {
            sound.eqBands << qBound(-150, band.toInt(), 150);
        }
        sound.eqPostGain = qBound(-150, settings.value("eqPostGain", 0).toInt(), 150);
        sound.headphoneProfile = settings.value("headphoneProfile").toString();
        remember(device, sound);
    }
    settings.endArray();
}

void DeviceSoundList::save(QSettings& settings) const
{
    settings.setValue("deviceSoundEnabled", enabled);
    settings.remove("deviceSounds"); // or forgotten devices would linger past the new end
    settings.beginWriteArray("deviceSounds", m_devices.size());
    for (int i = 0; i < m_devices.size(); ++i)
    {
        const RememberedDevice& entry = m_devices[i];
        settings.setArrayIndex(i);
        settings.setValue("kind", KindTag(entry.device.kind));
        settings.setValue("name", entry.device.name);
        settings.setValue("eqEnabled", entry.sound.eqEnabled);
        QStringList bands;
        for (int band : entry.sound.eqBands)
        {
            bands << QString::number(band);
        }
        settings.setValue("eqBands", bands);
        settings.setValue("eqPostGain", entry.sound.eqPostGain);
        settings.setValue("headphoneProfile", entry.sound.headphoneProfile);
    }
    settings.endArray();
}

}
