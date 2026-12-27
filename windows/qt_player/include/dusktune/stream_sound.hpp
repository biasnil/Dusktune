#pragma once

#include <QObject>
#include <QString>

#include "miniaudio.h"

#include <atomic>
#include <memory>

namespace dusktune {

// Plays a piece of a sound from the web on an output of its own. UI thread only; poll it from a timer.
// Not a QMediaPlayer: making the first one can freeze the window for over a second.
class StreamSound : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;
    ~StreamSound() override;

    void open(const QString& address, double startSeconds); // connects on a thread; then ready() or failed()
    bool play();                                            // false: no sound output
    void close();
    double playedSeconds() const; // since the start; stands still while the network is slow
    bool hasEnded() const { return m_ended.load(); }
    void setVolume(float linear);

signals:
    void ready();
    void failed();

private:
    static void OnData(ma_device* device, void* output, const void* input, ma_uint32 frameCount);

    std::shared_ptr<ma_data_source> m_source;
    std::shared_ptr<std::atomic<bool>> m_cancelled;
    ma_device m_device{};
    bool m_deviceReady = false;
    float m_volume = 1.0f;
    ma_uint32 m_sampleRate = 44100;
    std::atomic<ma_uint64> m_played{0}; // frames
    std::atomic<bool> m_ended{false};
};

}
