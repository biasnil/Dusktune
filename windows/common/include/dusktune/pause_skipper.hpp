#pragma once

#include <QString>

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "miniaudio.h"

namespace dusktune {

// Shortens pauses in speech: one of 0.1 s or more keeps 0.1 s plus a fifth of the rest, 2 s at most.
// What's kept is the pause's own start and its last 50 ms, blended where they meet.
class PauseShortener
{
public:
    // `position` is where the first of `frameCount` frames is in the file.
    using Sink = std::function<void(const float* frames, int frameCount, std::uint64_t position)>;

    PauseShortener(int sampleRate, int channels);

    void process(const float* frames, int frameCount, std::uint64_t position, const Sink& sink);
    void finish(const Sink& sink); // the file ended, or shortening was switched off
    void reset();                  // a seek: forget the pause so far

private:
    std::int64_t keptStart(std::int64_t pauseFrames) const; // how much of the pause's start to keep
    void emitStart(const Sink& sink);
    void endPause(const Sink& sink);

    int m_channels;
    std::int64_t m_edge;      // kept at each end of a pause
    std::int64_t m_maxStart;
    std::int64_t m_blend;

    std::int64_t m_pause = 0;   // the current pause's length so far
    std::int64_t m_emitted = 0; // how much of its start has been passed on
    std::uint64_t m_pausePosition = 0;
    std::vector<float> m_start; // its first m_maxStart + m_blend frames
    std::vector<float> m_end;   // its last m_edge frames (a ring)
    std::vector<float> m_joint;
};

// A file that can skip pauses while it plays; cursor and length stay the file's own. A thread decodes a
// second ahead. `inner` is an FFmpeg source that must outlive it, or null for miniaudio. Null if `path` can't be opened.
ma_data_source* OpenPauseSkipper(const QString& path, ma_data_source* inner, bool skip);
void ClosePauseSkipper(ma_data_source* source); // after its sound is gone; null is fine

void SetPauseSkipping(ma_data_source* source, bool skip); // heard within a second
bool IsPauseSkipping(const ma_data_source* source);       // null -> false

// Sound left with the pauses gone; empty until decoding has reached the end.
std::optional<double> PauseSkipperSecondsLeft(const ma_data_source* source);

}
