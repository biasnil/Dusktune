#include "dusktune/karaoke.hpp"

#include <algorithm>
#include <cmath>

namespace dusktune {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kKeepBelowHz = 150.0;
constexpr double kKeepAboveHz = 7000.0;
constexpr int kBlock = 512; // frames shifted at a time

constexpr float kHeard = 1e-4f;       // quieter than this says nothing about the song
constexpr float kSideShare = 0.003f;  // sides this far under the middle mean a mono song
constexpr double kMonoSeconds = 10.0; // a stereo song mono for this long counts as mono; a dry solo voice is shorter
constexpr double kNewSongSeconds = 1.0;      // for this long after a crossfade or gapless change...
constexpr double kNewSongMonoSeconds = 0.05; // ...this much mono is enough
constexpr double kOwnKeySeconds = 1.5; // the shifter stays on this long after the key is back at 0

}

void KaraokeStage::Filter::set(double sampleRate, double hz, bool high)
{
    const double w0 = 2.0 * kPi * hz / sampleRate;
    const double alpha = std::sin(w0) / (2.0 * 0.7071);
    const double cosW0 = std::cos(w0);
    const double a0 = 1.0 + alpha;
    const double edge = (high ? 1.0 + cosW0 : 1.0 - cosW0) / 2.0;
    b0 = edge / a0;
    b1 = (high ? -(1.0 + cosW0) : 1.0 - cosW0) / a0;
    b2 = b0;
    a1 = -2.0 * cosW0 / a0;
    a2 = (1.0 - alpha) / a0;
    clear();
}

double KaraokeStage::Filter::run(double x)
{
    const double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
}

// Declared in audio_effects.hpp.
KaraokeStage& EffectsChain::karaoke()
{
    return static_cast<KaraokeStage&>(*m_stages[Karaoke]);
}

void KaraokeStage::setVocalRemoval(float amount)
{
    m_vocalSetting.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_relaxed);
}

void KaraokeStage::setKey(int semitones)
{
    m_keySetting.store(std::clamp(semitones, -kMaxKey, kMaxKey), std::memory_order_relaxed);
}

void KaraokeStage::songChanged()
{
    m_songChanged.store(true, std::memory_order_relaxed);
}

void KaraokeStage::configure(int sampleRate, int channels)
{
    m_sampleRate = std::max(8000, sampleRate);
    m_channels = channels;

    // With more than two speakers the voice comes out of the centre and surrounds too.
    // Windows' speaker order: FL FR FC LFE, then the pairs.
    m_groupCount = 0;
    auto add = [this](int left, int right) {
        Group& group = m_groups[m_groupCount++];
        group.left = left;
        group.right = right;
        group.low.set(m_sampleRate, kKeepBelowHz, false);
        group.high.set(m_sampleRate, std::min(kKeepAboveHz, m_sampleRate * 0.45), true);
    };
    if (channels >= 2)
    {
        add(0, 1);
    }
    if (channels == 3 || channels >= 5)
    {
        add(2, 2);
    }
    if (channels == 7)
    {
        add(4, 4); // back centre
    }
    switch (channels)
    {
    case 4: add(2, 3); break;
    case 5: add(3, 4); break;
    case 6: add(4, 5); break;
    case 7: add(5, 6); break;
    case 8: add(4, 5); add(6, 7); break;
    default: break;
    }

    m_amount = 0.0;
    m_amountGlide = 1.0 - std::exp(-1.0 / (0.015 * m_sampleRate));
    m_stereo = false;
    m_removing = false;
    m_undecided = true;
    m_sameFrames = 0;
    m_newSongFrames = 0;

    m_shifter.configure(m_sampleRate, channels);
    m_shifted.assign(static_cast<size_t>(kBlock) * channels, 0.0f);
    m_shifting = false;
    m_mix = 0.0f;
    m_mixStep = 1.0f / (0.03f * m_sampleRate);
    m_last.assign(channels, 0.0f);
    m_tail.assign(channels, 0.0f);
    m_tailLevel = 0.0f;
    m_tailFade = static_cast<float>(std::exp(-1.0 / (0.002 * m_sampleRate)));
}

bool KaraokeStage::isActive() const
{
    return m_vocalSetting.load(std::memory_order_relaxed) > 0.0f || m_keySetting.load(std::memory_order_relaxed) != 0
        || m_amount > 0.0 || m_shifting || m_tailLevel > 0.0f;
}

void KaraokeStage::reset()
{
    for (Group& group : m_groups)
    {
        group.low.clear();
        group.high.clear();
    }
    m_undecided = true;
    m_sameFrames = 0;
    m_newSongFrames = 0;
    if (!m_shifting)
    {
        return;
    }
    // What the shifter still held is dropped, so fade the last sample out instead of clicking.
    if (m_mix > 0.0f)
    {
        m_tail = m_last;
        m_tailLevel = 1.0f;
    }
    m_shifter.clear();
    if (m_keySetting.load(std::memory_order_relaxed) == 0)
    {
        m_shifting = false;
        m_mix = 0.0f;
    }
    else
    {
        m_mix = 1.0f; // the new sound must not start in the old key
        m_waitFrames = 0;
    }
}

void KaraokeStage::listenForStereo(const float* frames, int frameCount)
{
    float middle = 0.0f;
    float side = 0.0f;
    for (int n = 0; n < frameCount; ++n)
    {
        const float left = frames[n * m_channels];
        const float right = frames[n * m_channels + 1];
        middle = std::max(middle, std::abs(left + right));
        side = std::max(side, std::abs(left - right));
    }
    if (std::max(middle, side) < kHeard)
    {
        return;
    }
    if (side > middle * kSideShare)
    {
        m_stereo = true;
        m_sameFrames = 0;
    }
    else if (m_undecided)
    {
        m_stereo = false;
    }
    else if (m_stereo)
    {
        m_sameFrames += frameCount;
        m_stereo = m_sameFrames < (m_newSongFrames > 0 ? kNewSongMonoSeconds : kMonoSeconds) * m_sampleRate;
    }
    m_newSongFrames = std::max(0, m_newSongFrames - frameCount);
    if (m_undecided)
    {
        // The first sound after a cut: no glide, or the voice would be heard for a moment.
        m_undecided = false;
        m_amount = m_stereo ? m_vocalSetting.load(std::memory_order_relaxed) : 0.0;
    }
}

void KaraokeStage::removeVocals(float* frames, int frameCount)
{
    if (m_songChanged.exchange(false, std::memory_order_relaxed))
    {
        m_newSongFrames = static_cast<int>(kNewSongSeconds * m_sampleRate);
        m_sameFrames = 0;
    }
    if (!m_removing)
    {
        // Just switched on, maybe mid-song: fade in from nothing.
        m_removing = true;
        m_stereo = false;
        m_undecided = false;
        m_newSongFrames = 0;
        for (Group& group : m_groups)
        {
            group.low.clear();
            group.high.clear();
        }
    }
    listenForStereo(frames, frameCount);
    const double target = m_stereo ? m_vocalSetting.load(std::memory_order_relaxed) : 0.0;
    double amount = m_amount;
    for (int g = 0; g < m_groupCount; ++g)
    {
        Group& group = m_groups[g];
        amount = m_amount;
        for (int n = 0; n < frameCount; ++n)
        {
            float& left = frames[n * m_channels + group.left];
            float& right = frames[n * m_channels + group.right];
            // The tiny offset keeps the filters out of denormals in silence.
            const double middle = (static_cast<double>(left) + right) * 0.5;
            // An inf or NaN from a float file would stay in the filters for good.
            const double fed = std::isfinite(middle) ? middle + 1e-20 : 0.0;
            const double voice = middle - group.low.run(fed) - group.high.run(fed);
            amount += (target - amount) * m_amountGlide;
            const float cut = static_cast<float>(amount * voice);
            left -= cut;
            if (group.right != group.left)
            {
                right -= cut;
            }
        }
    }
    m_amount = std::abs(target - amount) < 1e-4 ? target : amount;
    m_removing = m_amount > 0.0 || m_vocalSetting.load(std::memory_order_relaxed) > 0.0f;
}

void KaraokeStage::changeKey(float* frames, int frameCount)
{
    const int key = m_keySetting.load(std::memory_order_relaxed);
    m_shifter.setSemitones(static_cast<float>(key));
    if (!m_shifting)
    {
        if (key == 0)
        {
            return;
        }
        m_shifting = true;
        m_shifter.clear();
        m_mix = 0.0f;
        m_waitFrames = m_shifter.latency(static_cast<float>(key));
    }
    m_ownKeyFrames = key == 0 ? m_ownKeyFrames + frameCount : 0;
    const bool leaving = m_ownKeyFrames > kOwnKeySeconds * m_sampleRate;

    m_shifter.process(frames, m_shifted.data(), frameCount);
    for (int n = 0; n < frameCount; ++n)
    {
        if (m_waitFrames > 0)
        {
            --m_waitFrames;
        }
        else
        {
            m_mix = std::clamp(m_mix + (leaving ? -m_mixStep : m_mixStep), 0.0f, 1.0f);
        }
        const float share = m_mix * m_mix * (3.0f - 2.0f * m_mix);
        for (int c = 0; c < m_channels; ++c)
        {
            float& sample = frames[n * m_channels + c];
            sample += (m_shifted[static_cast<size_t>(n) * m_channels + c] - sample) * share;
        }
    }
    if (leaving && m_mix <= 0.0f)
    {
        m_shifting = false;
    }
}

void KaraokeStage::process(float* frames, int frameCount, int channels)
{
    if (channels != m_channels)
    {
        return;
    }
    const bool vocals = m_groupCount > 0 && (m_vocalSetting.load(std::memory_order_relaxed) > 0.0f || m_amount > 0.0);
    if (vocals)
    {
        removeVocals(frames, frameCount);
    }
    for (int done = 0; done < frameCount; done += kBlock)
    {
        changeKey(frames + static_cast<size_t>(done) * channels, std::min(kBlock, frameCount - done));
    }

    for (int n = 0; n < frameCount && m_tailLevel > 0.0f; ++n)
    {
        m_tailLevel = m_tailLevel < 1e-4f ? 0.0f : m_tailLevel * m_tailFade;
        for (int c = 0; c < channels; ++c)
        {
            frames[n * channels + c] += m_tail[c] * m_tailLevel;
        }
    }
    if (frameCount > 0)
    {
        std::copy_n(frames + static_cast<size_t>(frameCount - 1) * channels, channels, m_last.begin());
    }
}

}
