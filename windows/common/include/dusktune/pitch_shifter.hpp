#pragma once

#include <cstdint>
#include <vector>

namespace dusktune {

// Phase vocoder: stretches the sound, then reads it faster or slower to get the length back. All channels turn by
// the same phases, which keeps the stereo image. Only configure() allocates; the rest is safe on the audio thread.
class PitchShifter
{
public:
    static constexpr int kMaxSemitones = 12;

    void configure(int sampleRate, int channels);
    void clear();                       // forget all sound, jump to the current key
    void setSemitones(float semitones); // glides there over a few hundredths of a second
    void process(const float* in, float* out, int frameCount); // interleaved, `out` is not `in`

    // Delay in samples at this key.
    int latency(float semitones) const;

private:
    struct Peak
    {
        int bin;
        int end; // one past the last bin that moves with it
    };

    void runFrame();
    void findPeaks();
    int64_t findAttack() const;
    void turnPhases(int inputHop);
    void fft(std::vector<float>& re, std::vector<float>& im);

    int m_sampleRate = 48000;
    int m_channels = 0;
    int m_pairs = 0; // two real channels share one complex FFT
    int m_length = 0; // the window
    int m_size = 0;   // the FFT, a power of two: the window and some silence
    int m_hop = 0;    // between frames of the stretched sound
    int m_ringMask = 0;

    float m_target = 0.0f;
    float m_semitones = 0.0f;
    double m_ratio = 1.0;
    double m_rate = 1.0; // the reading speed: follows m_ratio without a step
    double m_rateGlide = 0.0;
    float m_glide = 0.0f;

    std::vector<float> m_input;     // one ring per channel
    std::vector<float> m_stretched; // one ring per channel
    int64_t m_written = 0;          // input samples so far
    int64_t m_lastInput = 0;        // where the previous frame began in the input
    int64_t m_synthesis = 0;        // where the next frame goes; everything before it is finished
    double m_read = 0.0;            // read position in the stretched sound
    bool m_firstFrame = true;

    std::vector<float> m_window;
    std::vector<float> m_twiddleRe;
    std::vector<float> m_twiddleIm;
    std::vector<float> m_workRe;
    std::vector<float> m_workIm;
    std::vector<float> m_turnedRe;
    std::vector<float> m_turnedIm;
    std::vector<std::vector<float>> m_re; // one spectrum per pair
    std::vector<std::vector<float>> m_im;
    std::vector<std::vector<float>> m_lastRe;
    std::vector<std::vector<float>> m_lastIm;
    std::vector<float> m_magnitude; // of all channels together
    std::vector<float> m_lastMagnitude;
    std::vector<float> m_phase; // how far each bin is turned
    std::vector<float> m_newPhase;
    std::vector<Peak> m_peaks;
    int m_peakCount = 0;
    bool m_attack = false;        // a hit is on its way to the window's middle
    int64_t m_attackInput = 0;    // where it is in the input
    double m_attackOutput = 0.0;  // and where it goes in the stretched sound
    std::vector<uint8_t> m_inAttack; // the bins that are part of it

    std::vector<float> m_kernel; // interpolation filter, by fraction
};

}
