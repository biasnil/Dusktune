#include "dusktune/pitch_shifter.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace dusktune {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kOverlap = 8;
constexpr double kWindowSeconds = 0.0525;
constexpr int kTaps = 32;
constexpr int kFractions = 512;

// How much of the spectrum must grow at once to count as a hit (drum or consonant),
// and how much one partial must grow to be part of it.
constexpr float kAttackShare = 0.3f;
constexpr float kAttackGrowth = 1.2f;

float Wrap(double phase)
{
    return static_cast<float>(phase - 2.0 * kPi * std::floor(phase / (2.0 * kPi) + 0.5));
}

double Bessel0(double x)
{
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 40; ++k)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }
    return sum;
}

}

void PitchShifter::configure(int sampleRate, int channels)
{
    m_sampleRate = std::max(8000, sampleRate);
    m_channels = std::max(1, channels);
    m_pairs = (m_channels + 1) / 2;

    // About 50 ms: long enough to tell bass notes apart, short enough for a small delay.
    m_length = static_cast<int>(std::lround(m_sampleRate * kWindowSeconds / kOverlap)) * kOverlap;
    if (m_sampleRate > 100000)
    {
        m_length = std::min(m_length, 8192); // the next FFT size would cost twice as much
    }
    m_size = 256;
    while (m_size < m_length)
    {
        m_size *= 2;
    }
    m_hop = m_length / kOverlap;
    const int ring = m_size * 2;
    m_ringMask = ring - 1;
    m_rateGlide = 1.0 - std::exp(-1.0 / (0.003 * m_sampleRate));
    m_glide = static_cast<float>(1.0 - std::exp(-m_hop / (0.02 * m_sampleRate)));

    m_input.assign(static_cast<size_t>(ring) * m_channels, 0.0f);
    m_stretched.assign(static_cast<size_t>(ring) * m_channels, 0.0f);
    m_window.resize(m_length);
    for (int i = 0; i < m_length; ++i)
    {
        m_window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * kPi * i / m_length));
    }
    m_twiddleRe.resize(m_size);
    m_twiddleIm.resize(m_size);
    for (int i = 0; i < m_size; ++i)
    {
        const double angle = 2.0 * kPi * i / m_size;
        m_twiddleRe[i] = static_cast<float>(std::cos(angle));
        m_twiddleIm[i] = static_cast<float>(-std::sin(angle));
    }
    m_workRe.assign(m_size, 0.0f);
    m_workIm.assign(m_size, 0.0f);
    m_turnedRe.assign(m_size, 0.0f);
    m_turnedIm.assign(m_size, 0.0f);
    m_re.assign(m_pairs, std::vector<float>(m_size, 0.0f));
    m_im = m_re;
    m_lastRe = m_re;
    m_lastIm = m_re;
    const int bins = m_size / 2 + 1;
    m_magnitude.assign(bins, 0.0f);
    m_lastMagnitude.assign(bins, 0.0f);
    m_phase.assign(bins, 0.0f);
    m_newPhase.assign(bins, 0.0f);
    m_inAttack.assign(bins, 0);
    m_peaks.assign(bins, Peak{});

    m_kernel.resize(static_cast<size_t>(kFractions + 1) * kTaps);
    for (int f = 0; f <= kFractions; ++f)
    {
        float* row = &m_kernel[static_cast<size_t>(f) * kTaps];
        double sum = 0.0;
        for (int t = 0; t < kTaps; ++t)
        {
            const double x = t - (kTaps / 2 - 1) - static_cast<double>(f) / kFractions;
            const double edge = x / (kTaps / 2);
            const double sinc = std::abs(x) < 1e-9 ? 1.0 : std::sin(kPi * x) / (kPi * x);
            const double value = std::abs(edge) >= 1.0 ? 0.0 : sinc * Bessel0(7.0 * std::sqrt(1.0 - edge * edge));
            row[t] = static_cast<float>(value);
            sum += value;
        }
        for (int t = 0; t < kTaps; ++t)
        {
            row[t] = static_cast<float>(row[t] / sum);
        }
    }
    clear();
}

void PitchShifter::clear()
{
    std::fill(m_input.begin(), m_input.end(), 0.0f);
    std::fill(m_stretched.begin(), m_stretched.end(), 0.0f);
    m_semitones = m_target;
    m_ratio = std::exp2(m_semitones / 12.0);
    m_rate = m_ratio;
    m_written = 0;
    m_synthesis = 0;
    m_read = -kTaps / 2;
    m_lastInput = 0;
    m_firstFrame = true;
    m_attack = false;
}

void PitchShifter::setSemitones(float semitones)
{
    m_target = std::clamp(semitones, -static_cast<float>(kMaxSemitones), static_cast<float>(kMaxSemitones));
}

int PitchShifter::latency(float semitones) const
{
    const double ratio = std::exp2(semitones / 12.0);
    return static_cast<int>(std::lround(m_length * 0.5 * (1.0 + 1.0 / ratio) + kTaps * 0.5 / ratio)) + 1;
}

// Forward transform. Swapping re and im going in and out makes it the unscaled inverse.
void PitchShifter::fft(std::vector<float>& reIn, std::vector<float>& imIn)
{
    float* xr = reIn.data();
    float* xi = imIn.data();
    float* yr = m_workRe.data();
    float* yi = m_workIm.data();
    int n = m_size;
    int stride = 1;
    for (; n >= 4; n /= 4, stride *= 4)
    {
        const int quarter = n / 4;
        for (int p = 0; p < quarter; ++p)
        {
            const float w1r = m_twiddleRe[p * stride];
            const float w1i = m_twiddleIm[p * stride];
            const float w2r = m_twiddleRe[2 * p * stride];
            const float w2i = m_twiddleIm[2 * p * stride];
            const float w3r = m_twiddleRe[3 * p * stride];
            const float w3i = m_twiddleIm[3 * p * stride];
            const float* __restrict ar = xr + stride * p;
            const float* __restrict ai = xi + stride * p;
            float* __restrict or0 = yr + stride * 4 * p;
            float* __restrict oi0 = yi + stride * 4 * p;
            const int step = stride * quarter;
            for (int q = 0; q < stride; ++q)
            {
                const float sumAcR = ar[q] + ar[q + 2 * step];
                const float sumAcI = ai[q] + ai[q + 2 * step];
                const float difAcR = ar[q] - ar[q + 2 * step];
                const float difAcI = ai[q] - ai[q + 2 * step];
                const float sumBdR = ar[q + step] + ar[q + 3 * step];
                const float sumBdI = ai[q + step] + ai[q + 3 * step];
                const float difBdR = ar[q + step] - ar[q + 3 * step];
                const float difBdI = ai[q + step] - ai[q + 3 * step];
                or0[q] = sumAcR + sumBdR;
                oi0[q] = sumAcI + sumBdI;
                const float t1r = difAcR + difBdI;
                const float t1i = difAcI - difBdR;
                const float t2r = sumAcR - sumBdR;
                const float t2i = sumAcI - sumBdI;
                const float t3r = difAcR - difBdI;
                const float t3i = difAcI + difBdR;
                or0[q + stride] = t1r * w1r - t1i * w1i;
                oi0[q + stride] = t1r * w1i + t1i * w1r;
                or0[q + 2 * stride] = t2r * w2r - t2i * w2i;
                oi0[q + 2 * stride] = t2r * w2i + t2i * w2r;
                or0[q + 3 * stride] = t3r * w3r - t3i * w3i;
                oi0[q + 3 * stride] = t3r * w3i + t3i * w3r;
            }
        }
        std::swap(xr, yr);
        std::swap(xi, yi);
    }
    if (n == 2)
    {
        for (int q = 0; q < stride; ++q)
        {
            yr[q] = xr[q] + xr[q + stride];
            yi[q] = xi[q] + xi[q + stride];
            yr[q + stride] = xr[q] - xr[q + stride];
            yi[q + stride] = xi[q] - xi[q + stride];
        }
        std::swap(xr, yr);
    }
    if (xr != reIn.data())
    {
        reIn.swap(m_workRe);
        imIn.swap(m_workIm);
    }
}

// Every local maximum, with the bins up to the dip on each side.
void PitchShifter::findPeaks()
{
    const int bins = m_size / 2 + 1;
    const float* mag = m_magnitude.data();
    m_peakCount = 0;
    int dip = 0;
    for (int k = 0; k < bins; ++k)
    {
        if (mag[k] < mag[dip])
        {
            dip = k;
        }
        const bool peak = (k < 1 || mag[k] >= mag[k - 1])
            && (k + 1 >= bins || mag[k] > mag[k + 1]);
        if (peak)
        {
            if (m_peakCount > 0)
            {
                m_peaks[m_peakCount - 1].end = dip;
            }
            m_peaks[m_peakCount++].bin = k;
            dip = k;
        }
    }
    if (m_peakCount == 0) // silence, or perfectly flat
    {
        m_peaks[m_peakCount++].bin = 0;
    }
    m_peaks[m_peakCount - 1].end = bins;
}

// Where the newest hit began: the steepest rise in loudness in the newer half of the window.
int64_t PitchShifter::findAttack() const
{
    const int ring = m_ringMask + 1;
    const int block = std::max(1, m_length / 64);
    const int64_t from = m_lastInput + m_length / 2 - block;
    float before = 0.0f;
    float steepest = -1.0f;
    int at = 0;
    for (int b = 0; b <= 32; ++b)
    {
        float energy = 0.0f;
        for (int c = 0; c < m_channels; ++c)
        {
            const float* ringStart = &m_input[static_cast<size_t>(c) * ring];
            for (int i = 0; i < block; ++i)
            {
                const float sample = ringStart[(from + b * block + i) & m_ringMask];
                energy += sample * sample;
            }
        }
        if (b > 0 && energy - before > steepest)
        {
            steepest = energy - before;
            at = b;
        }
        before = energy;
    }
    return from + static_cast<int64_t>(at) * block;
}

// Turns each partial by what its frequency gains between the input's step and the output's. That blurs a hit,
// so while one passes the newer half of the window, all it's made of moves as one piece to its place.
void PitchShifter::turnPhases(int inputHop)
{
    const int bins = m_size / 2 + 1;
    float grown = 0.0f;
    float total = 1e-9f;
    for (int k = 0; k < bins; ++k)
    {
        const float rise = m_magnitude[k] - m_lastMagnitude[k];
        grown += rise > 0.0f ? rise : 0.0f;
        total += m_magnitude[k];
    }
    const int64_t center = m_lastInput + m_length / 2; // m_lastInput is already this frame's
    const bool hit = grown > kAttackShare * total;
    if (m_attack && m_attackInput <= center)
    {
        m_attack = false;
    }
    if (hit && !m_attack)
    {
        const int64_t input = findAttack();
        if (input > center)
        {
            m_attack = true;
            m_attackInput = input;
            m_attackOutput = static_cast<double>(m_synthesis + m_length / 2) + (input - center) * m_ratio;
            std::fill(m_inAttack.begin(), m_inAttack.end(), static_cast<uint8_t>(0));
        }
    }

    const double binStep = 2.0 * kPi / m_size;
    const double moveBy = m_attackOutput - static_cast<double>(m_synthesis + m_attackInput - m_lastInput);
    const int extra = m_hop - inputHop;
    int begin = 0;
    for (int i = 0; i < m_peakCount; ++i)
    {
        const int k = m_peaks[i].bin;
        const int end = m_peaks[i].end;
        bool attack = false;
        if (m_attack)
        {
            const float before = std::max({m_lastMagnitude[k], m_lastMagnitude[std::max(0, k - 1)],
                                           m_lastMagnitude[std::min(bins - 1, k + 1)]});
            attack = m_inAttack[k] || (hit && m_magnitude[k] > kAttackGrowth * before);
        }
        if (attack)
        {
            for (int b = begin; b < end; ++b)
            {
                m_newPhase[b] = Wrap(-binStep * b * moveBy);
            }
        }
        else
        {
            // Over all channels at once.
            const int mirror = (m_size - k) & (m_size - 1);
            double stepRe = 0.0;
            double stepIm = 0.0;
            for (int pair = 0; pair < m_pairs; ++pair)
            {
                const double nr = m_re[pair][k];
                const double ni = m_im[pair][k];
                const double pr = m_lastRe[pair][k];
                const double pi = m_lastIm[pair][k];
                const double mr = m_re[pair][mirror];
                const double mi = m_im[pair][mirror];
                const double qr = m_lastRe[pair][mirror];
                const double qi = m_lastIm[pair][mirror];
                stepRe += nr * pr + ni * pi + mr * qr + mi * qi;
                stepIm += ni * pr - nr * pi - mi * qr + mr * qi;
            }
            const double expected = binStep * k * inputHop;
            const double off = Wrap(std::atan2(stepIm, stepRe) - expected);
            const float phase = Wrap(m_phase[k] + (binStep * k + off / inputHop) * extra);
            std::fill(m_newPhase.begin() + begin, m_newPhase.begin() + end, phase);
        }
        std::fill(m_inAttack.begin() + begin, m_inAttack.begin() + end, static_cast<uint8_t>(attack));
        begin = end;
    }
    m_phase.swap(m_newPhase);
}

void PitchShifter::runFrame()
{
    m_semitones += (m_target - m_semitones) * m_glide;
    if (std::abs(m_target - m_semitones) < 0.002f)
    {
        m_semitones = m_target;
    }
    m_ratio = std::exp2(m_semitones / 12.0);

    // The newest input this frame may use, less what's still waiting to be read.
    const double ahead = static_cast<double>(m_synthesis) - m_read - kTaps / 2;
    int64_t start = m_written - m_length + std::min<int64_t>(0, static_cast<int64_t>(std::floor(ahead / m_ratio)));
    if (!m_firstFrame)
    {
        start = std::max(start, m_lastInput + 1);
    }
    const int inputHop = static_cast<int>(start - m_lastInput);
    m_lastInput = start;

    const int ring = m_ringMask + 1;
    const int half = m_size / 2;
    const int bins = half + 1;
    std::fill(m_magnitude.begin(), m_magnitude.end(), 0.0f);
    for (int pair = 0; pair < m_pairs; ++pair)
    {
        m_re[pair].swap(m_lastRe[pair]);
        m_im[pair].swap(m_lastIm[pair]);
        float* re = m_re[pair].data();
        float* im = m_im[pair].data();
        const float* left = &m_input[static_cast<size_t>(2 * pair) * ring];
        const bool both = 2 * pair + 1 < m_channels;
        for (int i = 0; i < m_length; ++i)
        {
            const int at = static_cast<int>((start + i) & m_ringMask);
            re[i] = left[at] * m_window[i];
            im[i] = both ? left[at + ring] * m_window[i] : 0.0f;
        }
        std::fill(re + m_length, re + m_size, 0.0f);
        std::fill(im + m_length, im + m_size, 0.0f);
        fft(m_re[pair], m_im[pair]);
        re = m_re[pair].data();
        im = m_im[pair].data();
        m_magnitude[0] += re[0] * re[0] + im[0] * im[0];
        for (int k = 1; k < bins; ++k)
        {
            const int mirror = m_size - k;
            m_magnitude[k] += 0.5f * (re[k] * re[k] + im[k] * im[k] + re[mirror] * re[mirror] + im[mirror] * im[mirror]);
        }
    }
    for (float& value : m_magnitude)
    {
        value = std::sqrt(value);
    }

    if (m_firstFrame)
    {
        std::fill(m_phase.begin(), m_phase.end(), 0.0f);
        m_firstFrame = false;
    }
    else
    {
        findPeaks();
        turnPhases(inputHop);
    }
    m_magnitude.swap(m_lastMagnitude);

    // Reading faster folds the top of the spectrum back down: leave it out.
    const float top = static_cast<float>(half / std::max(1.0, m_ratio));
    const float fadeFrom = m_ratio > 1.0 ? top * 0.95f : static_cast<float>(bins);

    for (int pair = 0; pair < m_pairs; ++pair)
    {
        const std::vector<float>& re = m_re[pair];
        const std::vector<float>& im = m_im[pair];
        // Into a copy: the next frame is measured against the original.
        float* outRe = m_turnedRe.data();
        float* outIm = m_turnedIm.data();
        float phase = 0.0f;
        float c = 1.0f;
        float s = 0.0f;
        for (int k = 0; k < bins; ++k)
        {
            if (m_phase[k] != phase)
            {
                phase = m_phase[k];
                c = std::cos(phase);
                s = std::sin(phase);
            }
            const float gain = k <= fadeFrom ? 1.0f : std::max(0.0f, (top - k) / (top - fadeFrom));
            const float gc = gain * c;
            // Bin 0 and the top bin are real in each channel: they can't turn.
            const float gs = k == 0 || k == half ? 0.0f : gain * s;
            const int mirror = (m_size - k) & (m_size - 1);
            outRe[mirror] = re[mirror] * gc + im[mirror] * gs;
            outIm[mirror] = im[mirror] * gc - re[mirror] * gs;
            outRe[k] = re[k] * gc - im[k] * gs;
            outIm[k] = im[k] * gc + re[k] * gs;
        }
        fft(m_turnedIm, m_turnedRe);

        // Hann twice at this overlap adds up to 3/8 of the overlap.
        const float scale = 1.0f / (m_size * 0.375f * kOverlap);
        for (int side = 0; side < 2 && 2 * pair + side < m_channels; ++side)
        {
            const float* from = side == 0 ? m_turnedRe.data() : m_turnedIm.data();
            float* to = &m_stretched[static_cast<size_t>(2 * pair + side) * ring];
            const int fresh = m_length - m_hop;
            for (int i = 0; i < m_length; ++i)
            {
                float& sample = to[(m_synthesis + i) & m_ringMask];
                sample = (i < fresh ? sample : 0.0f) + from[i] * m_window[i] * scale;
            }
        }
    }
    m_synthesis += m_hop;
}

void PitchShifter::process(const float* in, float* out, int frameCount)
{
    const int ring = m_ringMask + 1;
    for (int n = 0; n < frameCount; ++n)
    {
        const int at = static_cast<int>(m_written & m_ringMask);
        for (int c = 0; c < m_channels; ++c)
        {
            // Denormals from fading echoes are slow, and an inf or NaN would spoil every later phase.
            const float sample = in[n * m_channels + c];
            m_input[static_cast<size_t>(c) * ring + at] = std::abs(sample) > 1e-15f && std::abs(sample) < 1e6f ? sample : 0.0f;
        }
        ++m_written;

        int64_t whole = static_cast<int64_t>(std::floor(m_read));
        while (whole + kTaps / 2 >= m_synthesis)
        {
            runFrame();
        }
        const float position = static_cast<float>(m_read - static_cast<double>(whole)) * kFractions;
        const int row = std::min(kFractions - 1, static_cast<int>(position));
        const float part = position - row;
        const float* a = &m_kernel[static_cast<size_t>(row) * kTaps];
        const float* b = a + kTaps;
        float taps[kTaps];
        for (int t = 0; t < kTaps; ++t)
        {
            taps[t] = a[t] + (b[t] - a[t]) * part;
        }
        const int64_t first = whole - kTaps / 2 + 1;
        for (int c = 0; c < m_channels; ++c)
        {
            const float* from = &m_stretched[static_cast<size_t>(c) * ring];
            float sum = 0.0f;
            for (int t = 0; t < kTaps; ++t)
            {
                sum += from[(first + t) & m_ringMask] * taps[t];
            }
            out[n * m_channels + c] = sum;
        }
        m_rate += (m_ratio - m_rate) * m_rateGlide;
        m_read += m_rate;
    }
}

}
