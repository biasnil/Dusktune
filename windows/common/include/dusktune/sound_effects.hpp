#pragma once

#include "dusktune/audio_effects.hpp"

#include <atomic>
#include <memory>

namespace dusktune {

// Setters are for the UI thread. Changes fade in over a few hundredths of a second;
// a stage whose settings do nothing goes inactive after fading out.

// A low and a high shelf on every channel.
class ToneStage : public AudioStage
{
public:
    static constexpr float kMaxBassBoostDb = 12.0f;

    ToneStage();
    ~ToneStage() override;

    void setBassBoost(float db); // 0 = off
    void setLoudness(bool enabled);
    // The volume slider, 0..1: the chain only sees audio after the volume, so it can't tell by itself.
    void setListeningVolume(float volume);

    void configure(int sampleRate, int channels) override;
    bool isActive() const override;
    void process(float* frames, int frameCount, int channels) override;
    void reset() override;

private:
    struct Dsp;
    bool isNeutral() const;

    std::atomic<float> m_bassBoostDb{0.0f};
    std::atomic<bool> m_loudness{false};
    std::atomic<float> m_volume{1.0f};
    std::unique_ptr<Dsp> m_dsp;
};

enum class SurroundPreset { Off, Room, Hall, Stadium };
enum class ReverbPreset { Off, SmallRoom, LargeRoom, Hall, Plate };

// Width, surround and reverb, in that order, on the first two channels. Surround is a headphone virtualizer:
// delayed, head-shadowed crossfeed, early reflections, then a Freeverb tail (Jezar at Dreampoint, public domain).
class SpatialStage : public AudioStage
{
public:
    SpatialStage();
    ~SpatialStage() override;

    void setWidth(float width);                                // 0 = mono, 1 = unchanged, 2 = twice as wide
    void setSurround(SurroundPreset preset, float amount);     // amount 0..1
    void setReverb(ReverbPreset preset, float mix);            // mix 0..1

    void configure(int sampleRate, int channels) override;
    bool isActive() const override;
    void process(float* frames, int frameCount, int channels) override;
    void reset() override;

private:
    struct Dsp;
    bool isNeutral() const;

    std::atomic<float> m_width{1.0f};
    std::atomic<SurroundPreset> m_surround{SurroundPreset::Off};
    std::atomic<float> m_surroundAmount{0.5f};
    std::atomic<ReverbPreset> m_reverb{ReverbPreset::Off};
    std::atomic<float> m_reverbMix{0.3f};
    std::unique_ptr<Dsp> m_dsp;
};

// Mono, then balance, on the first two channels. Balance only turns the other side down, so it can't clip.
class ChannelStage : public AudioStage
{
public:
    ChannelStage();
    ~ChannelStage() override;

    void setMono(bool mono);
    void setBalance(float balance); // -1 = left only, 0 = centre, 1 = right only

    void configure(int sampleRate, int channels) override;
    bool isActive() const override;
    void process(float* frames, int frameCount, int channels) override;
    void reset() override;

private:
    struct Dsp;
    bool isNeutral() const;

    std::atomic<bool> m_mono{false};
    std::atomic<float> m_balance{0.0f};
    std::unique_ptr<Dsp> m_dsp;
};

}
