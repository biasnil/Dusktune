#pragma once

#include <array>
#include <atomic>
#include <memory>

namespace dusktune {

class Limiter;

// One step of the effects chain. process() runs on the audio thread: no locks, no allocation, no Qt.
// Settings come from the UI thread through atomics, picked up at the next buffer.
class AudioStage
{
public:
    virtual ~AudioStage() = default;
    virtual void configure(int sampleRate, int channels) = 0; // before any audio; allocate here
    virtual bool isActive() const = 0;                        // false = skipped, sound untouched
    virtual void process(float* frames, int frameCount, int channels) = 0; // interleaved, in place
    virtual void reset() {} // a seek or a new song: forget the old sound (audio thread)
};

// Everything between the mixed output (after EQ, crossfade and volume) and the sound card, in this order.
class EffectsChain
{
public:
    enum Slot
    {
        Headphones,
        Tone,     // bass boost, loudness
        Karaoke,
        Spatial,  // stereo width, 3D surround, reverb
        Channels, // mono, balance
        Limit,
        SlotCount
    };

    EffectsChain();

    void configure(int sampleRate, int channels);
    void process(float* frames, int frameCount, int channels); // audio thread
    void requestReset() { m_reset.store(true, std::memory_order_release); }

    class HeadphoneCorrectionStage& headphones(); // in headphone_correction.hpp

    class ToneStage& tone(); // in sound_effects.hpp
    class SpatialStage& spatial();
    class ChannelStage& channels();

    class KaraokeStage& karaoke();

    Limiter& limiter();

private:
    std::array<std::unique_ptr<AudioStage>, SlotCount> m_stages; // null = nothing in that slot
    std::atomic<bool> m_reset{false};
};

}
