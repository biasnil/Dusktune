#pragma once

#include "dusktune/audio_effects.hpp"
#include "dusktune/pitch_shifter.hpp"

#include <array>
#include <atomic>
#include <vector>

namespace dusktune {

// Takes the singer out of a stereo song and moves its key. The voice is usually the middle of the mix, so the middle
// loses 150 Hz..7 kHz and keeps its bass and air. A mono song is all middle, so it is left as it is.
class KaraokeStage : public AudioStage
{
public:
    static constexpr int kMaxKey = PitchShifter::kMaxSemitones;

    // UI thread. 0 = off, 1 = all of it.
    void setVocalRemoval(float amount);
    // UI thread. Semitones, 0 = the song's own key.
    void setKey(int semitones);
    // UI thread. A new song took over without a reset (crossfade, gapless).
    void songChanged();

    void configure(int sampleRate, int channels) override;
    bool isActive() const override;
    void process(float* frames, int frameCount, int channels) override;
    void reset() override;

private:
    // Second-order Butterworth.
    struct Filter
    {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1 = 0.0, z2 = 0.0;

        void set(double sampleRate, double hz, bool high);
        void clear() { z1 = z2 = 0.0; }
        double run(double x);
    };

    // Speakers that share a middle: a left/right pair, or a centre on its own.
    struct Group
    {
        int left = 0;
        int right = 0; // same as left: one speaker
        Filter low;
        Filter high;
    };

    void removeVocals(float* frames, int frameCount);
    void changeKey(float* frames, int frameCount);
    void listenForStereo(const float* frames, int frameCount);

    std::atomic<float> m_vocalSetting{0.0f};
    std::atomic<int> m_keySetting{0};
    std::atomic<bool> m_songChanged{false};

    int m_sampleRate = 48000;
    int m_channels = 0;

    // Audio thread only from here on.
    std::array<Group, 5> m_groups;
    int m_groupCount = 0;
    double m_amount = 0.0; // glides to the setting
    double m_amountGlide = 0.0;
    bool m_stereo = false;
    bool m_undecided = true; // nothing heard since the last reset
    bool m_removing = false;
    int m_sameFrames = 0;    // how long both sides have been the same
    int m_newSongFrames = 0; // left of the moment after a song change without a reset

    PitchShifter m_shifter;
    std::vector<float> m_shifted;
    bool m_shifting = false;
    float m_mix = 0.0f; // 0 = the song as it came, 1 = the shifted one
    float m_mixStep = 0.0f;
    int m_waitFrames = 0;  // until the shifter has sound to give
    int m_ownKeyFrames = 0; // how long the key has been back at 0
    std::vector<float> m_last; // the last frame that left, and what is left of it after a cut
    std::vector<float> m_tail;
    float m_tailFade = 0.0f;
    float m_tailLevel = 0.0f;
};

}
