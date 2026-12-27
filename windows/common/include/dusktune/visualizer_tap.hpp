#pragma once

#include <array>
#include <atomic>
#include <vector>

namespace dusktune {

// Spectrum bars from the latest 1024 samples: 0..1, low to high. The audio thread writes and the UI reads
// without a lock; a torn read only gives one slightly odd frame.
class VisualizerTap
{
public:
    static constexpr int kBands = 24;

    VisualizerTap();

    // The engine only feeds the tap while something on screen has acquired it.
    void acquire() { m_users.fetch_add(1, std::memory_order_relaxed); }
    void release() { m_users.fetch_sub(1, std::memory_order_relaxed); }
    bool isEnabled() const { return m_users.load(std::memory_order_relaxed) > 0; }
    void setSampleRate(int rate) { m_sampleRate = rate; }

    // Audio thread: interleaved frames, mixed down to mono.
    void push(const float* frames, unsigned long long frameCount, unsigned int channels);

    // UI thread, about 30 times a second. Bars fall to zero while nothing plays.
    std::array<float, kBands> levels();

private:
    static constexpr int kSize = 1024;
    static constexpr int kRing = 4096; // power of two

    std::atomic<int> m_users{0};
    int m_sampleRate = 44100;
    std::vector<float> m_ring;
    std::atomic<unsigned long long> m_written{0};

    unsigned long long m_lastWritten = ~0ULL;
    std::vector<double> m_window;
    std::vector<double> m_re;
    std::vector<double> m_im;
    std::array<float, kBands> m_smoothed{};
};

}
