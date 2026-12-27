#pragma once

#include "dusktune/audio_edit.hpp"

#include "miniaudio.h"

#include <atomic>
#include <memory>

namespace dusktune {

// Plays an edit straight from the decoded song, on its own output: the player's effects aren't part of the file.
// UI thread only; poll position() and isPlaying() from a timer. Positions are frames of the edited song.
class EditPreview
{
public:
    explicit EditPreview(std::shared_ptr<EditSource> source);
    ~EditPreview();

    EditPreview(const EditPreview&) = delete;
    EditPreview& operator=(const EditPreview&) = delete;

    bool play(const AudioEdit& edit, qint64 from); // false: no sound output
    void stop();
    void seek(qint64 position); // moves the playhead; carries on if it was playing
    bool isPlaying();           // false once the end was reached
    qint64 position() const;    // what's being heard now
    void setGainDb(float db);   // of the edit; heard at once
    void setVolume(float linear); // the listener's own

private:
    static void OnData(ma_device* device, void* output, const void* input, ma_uint32 frameCount);
    void fill(qint16* out, qint64 frames);

    std::shared_ptr<EditSource> m_source;
    ma_device m_device{};
    bool m_deviceReady = false;
    bool m_playing = false;
    AudioEdit m_edit; // read by the audio thread; only changed while the device is stopped
    qint64 m_startedAt = 0;
    qint64 m_latency = 0;
    std::atomic<qint64> m_cursor{0}; // the next frame to hand out
    std::atomic<bool> m_ended{false};
    std::atomic<float> m_gain{1.0f};
    std::atomic<float> m_volume{1.0f};
};

}
