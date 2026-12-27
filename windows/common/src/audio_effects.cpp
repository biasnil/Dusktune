#include "dusktune/audio_effects.hpp"
#include "dusktune/limiter.hpp"
#include "dusktune/sound_effects.hpp"
#include "dusktune/headphone_correction.hpp"
#include "dusktune/karaoke.hpp"

namespace dusktune {

EffectsChain::EffectsChain()
{
    m_stages[Headphones] = std::make_unique<HeadphoneCorrectionStage>();

    m_stages[Tone] = std::make_unique<ToneStage>();
    m_stages[Spatial] = std::make_unique<SpatialStage>();
    m_stages[Channels] = std::make_unique<ChannelStage>();

    m_stages[Karaoke] = std::make_unique<KaraokeStage>();

    m_stages[Limit] = std::make_unique<Limiter>();
}

void EffectsChain::configure(int sampleRate, int channels)
{
    for (auto& stage : m_stages)
    {
        if (stage)
        {
            stage->configure(sampleRate, channels);
        }
    }
}

void EffectsChain::process(float* frames, int frameCount, int channels)
{
    const bool reset = m_reset.exchange(false, std::memory_order_acquire);
    for (auto& stage : m_stages)
    {
        if (!stage)
        {
            continue;
        }
        if (reset)
        {
            stage->reset();
        }
        if (stage->isActive())
        {
            stage->process(frames, frameCount, channels);
        }
    }
}

}
