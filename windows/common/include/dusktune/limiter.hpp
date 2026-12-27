#pragma once

#include "dusktune/audio_effects.hpp"

namespace dusktune {

// Turns all channels down together when a peak would go over kCeiling, then smoothly back up.
// Adds no delay; sound under the ceiling passes bit for bit.
class Limiter : public AudioStage
{
public:
    static constexpr double kCeiling = 0.966; // -0.3 dBFS, so the DAC's own filters don't clip
    static constexpr double kReleaseMs = 120.0;
    // Held for one to two of these before rising. Half a cycle at 20 Hz: any shorter and the gain wobbles
    // between the peaks of a bass note, heard as distortion.
    static constexpr double kHoldMs = 25.0;

    void setEnabled(bool on) { m_enabled.store(on, std::memory_order_relaxed); }
    bool isEnabled() const { return m_enabled.load(std::memory_order_relaxed); }

    void configure(int sampleRate, int channels) override;
    // Still runs just after being switched off, to ease the gain back up without a click.
    bool isActive() const override { return isEnabled() || m_gain < 1.0; }
    void process(float* frames, int frameCount, int channels) override;
    void reset() override;

private:
    std::atomic<bool> m_enabled{true};
    double m_gain = 1.0;
    double m_release = 1.0;
    // The loudest sample of the current hold period and of the one before it.
    double m_peak = 0.0;
    double m_lastPeak = 0.0;
    int m_holdFrames = 1;
    int m_holdLeft = 1;
};

}
