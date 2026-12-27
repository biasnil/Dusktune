#include "dusktune/limiter.hpp"

#include <algorithm>
#include <cmath>

namespace dusktune {

Limiter& EffectsChain::limiter()
{
    return static_cast<Limiter&>(*m_stages[Limit]);
}

void Limiter::configure(int sampleRate, int /*channels*/)
{
    m_release = 1.0 - std::exp(-1000.0 / (kReleaseMs * sampleRate));
    m_holdFrames = std::max(1, static_cast<int>(kHoldMs * sampleRate / 1000.0));
    reset();
}

void Limiter::reset()
{
    m_gain = 1.0;
    m_peak = 0.0;
    m_lastPeak = 0.0;
    m_holdLeft = m_holdFrames;
}

void Limiter::process(float* frames, int frameCount, int channels)
{
    const bool on = isEnabled();
    if (!on)
    {
        m_peak = 0.0;
        m_lastPeak = 0.0;
    }
    for (int i = 0; i < frameCount; ++i, frames += channels)
    {
        if (on)
        {
            double peak = 0.0;
            for (int c = 0; c < channels; ++c)
            {
                if (!std::isfinite(frames[c]))
                {
                    frames[c] = 0.0f; // a broken sample: no gain could bring it under the ceiling
                }
                peak = std::max(peak, std::abs(static_cast<double>(frames[c])));
            }
            m_peak = std::max(m_peak, peak);
        }

        const double loudest = std::max(m_peak, m_lastPeak);
        const double target = loudest > kCeiling ? kCeiling / loudest : 1.0;
        if (target < m_gain)
        {
            m_gain = target;
        }
        else if (m_gain < 1.0)
        {
            m_gain += (target - m_gain) * m_release;
            if (m_gain > 1.0 - 1e-6)
            {
                m_gain = 1.0; // it would never quite get there, and quiet music must pass untouched
            }
        }
        if (m_gain < 1.0)
        {
            for (int c = 0; c < channels; ++c)
            {
                frames[c] = static_cast<float>(frames[c] * m_gain);
            }
        }

        if (--m_holdLeft <= 0)
        {
            m_holdLeft = m_holdFrames;
            m_lastPeak = m_peak;
            m_peak = 0.0;
        }
    }
}

}
