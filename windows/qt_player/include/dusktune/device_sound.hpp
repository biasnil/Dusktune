#pragma once

#include <QString>
#include <QVector>

class QSettings;

namespace dusktune {

// Named in the list, and part of a device's key.
enum class OutputKind { Speaker, Headphones, Bluetooth, Usb, Display, Other };

struct OutputDevice
{
    OutputKind kind = OutputKind::Other;
    QString name; // as Windows shows it: "Headphones (HyperX Cloud III)"

    // Built from the name: Windows' own endpoint id changes with the USB port or a driver update.
    QString key() const;
};

inline bool operator==(const OutputDevice& a, const OutputDevice& b) { return a.kind == b.kind && a.name == b.name; }
inline bool operator!=(const OutputDevice& a, const OutputDevice& b) { return !(a == b); }

QString OutputKindName(OutputKind kind);
QString OutputDeviceName(const OutputDevice& device); // its name, or its kind if it has none

// `formFactor` is Windows' EndpointFormFactor, `bus` the driver's enumerator ("USB", "BTHENUM", "HDAUDIO").
OutputKind ClassifyOutput(int formFactor, const QString& bus);
// Without the number Windows adds on another USB port: "Speakers (2- USB Audio)" is "Speakers (USB Audio)".
QString CleanOutputName(const QString& friendlyName);

struct DeviceSound
{
    bool eqEnabled = false;
    QVector<int> eqBands; // tenths of a dB, the sliders' own unit, so nothing is lost to rounding
    int eqPostGain = 0;   // tenths of a dB
    QString headphoneProfile; // empty = no headphone correction
};

inline bool operator==(const DeviceSound& a, const DeviceSound& b)
{
    return a.eqEnabled == b.eqEnabled && a.eqBands == b.eqBands && a.eqPostGain == b.eqPostGain
        && a.headphoneProfile == b.headphoneProfile;
}

struct RememberedDevice
{
    OutputDevice device;
    DeviceSound sound;
};

// In the order they were first used.
class DeviceSoundList
{
public:
    bool enabled = false;

    const QVector<RememberedDevice>& devices() const { return m_devices; }
    const DeviceSound* find(const OutputDevice& device) const;
    bool remember(const OutputDevice& device, const DeviceSound& sound); // false if that's what it already had
    bool forget(const QString& key);

    void load(QSettings& settings);
    void save(QSettings& settings) const;

private:
    QVector<RememberedDevice> m_devices;
};

}
