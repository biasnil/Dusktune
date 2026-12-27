#include "dusktune/headphone_correction.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace dusktune {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kFadeSeconds = 0.02;
constexpr int kStatePerFilter = 4;
}

HeadphoneCorrectionStage& EffectsChain::headphones()
{
    return static_cast<HeadphoneCorrectionStage&>(*m_stages[Headphones]);
}

void HeadphoneCorrectionStage::setCorrection(double preampDb, const std::vector<HeadphoneFilter>& filters)
{
    publish(true, preampDb, filters);
}

void HeadphoneCorrectionStage::clearCorrection()
{
    publish(false, 0.0, {});
}

void HeadphoneCorrectionStage::publish(bool on, double preampDb, const std::vector<HeadphoneFilter>& filters)
{
    const std::uint32_t sequence = m_sequence.load(std::memory_order_relaxed);
    m_sequence.store(sequence + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    m_on.store(on, std::memory_order_relaxed);
    m_preampDb.store(preampDb, std::memory_order_relaxed);
    const int count = std::min(static_cast<int>(filters.size()), kMaxFilters);
    m_count.store(count, std::memory_order_relaxed);
    for (int i = 0; i < count; ++i)
    {
        m_filters[i].type.store(static_cast<int>(filters[i].type), std::memory_order_relaxed);
        m_filters[i].frequencyHz.store(filters[i].frequencyHz, std::memory_order_relaxed);
        m_filters[i].gainDb.store(filters[i].gainDb, std::memory_order_relaxed);
        m_filters[i].q.store(filters[i].q, std::memory_order_relaxed);
    }
    m_sequence.store(sequence + 2, std::memory_order_release);
}

void HeadphoneCorrectionStage::configure(int sampleRate, int channels)
{
    m_sampleRate = sampleRate;
    m_channels = channels;
    for (Chain* chain : {&m_current, &m_next})
    {
        chain->on = false;
        chain->state.assign(static_cast<std::size_t>(kMaxFilters) * channels * kStatePerFilter, 0.0);
    }
    m_fadeLength = std::max(1, static_cast<int>(sampleRate * kFadeSeconds));
    m_fadeLeft = 0;
    m_fresh = true;
    m_seen = kNothingSeen;
}

bool HeadphoneCorrectionStage::isActive() const
{
    return m_current.on || m_fadeLeft > 0 || m_sequence.load(std::memory_order_acquire) != m_seen;
}

void HeadphoneCorrectionStage::reset()
{
    if (m_fadeLeft > 0)
    {
        std::swap(m_current, m_next);
        m_fadeLeft = 0;
    }
    m_current.clear();
}

void HeadphoneCorrectionStage::pickUp()
{
    const std::uint32_t before = m_sequence.load(std::memory_order_acquire);
    if (before == m_seen || (before & 1u))
    {
        return;
    }
    m_next.on = m_on.load(std::memory_order_relaxed);
    m_next.preamp = std::pow(10.0, m_preampDb.load(std::memory_order_relaxed) / 20.0);
    m_next.count = 0;
    const int count = m_count.load(std::memory_order_relaxed);
    for (int i = 0; i < count; ++i)
    {
        HeadphoneFilter filter;
        filter.type = static_cast<HeadphoneFilter::Type>(m_filters[i].type.load(std::memory_order_relaxed));
        filter.frequencyHz = m_filters[i].frequencyHz.load(std::memory_order_relaxed);
        filter.gainDb = m_filters[i].gainDb.load(std::memory_order_relaxed);
        filter.q = m_filters[i].q.load(std::memory_order_relaxed);
        // Filters at or above Nyquist can't be built, and are inaudible anyway.
        if (filter.frequencyHz < m_sampleRate / 2.0)
        {
            m_next.filters[m_next.count++] = Design(filter, m_sampleRate);
        }
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (m_sequence.load(std::memory_order_relaxed) != before)
    {
        return; // changed while reading: next buffer
    }

    m_seen = before;
    m_next.clear();
    if (m_fresh)
    {
        std::swap(m_current, m_next);
        m_fresh = false;
    }
    else if (m_current.on || m_next.on)
    {
        m_fadeLeft = m_fadeLength;
    }
}

void HeadphoneCorrectionStage::process(float* frames, int frameCount, int channels)
{
    const int used = std::min(channels, m_channels);
    int frame = 0;
    while (frame < frameCount)
    {
        if (m_fadeLeft == 0)
        {
            pickUp();
        }
        if (m_fadeLeft == 0)
        {
            break;
        }
        for (; frame < frameCount && m_fadeLeft > 0; ++frame, --m_fadeLeft)
        {
            const double old = static_cast<double>(m_fadeLeft) / m_fadeLength;
            float* samples = frames + static_cast<std::ptrdiff_t>(frame) * channels;
            for (int c = 0; c < used; ++c)
            {
                const double x = samples[c];
                samples[c] = static_cast<float>(m_current.run(x, c, m_channels) * old
                                                + m_next.run(x, c, m_channels) * (1.0 - old));
            }
        }
        if (m_fadeLeft == 0)
        {
            std::swap(m_current, m_next);
        }
    }
    if (!m_current.on)
    {
        return;
    }

    bool finite = true;
    for (; frame < frameCount; ++frame)
    {
        float* samples = frames + static_cast<std::ptrdiff_t>(frame) * channels;
        for (int c = 0; c < used; ++c)
        {
            samples[c] = static_cast<float>(m_current.run(samples[c], c, m_channels));
            finite = finite && std::isfinite(samples[c]);
        }
    }
    if (!finite)
    {
        m_current.clear(); // a broken file's NaN would stay in the filters for good
    }
}

double HeadphoneCorrectionStage::Chain::run(double x, int channel, int channelCount)
{
    if (!on)
    {
        return x;
    }
    x *= preamp;
    for (int f = 0; f < count; ++f)
    {
        const Biquad& k = filters[f];
        double* s = &state[static_cast<std::size_t>(f * channelCount + channel) * kStatePerFilter];
        const double y = k.b0 * x + k.b1 * s[0] + k.b2 * s[1] - k.a1 * s[2] - k.a2 * s[3];
        s[1] = s[0];
        s[0] = x;
        s[3] = s[2];
        s[2] = y;
        x = y;
    }
    return x;
}

void HeadphoneCorrectionStage::Chain::clear()
{
    std::fill(state.begin(), state.end(), 0.0);
}

HeadphoneCorrectionStage::Biquad HeadphoneCorrectionStage::Design(const HeadphoneFilter& filter, double sampleRate)
{
    const double a = std::pow(10.0, filter.gainDb / 40.0);
    const double w0 = 2.0 * kPi * filter.frequencyHz / sampleRate;
    const double cosW0 = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * filter.q);
    if (filter.type == HeadphoneFilter::Type::Peaking)
    {
        const double d0 = 1 + alpha / a;
        return {(1 + alpha * a) / d0, -2 * cosW0 / d0, (1 - alpha * a) / d0, -2 * cosW0 / d0, (1 - alpha / a) / d0};
    }

    // A high shelf is the low shelf with cos(w0) and the odd coefficients negated.
    const double sign = filter.type == HeadphoneFilter::Type::LowShelf ? 1.0 : -1.0;
    const double c = sign * cosW0;
    const double s = 2 * std::sqrt(a) * alpha;
    const double d0 = (a + 1) + (a - 1) * c + s;
    return {a * ((a + 1) - (a - 1) * c + s) / d0,
            sign * 2 * a * ((a - 1) - (a + 1) * c) / d0,
            a * ((a + 1) - (a - 1) * c - s) / d0,
            sign * -2 * ((a - 1) + (a + 1) * c) / d0,
            ((a + 1) + (a - 1) * c - s) / d0};
}

}
