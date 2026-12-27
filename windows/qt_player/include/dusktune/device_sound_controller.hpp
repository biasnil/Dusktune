#pragma once

#include "dusktune/device_sound.hpp"
#include "dusktune/widgets/settings_card.hpp"

#include <QObject>
#include <QVector>

#include <functional>
#include <optional>

class QAbstractButton;
class QTimer;

namespace dusktune {

// "A separate EQ for each device": keeps the playing device's entry in step with the live EQ and
// headphone correction, and swaps in another device's when the music moves there.
class DeviceSoundController : public QObject
{
    Q_OBJECT

public:
    explicit DeviceSoundController(QObject* parent = nullptr);
    ~DeviceSoundController() override;

    // readEq leaves alone what it can't tell (no equalizer).
    std::function<void(DeviceSound&)> readEq;
    std::function<void(const DeviceSound&)> applyEq;

    // "" = none. setHeadphoneProfileId must take effect before it returns; an unknown id should turn correction off.
    std::function<QString()> headphoneProfileId;
    std::function<void(const QString&)> setHeadphoneProfileId;
    std::function<QString(const QString&)> headphoneProfileName; // optional: the id as the user knows it

    void addCard(QVBoxLayout* page);

    // Call once the saved EQ and headphone correction are live.
    // If the music now goes to another device than last time, that device's sound is applied.
    void start(const std::optional<OutputDevice>& device);

    void setDevice(const std::optional<OutputDevice>& device); // the music moved (or nothing is connected)
    void eqChanged();
    void headphoneProfileChanged(); // call after every change of the headphone correction, whoever made it

    bool isEnabled() const { return m_list.enabled; }
    const DeviceSoundList& list() const { return m_list; }
    void setEnabled(bool enabled);
    void forget(const QString& key);

signals:
    void enabledChanged(bool enabled);

private:
    void rememberLive();
    void applyRemembered();
    void saveSoon();
    void saveNow();
    QString summary(const OutputDevice& device, const DeviceSound* sound) const;
    void updateCurrentRow();
    void rebuildList();

    DeviceSoundList m_list;
    std::optional<OutputDevice> m_device;
    bool m_started = false;
    bool m_applying = false; // the live sound is being switched: half of it is still the old device's
    QTimer* m_saveTimer;

    SettingsCard m_card;
    QAbstractButton* m_switch = nullptr;
    QLabel* m_currentName = nullptr;
    QLabel* m_currentSummary = nullptr;
    QVector<QWidget*> m_rows; // the other devices
};

}
