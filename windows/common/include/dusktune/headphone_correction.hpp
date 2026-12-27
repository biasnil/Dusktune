#pragma once

#include "dusktune/audio_effects.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace dusktune {

// One filter of a headphone's correction: a peak/dip, or a low/high shelf.
struct HeadphoneFilter
{
    enum class Type { Peaking, LowShelf, HighShelf };

    Type type = Type::Peaking;
    double frequencyHz = 0.0;
    double gainDb = 0.0;
    double q = 1.0;

    bool operator==(const HeadphoneFilter& o) const
    {
        return type == o.type && frequencyHz == o.frequencyHz && gainDb == o.gainDb && q == o.q;
    }
};

// An AutoEq profile: a preamp cut so boosts can't clip, then its filters in series (RBJ audio-EQ-cookbook biquads).
// Changes fade over a few milliseconds, so switching doesn't click.
class HeadphoneCorrectionStage : public AudioStage
{
public:
    static constexpr int kMaxFilters = 16; // AutoEq's profiles have 10

    // UI thread only (one writer).
    void setCorrection(double preampDb, const std::vector<HeadphoneFilter>& filters);
    void clearCorrection();

    void configure(int sampleRate, int channels) override;
    bool isActive() const override;
    void process(float* frames, int frameCount, int channels) override;
    void reset() override;

private:
    struct Biquad
    {
        double b0, b1, b2, a1, a2;
    };

    struct Chain
    {
        bool on = false;
        int count = 0;
        double preamp = 1.0;
        std::array<Biquad, kMaxFilters> filters{};
        std::vector<double> state; // per filter, per channel: x[n-1], x[n-2], y[n-1], y[n-2]

        double run(double x, int channel, int channelCount);
        void clear();
    };

    void publish(bool on, double preampDb, const std::vector<HeadphoneFilter>& filters);
    void pickUp();
    static Biquad Design(const HeadphoneFilter& filter, double sampleRate);

    // Written by the UI thread. m_sequence is odd during a write; the audio thread then keeps the old settings
    // for one more buffer.
    std::atomic<std::uint32_t> m_sequence{0};
    std::atomic<bool> m_on{false};
    std::atomic<double> m_preampDb{0.0};
    std::atomic<int> m_count{0};
    struct SharedFilter
    {
        std::atomic<int> type{0};
        std::atomic<double> frequencyHz{0.0};
        std::atomic<double> gainDb{0.0};
        std::atomic<double> q{1.0};
    };
    std::array<SharedFilter, kMaxFilters> m_filters;

    // Audio thread only from here on.
    static constexpr std::uint32_t kNothingSeen = 1; // odd: never a finished write
    std::uint32_t m_seen = kNothingSeen;
    bool m_fresh = true; // no sound yet: the first settings apply without a fade
    int m_sampleRate = 0;
    int m_channels = 0;
    Chain m_current;
    Chain m_next;       // fading in
    int m_fadeLeft = 0; // frames; 0 = not fading
    int m_fadeLength = 1;
};

}
