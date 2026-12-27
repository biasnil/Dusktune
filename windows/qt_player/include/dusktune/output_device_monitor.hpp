#pragma once

#include "dusktune/device_sound.hpp"

#include <QObject>

#include <optional>

namespace dusktune {

// The default device, the same one miniaudio follows. Elsewhere than Windows it never knows a device.
// UI thread only.
class OutputDeviceMonitor : public QObject
{
    Q_OBJECT

public:
    explicit OutputDeviceMonitor(QObject* parent = nullptr);
    ~OutputDeviceMonitor() override;

    // Empty when nothing is connected, or it can't be told.
    const std::optional<OutputDevice>& device() const { return m_device; }

    void refresh(); // asks Windows now, rather than when its notification arrives

signals:
    void changed();
    void refreshed(); // after every look, changed or not

private:
    struct Native;
    Native* m_native = nullptr;
    std::optional<OutputDevice> m_device;
};

}
