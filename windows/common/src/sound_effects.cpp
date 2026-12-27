#include "dusktune/sound_effects.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace dusktune {

namespace {

constexpr double kPi = 3.14159265358979323846;

// Tiny values are inaudible but slow on some CPUs; NaN or infinity from a float file would never fade out
// and silence everything after it.
double CleanState(double value)
{
    const double size = std::abs(value);
    return size > 1e-18 && size < 1e18 ? value : 0.0;
}

int MsToFrames(double ms, int sampleRate)
{
    return static_cast<int>(std::lround(ms * sampleRate / 1000.0));
}

// A value that glides to its target (a smooth S-curve).
class Ramp
{
public:
    explicit Ramp(double value) : m_value(value), m_target(value) {}

    double value() const { return m_value; }
    double target() const { return m_target; }
    bool isMoving() const { return m_left > 0; }

    void snapTo(double value)
    {
        m_value = value;
        m_target = value;
        m_left = 0;
    }

    void moveTo(double target, int frames)
    {
        if (target == m_target)
        {
            return;
        }
        m_target = target;
        m_start = m_value;
        m_length = std::max(1, frames);
        m_left = m_length;
    }

    double next()
    {
        advance(1);
        return m_value;
    }

    void advance(int frames)
    {
        if (m_left <= 0)
        {
            return;
        }
        m_left -= frames;
        if (m_left <= 0)
        {
            m_value = m_target;
            return;
        }
        const double t = 1.0 - static_cast<double>(m_left) / m_length;
        m_value = m_start + (m_target - m_start) * t * t * (3.0 - 2.0 * t);
    }

private:
    double m_value;
    double m_target;
    double m_start = 0.0;
    int m_length = 1;
    int m_left = 0; // frames until it arrives
};

}

namespace {

// At the lowest volume: ears lose bass first, then treble (the equal-loudness contours).
constexpr double kLoudnessBassDb = 8.0;
constexpr double kLoudnessTrebleDb = 4.0;
constexpr double kBassHz = 100.0;
constexpr double kTrebleHz = 8000.0;
constexpr double kShelfQ = 0.7;
constexpr double kToneRampMs = 50.0;
constexpr double kToneSettleMs = 50.0; // a shelf that is flat again needs this long to let go of the old bass
constexpr int kToneBlock = 16; // frames between filter updates while a shelf moves

struct ShelfGains
{
    double bassDb = 0.0;
    double trebleDb = 0.0;
};

ShelfGains ToneGains(float bassBoostDb, bool loudness, float volume)
{
    const double amount = loudness ? 1.0 - volume : 0.0;
    const ShelfGains gains{bassBoostDb + kLoudnessBassDb * amount, kLoudnessTrebleDb * amount};
    return gains.bassDb < 0.05 && gains.trebleDb < 0.05 ? ShelfGains{} : gains;
}

// A shelving biquad (RBJ audio-EQ-cookbook) with its own history per channel.
class Shelf
{
public:
    void configure(bool high, double hz, int sampleRate, int channels)
    {
        m_high = high;
        m_usable = hz < sampleRate / 2.0;
        const double w0 = 2.0 * kPi * hz / sampleRate;
        m_cos = std::cos(w0);
        m_alpha = std::sin(w0) / (2.0 * kShelfQ);
        m_history.assign(static_cast<size_t>(channels), History{});
        setGain(0.0);
    }

    void setGain(double db)
    {
        const double a = std::pow(10.0, db / 40.0);
        const double c = m_high ? -m_cos : m_cos; // a high shelf is the low one mirrored
        const double sign = m_high ? -1.0 : 1.0;
        const double s = 2.0 * std::sqrt(a) * m_alpha;
        const double d0 = (a + 1) + (a - 1) * c + s;
        m_b0 = a * ((a + 1) - (a - 1) * c + s) / d0;
        m_b1 = sign * 2 * a * ((a - 1) - (a + 1) * c) / d0;
        m_b2 = a * ((a + 1) - (a - 1) * c - s) / d0;
        m_a1 = sign * -2 * ((a - 1) + (a + 1) * c) / d0;
        m_a2 = ((a + 1) + (a - 1) * c - s) / d0;
    }

    void clear() { std::fill(m_history.begin(), m_history.end(), History{}); }

    double process(double x, int channel)
    {
        if (!m_usable)
        {
            return x;
        }
        History& h = m_history[static_cast<size_t>(channel)];
        const double y = CleanState(m_b0 * x + m_b1 * h.x1 + m_b2 * h.x2 - m_a1 * h.y1 - m_a2 * h.y2);
        h.x2 = h.x1;
        h.x1 = x;
        h.y2 = h.y1;
        h.y1 = y;
        return y;
    }

private:
    struct History
    {
        double x1 = 0.0;
        double x2 = 0.0;
        double y1 = 0.0;
        double y2 = 0.0;
    };

    bool m_high = false;
    bool m_usable = false;
    double m_cos = 0.0;
    double m_alpha = 0.0;
    double m_b0 = 1.0;
    double m_b1 = 0.0;
    double m_b2 = 0.0;
    double m_a1 = 0.0;
    double m_a2 = 0.0;
    std::vector<History> m_history;
};

}

struct ToneStage::Dsp
{
    int channels = 0;
    int rampFrames = 1;
    int settleFrames = 1;
    int flatFrames = 0; // how long both shelves have been flat
    bool running = false;
    Ramp bassDb{0.0};
    Ramp trebleDb{0.0};
    Shelf bass;
    Shelf treble;

    void updateShelves()
    {
        bass.setGain(bassDb.value());
        treble.setGain(trebleDb.value());
    }
};

ToneStage::ToneStage() : m_dsp(std::make_unique<Dsp>()) {}
ToneStage::~ToneStage() = default;

void ToneStage::setBassBoost(float db)
{
    m_bassBoostDb.store(std::clamp(db, 0.0f, kMaxBassBoostDb), std::memory_order_relaxed);
}

void ToneStage::setLoudness(bool enabled)
{
    m_loudness.store(enabled, std::memory_order_relaxed);
}

void ToneStage::setListeningVolume(float volume)
{
    m_volume.store(std::clamp(volume, 0.0f, 1.0f), std::memory_order_relaxed);
}

void ToneStage::configure(int sampleRate, int channels)
{
    Dsp& d = *m_dsp;
    d.channels = channels;
    d.rampFrames = MsToFrames(kToneRampMs, sampleRate);
    d.settleFrames = MsToFrames(kToneSettleMs, sampleRate);
    d.bass.configure(false, kBassHz, sampleRate, channels);
    d.treble.configure(true, kTrebleHz, sampleRate, channels);
    d.bassDb.snapTo(0.0);
    d.trebleDb.snapTo(0.0);
    d.running = false;
}

bool ToneStage::isNeutral() const
{
    return ToneGains(m_bassBoostDb.load(std::memory_order_relaxed), m_loudness.load(std::memory_order_relaxed),
                     m_volume.load(std::memory_order_relaxed)).bassDb == 0.0; // both are 0 when neutral
}

bool ToneStage::isActive() const
{
    return m_dsp->channels > 0 && (m_dsp->running || !isNeutral());
}

void ToneStage::reset()
{
    m_dsp->bass.clear();
    m_dsp->treble.clear();
}

void ToneStage::process(float* frames, int frameCount, int channels)
{
    Dsp& d = *m_dsp;
    if (channels != d.channels)
    {
        return;
    }
    d.running = true;
    const ShelfGains gains = ToneGains(m_bassBoostDb.load(std::memory_order_relaxed),
                                       m_loudness.load(std::memory_order_relaxed),
                                       m_volume.load(std::memory_order_relaxed));
    d.bassDb.moveTo(gains.bassDb, d.rampFrames);
    d.trebleDb.moveTo(gains.trebleDb, d.rampFrames);

    for (int done = 0; done < frameCount;)
    {
        const int block = std::min(kToneBlock, frameCount - done);
        float* sample = frames + static_cast<size_t>(done) * channels;
        for (int i = 0; i < block; ++i)
        {
            for (int c = 0; c < channels; ++c, ++sample)
            {
                *sample = static_cast<float>(d.treble.process(d.bass.process(*sample, c), c));
            }
        }
        // After the block: switching on starts flat, so the filters pick up the sound mid-wave without a click.
        if (d.bassDb.isMoving() || d.trebleDb.isMoving())
        {
            d.bassDb.advance(block);
            d.trebleDb.advance(block);
            d.updateShelves();
        }
        done += block;
    }

    const bool flat = gains.bassDb == 0.0 && !d.bassDb.isMoving() && !d.trebleDb.isMoving();
    d.flatFrames = flat ? d.flatFrames + frameCount : 0;
    if (d.flatFrames >= d.settleFrames)
    {
        reset();
        d.flatFrames = 0;
        d.running = false;
    }
}

namespace {

constexpr double kMaxReflectionMs = 200.0;  // the longest reflection (Stadium) plus headroom
constexpr double kCrosstalkDelayMs = 0.27;  // about the extra distance around a head to the far ear
constexpr double kCrosstalkGain = 0.45;
constexpr double kHeadShadowHz = 1800.0;
constexpr double kSurroundDryDuck = 0.3;    // the dry sound steps back, so the room doesn't just add volume
constexpr double kReverbDryDuck = 0.5;
constexpr double kSpatialRampMs = 30.0;
constexpr int kSpatialBlock = 32;           // frames between looking at preset changes

// Freeverb's knobs, 0..1 except predelayMs.
struct FreeverbParams
{
    double roomSize;
    double damping;
    double width;
    double predelayMs;
};

// One reflection per ear, alternately off its own side and the other one.
struct ReflectionPair
{
    double delayMs; // 0 = the end of the list
    double gain;
};
constexpr int kMaxPairs = 6;

struct SurroundRoom
{
    std::array<ReflectionPair, kMaxPairs> reflections;
    FreeverbParams tail;
    double tailLevel;
};

const SurroundRoom& RoomFor(SurroundPreset preset)
{
    static constexpr SurroundRoom room{
        {{{7.0, 0.42}, {11.0, 0.34}, {17.0, 0.26}, {23.0, 0.2}, {29.0, 0.15}, {0.0, 0.0}}},
        {0.5, 0.6, 1.0, 8.0}, 0.5};
    static constexpr SurroundRoom hall{
        {{{13.0, 0.38}, {21.0, 0.32}, {31.0, 0.26}, {43.0, 0.2}, {57.0, 0.15}, {71.0, 0.11}}},
        {0.82, 0.4, 1.0, 20.0}, 0.75};
    static constexpr SurroundRoom stadium{
        {{{31.0, 0.34}, {53.0, 0.28}, {79.0, 0.22}, {107.0, 0.17}, {137.0, 0.13}, {171.0, 0.1}}},
        {0.93, 0.3, 1.0, 40.0}, 0.9};
    switch (preset)
    {
        case SurroundPreset::Hall: return hall;
        case SurroundPreset::Stadium: return stadium;
        default: return room;
    }
}

FreeverbParams ReverbFor(ReverbPreset preset)
{
    switch (preset)
    {
        case ReverbPreset::LargeRoom: return {0.7, 0.5, 1.0, 12.0};
        case ReverbPreset::Hall: return {0.88, 0.35, 1.0, 25.0};
        case ReverbPreset::Plate: return {0.8, 0.1, 1.0, 0.0}; // metal: bright, and dense from the start
        default: return {0.45, 0.65, 0.8, 4.0};
    }
}

// read(1) is the sample just written; stay below the buffer's size.
class DelayLine
{
public:
    void configure(int size)
    {
        m_buffer.assign(static_cast<size_t>(size), 0.0);
        m_index = 0;
    }

    void write(double sample)
    {
        m_index = m_index + 1 >= static_cast<int>(m_buffer.size()) ? 0 : m_index + 1;
        m_buffer[static_cast<size_t>(m_index)] = sample;
    }

    double read(int delay) const
    {
        int i = m_index - delay + 1;
        if (i < 0)
        {
            i += static_cast<int>(m_buffer.size());
        }
        return m_buffer[static_cast<size_t>(i)];
    }

    void clear() { std::fill(m_buffer.begin(), m_buffer.end(), 0.0); }

private:
    std::vector<double> m_buffer;
    int m_index = 0;
};

// Jezar's Freeverb: stereo in, wet-only stereo tail out, about as loud as the input.
class Freeverb
{
public:
    void configure(int sampleRate)
    {
        // The tunings are in samples at 44.1 kHz.
        static constexpr std::array<int, 8> combs{1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        static constexpr std::array<int, 4> allpasses{556, 441, 341, 225};
        constexpr int stereoSpread = 23;
        const auto scaled = [sampleRate](int samples) {
            return static_cast<size_t>(std::max(1L, std::lround(samples * (sampleRate / 44100.0))));
        };
        m_sampleRate = sampleRate;
        for (size_t i = 0; i < combs.size(); ++i)
        {
            m_combsLeft[i].buffer.assign(scaled(combs[i]), 0.0);
            m_combsRight[i].buffer.assign(scaled(combs[i] + stereoSpread), 0.0);
        }
        for (size_t i = 0; i < allpasses.size(); ++i)
        {
            m_allpassesLeft[i].buffer.assign(scaled(allpasses[i]), 0.0);
            m_allpassesRight[i].buffer.assign(scaled(allpasses[i] + stereoSpread), 0.0);
        }
        m_predelay.configure(MsToFrames(kMaxPredelayMs, sampleRate) + 2);
        clear();
    }

    void set(const FreeverbParams& params)
    {
        m_feedback = params.roomSize * 0.28 + 0.7;
        m_damping = params.damping * 0.4;
        m_wetSame = params.width / 2 + 0.5;
        m_wetOther = (1 - params.width) / 2;
        m_predelayFrames = MsToFrames(std::min(params.predelayMs, kMaxPredelayMs), m_sampleRate);
    }

    void clear()
    {
        for (auto* combs : {&m_combsLeft, &m_combsRight})
        {
            for (Comb& comb : *combs)
            {
                std::fill(comb.buffer.begin(), comb.buffer.end(), 0.0);
                comb.index = 0;
                comb.store = 0.0;
            }
        }
        for (auto* allpasses : {&m_allpassesLeft, &m_allpassesRight})
        {
            for (Allpass& allpass : *allpasses)
            {
                std::fill(allpass.buffer.begin(), allpass.buffer.end(), 0.0);
                allpass.index = 0;
            }
        }
        m_predelay.clear();
    }

    void process(double inLeft, double inRight, double& outLeft, double& outRight)
    {
        double input = (inLeft + inRight) * 0.015;
        if (m_predelayFrames > 0)
        {
            m_predelay.write(input);
            input = m_predelay.read(m_predelayFrames);
        }
        double l = 0.0;
        double r = 0.0;
        for (Comb& comb : m_combsLeft)
        {
            l += comb.process(input, m_feedback, m_damping);
        }
        for (Comb& comb : m_combsRight)
        {
            r += comb.process(input, m_feedback, m_damping);
        }
        for (Allpass& allpass : m_allpassesLeft)
        {
            l = allpass.process(l);
        }
        for (Allpass& allpass : m_allpassesRight)
        {
            r = allpass.process(r);
        }
        outLeft = l * m_wetSame + r * m_wetOther;
        outRight = r * m_wetSame + l * m_wetOther;
    }

private:
    static constexpr double kMaxPredelayMs = 50.0;

    struct Comb
    {
        std::vector<double> buffer;
        size_t index = 0;
        double store = 0.0;

        double process(double input, double feedback, double damping)
        {
            const double output = buffer[index];
            store = CleanState(output * (1 - damping) + store * damping);
            buffer[index] = input + store * feedback;
            index = index + 1 >= buffer.size() ? 0 : index + 1;
            return output;
        }
    };

    struct Allpass
    {
        std::vector<double> buffer;
        size_t index = 0;

        double process(double input)
        {
            const double stored = buffer[index];
            buffer[index] = CleanState(input + stored * 0.5);
            index = index + 1 >= buffer.size() ? 0 : index + 1;
            return stored - input;
        }
    };

    std::array<Comb, 8> m_combsLeft;
    std::array<Comb, 8> m_combsRight;
    std::array<Allpass, 4> m_allpassesLeft;
    std::array<Allpass, 4> m_allpassesRight;
    DelayLine m_predelay;
    int m_sampleRate = 44100;
    int m_predelayFrames = 0;
    double m_feedback = 0.0;
    double m_damping = 0.0;
    double m_wetSame = 1.0;
    double m_wetOther = 0.0;
};

// Mixes one room effect. A new preset loads once the old one has faded out, and its input fades in too:
// the empty delay lines would otherwise start each echo with a click.
template <typename Preset>
struct RoomFader
{
    Preset current = Preset::Off;
    Ramp amount{0.0};
    Ramp send{0.0};

    template <typename Load>
    void update(Preset wanted, double wantedAmount, int rampFrames, Load load)
    {
        if (wantedAmount <= 0.0)
        {
            wanted = Preset::Off;
        }
        if (wanted == current)
        {
            amount.moveTo(current == Preset::Off ? 0.0 : wantedAmount, rampFrames);
            return;
        }
        if (current != Preset::Off)
        {
            amount.moveTo(0.0, rampFrames);
            if (amount.isMoving())
            {
                return;
            }
        }
        current = wanted;
        if (current != Preset::Off)
        {
            load(current);
            fadeInput(rampFrames);
            amount.moveTo(wantedAmount, rampFrames);
        }
    }

    void fadeInput(int rampFrames)
    {
        send.snapTo(0.0);
        send.moveTo(1.0, rampFrames);
    }
};

}

struct SpatialStage::Dsp
{
    struct Reflection
    {
        int delay = 1;
        double gain = 0.0;
        bool fromLeft = false;
        bool toLeft = false;
    };

    int sampleRate = 0;
    int channels = 0;
    int rampFrames = 1;
    bool running = false;
    Ramp width{1.0};

    RoomFader<SurroundPreset> surround;
    DelayLine delayLeft;
    DelayLine delayRight;
    int crosstalkFrames = 1;
    double shadowCoefficient = 0.0;
    double shadowLeft = 0.0;
    double shadowRight = 0.0;
    std::array<Reflection, kMaxPairs * 2> reflections;
    int reflectionCount = 0;
    Freeverb surroundTail;
    double surroundTailLevel = 0.0;

    RoomFader<ReverbPreset> reverb;
    Freeverb reverbTail;

    void clearSurround()
    {
        delayLeft.clear();
        delayRight.clear();
        shadowLeft = 0.0;
        shadowRight = 0.0;
        surroundTail.clear();
    }

    void loadSurround(SurroundPreset preset)
    {
        const SurroundRoom& room = RoomFor(preset);
        reflectionCount = 0;
        for (int i = 0; i < kMaxPairs && room.reflections[static_cast<size_t>(i)].delayMs > 0.0; ++i)
        {
            const ReflectionPair& pair = room.reflections[static_cast<size_t>(i)];
            const bool sameSide = i % 2 == 0;
            reflections[static_cast<size_t>(reflectionCount++)] = {
                std::max(1, MsToFrames(pair.delayMs, sampleRate)), pair.gain, sameSide, true};
            // A little later in the right ear, so the two sides aren't identical.
            reflections[static_cast<size_t>(reflectionCount++)] = {
                std::max(1, MsToFrames(pair.delayMs * 1.07, sampleRate)), pair.gain, !sameSide, false};
        }
        clearSurround();
        surroundTail.set(room.tail);
        surroundTailLevel = room.tailLevel;
    }

    void loadReverb(ReverbPreset preset)
    {
        reverbTail.clear();
        reverbTail.set(ReverbFor(preset));
    }

    void processSurround(double& l, double& r)
    {
        const double amount = surround.amount.next();
        const double send = surround.send.next();
        const double inLeft = l * send;
        const double inRight = r * send;
        delayLeft.write(inLeft);
        delayRight.write(inRight);
        shadowLeft = CleanState(shadowLeft + (1 - shadowCoefficient) * (delayRight.read(crosstalkFrames) - shadowLeft));
        shadowRight = CleanState(
            shadowRight + (1 - shadowCoefficient) * (delayLeft.read(crosstalkFrames) - shadowRight));
        double wetLeft = shadowLeft * kCrosstalkGain;
        double wetRight = shadowRight * kCrosstalkGain;
        for (int i = 0; i < reflectionCount; ++i)
        {
            const Reflection& reflection = reflections[static_cast<size_t>(i)];
            const double value = (reflection.fromLeft ? delayLeft : delayRight).read(reflection.delay) * reflection.gain;
            (reflection.toLeft ? wetLeft : wetRight) += value;
        }
        double tailLeft = 0.0;
        double tailRight = 0.0;
        surroundTail.process(inLeft, inRight, tailLeft, tailRight);
        wetLeft += tailLeft * surroundTailLevel;
        wetRight += tailRight * surroundTailLevel;
        const double dry = 1.0 - kSurroundDryDuck * amount;
        l = l * dry + wetLeft * amount;
        r = r * dry + wetRight * amount;
    }

    void processReverb(double& l, double& r)
    {
        const double mix = reverb.amount.next();
        const double send = reverb.send.next();
        double wetLeft = 0.0;
        double wetRight = 0.0;
        reverbTail.process(l * send, r * send, wetLeft, wetRight);
        const double dry = 1.0 - kReverbDryDuck * mix;
        l = l * dry + wetLeft * mix;
        r = r * dry + wetRight * mix;
    }
};

SpatialStage::SpatialStage() : m_dsp(std::make_unique<Dsp>()) {}
SpatialStage::~SpatialStage() = default;

void SpatialStage::setWidth(float width)
{
    m_width.store(std::clamp(width, 0.0f, 2.0f), std::memory_order_relaxed);
}

void SpatialStage::setSurround(SurroundPreset preset, float amount)
{
    m_surroundAmount.store(std::clamp(amount, 0.0f, 1.0f), std::memory_order_relaxed);
    m_surround.store(preset, std::memory_order_relaxed);
}

void SpatialStage::setReverb(ReverbPreset preset, float mix)
{
    m_reverbMix.store(std::clamp(mix, 0.0f, 1.0f), std::memory_order_relaxed);
    m_reverb.store(preset, std::memory_order_relaxed);
}

void SpatialStage::configure(int sampleRate, int channels)
{
    Dsp& d = *m_dsp;
    d = Dsp();
    d.sampleRate = sampleRate;
    d.channels = channels;
    d.rampFrames = MsToFrames(kSpatialRampMs, sampleRate);
    d.crosstalkFrames = std::max(1, MsToFrames(kCrosstalkDelayMs, sampleRate));
    d.shadowCoefficient = std::exp(-2.0 * kPi * kHeadShadowHz / sampleRate);
    d.delayLeft.configure(MsToFrames(kMaxReflectionMs, sampleRate) + 2);
    d.delayRight.configure(MsToFrames(kMaxReflectionMs, sampleRate) + 2);
    d.surroundTail.configure(sampleRate);
    d.reverbTail.configure(sampleRate);
}

bool SpatialStage::isNeutral() const
{
    return m_width.load(std::memory_order_relaxed) == 1.0f
        && (m_surround.load(std::memory_order_relaxed) == SurroundPreset::Off
            || m_surroundAmount.load(std::memory_order_relaxed) <= 0.0f)
        && (m_reverb.load(std::memory_order_relaxed) == ReverbPreset::Off
            || m_reverbMix.load(std::memory_order_relaxed) <= 0.0f);
}

bool SpatialStage::isActive() const
{
    return m_dsp->channels >= 2 && (m_dsp->running || !isNeutral());
}

void SpatialStage::reset()
{
    Dsp& d = *m_dsp;
    if (d.surround.current != SurroundPreset::Off)
    {
        d.clearSurround();
        d.surround.fadeInput(d.rampFrames);
    }
    if (d.reverb.current != ReverbPreset::Off)
    {
        d.reverbTail.clear();
        d.reverb.fadeInput(d.rampFrames);
    }
}

void SpatialStage::process(float* frames, int frameCount, int channels)
{
    Dsp& d = *m_dsp;
    if (channels != d.channels || channels < 2)
    {
        return;
    }
    const double width = m_width.load(std::memory_order_relaxed);
    const SurroundPreset surround = m_surround.load(std::memory_order_relaxed);
    const double surroundAmount = m_surroundAmount.load(std::memory_order_relaxed);
    const ReverbPreset reverb = m_reverb.load(std::memory_order_relaxed);
    const double reverbMix = m_reverbMix.load(std::memory_order_relaxed);

    d.width.moveTo(width, d.rampFrames);
    float* frame = frames;
    for (int done = 0; done < frameCount;)
    {
        const int block = std::min(kSpatialBlock, frameCount - done);
        d.surround.update(surround, surroundAmount, d.rampFrames, [&d](SurroundPreset p) { d.loadSurround(p); });
        d.reverb.update(reverb, reverbMix, d.rampFrames, [&d](ReverbPreset p) { d.loadReverb(p); });
        const bool useSurround = d.surround.current != SurroundPreset::Off;
        const bool useReverb = d.reverb.current != ReverbPreset::Off;
        for (int i = 0; i < block; ++i, frame += channels)
        {
            double l = frame[0];
            double r = frame[1];
            const double w = d.width.next();
            if (w != 1.0)
            {
                const double mid = (l + r) * 0.5;
                const double side = (l - r) * 0.5 * w;
                l = mid + side;
                r = mid - side;
            }
            if (useSurround)
            {
                d.processSurround(l, r);
            }
            if (useReverb)
            {
                d.processReverb(l, r);
            }
            frame[0] = static_cast<float>(l);
            frame[1] = static_cast<float>(r);
        }
        done += block;
    }
    d.running = d.width.value() != 1.0 || d.width.isMoving() || d.surround.current != SurroundPreset::Off
        || d.reverb.current != ReverbPreset::Off;
}

namespace {

constexpr double kChannelRampMs = 30.0;

}

// Each ear as a mix of both sides, so any change is four gains to fade.
struct ChannelStage::Dsp
{
    int channels = 0;
    int rampFrames = 1;
    bool running = false;
    Ramp leftFromLeft{1.0};
    Ramp leftFromRight{0.0};
    Ramp rightFromLeft{0.0};
    Ramp rightFromRight{1.0};
};

ChannelStage::ChannelStage() : m_dsp(std::make_unique<Dsp>()) {}
ChannelStage::~ChannelStage() = default;

void ChannelStage::setMono(bool mono)
{
    m_mono.store(mono, std::memory_order_relaxed);
}

void ChannelStage::setBalance(float balance)
{
    m_balance.store(std::clamp(balance, -1.0f, 1.0f), std::memory_order_relaxed);
}

void ChannelStage::configure(int sampleRate, int channels)
{
    *m_dsp = Dsp();
    m_dsp->channels = channels;
    m_dsp->rampFrames = MsToFrames(kChannelRampMs, sampleRate);
}

bool ChannelStage::isNeutral() const
{
    return !m_mono.load(std::memory_order_relaxed) && m_balance.load(std::memory_order_relaxed) == 0.0f;
}

bool ChannelStage::isActive() const
{
    return m_dsp->channels >= 2 && (m_dsp->running || !isNeutral());
}

void ChannelStage::reset()
{
    // Only gains here, no old sound to forget.
}

void ChannelStage::process(float* frames, int frameCount, int channels)
{
    Dsp& d = *m_dsp;
    if (channels != d.channels || channels < 2)
    {
        return;
    }
    const bool mono = m_mono.load(std::memory_order_relaxed);
    const double balance = m_balance.load(std::memory_order_relaxed);
    const double own = mono ? 0.5 : 1.0;
    const double other = mono ? 0.5 : 0.0;
    const double leftGain = balance > 0.0 ? 1.0 - balance : 1.0;
    const double rightGain = balance < 0.0 ? 1.0 + balance : 1.0;
    d.leftFromLeft.moveTo(own * leftGain, d.rampFrames);
    d.leftFromRight.moveTo(other * leftGain, d.rampFrames);
    d.rightFromLeft.moveTo(other * rightGain, d.rampFrames);
    d.rightFromRight.moveTo(own * rightGain, d.rampFrames);

    for (int i = 0; i < frameCount; ++i, frames += channels)
    {
        const double l = frames[0];
        const double r = frames[1];
        frames[0] = static_cast<float>(l * d.leftFromLeft.next() + r * d.leftFromRight.next());
        frames[1] = static_cast<float>(l * d.rightFromLeft.next() + r * d.rightFromRight.next());
    }

    const bool moving = d.leftFromLeft.isMoving() || d.leftFromRight.isMoving() || d.rightFromLeft.isMoving()
        || d.rightFromRight.isMoving();
    d.running = moving || mono || balance != 0.0;
}

ToneStage& EffectsChain::tone()
{
    return static_cast<ToneStage&>(*m_stages[Tone]);
}

SpatialStage& EffectsChain::spatial()
{
    return static_cast<SpatialStage&>(*m_stages[Spatial]);
}

ChannelStage& EffectsChain::channels()
{
    return static_cast<ChannelStage&>(*m_stages[Channels]);
}

}
