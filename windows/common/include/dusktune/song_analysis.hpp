#pragma once

#include <QHash>
#include <QString>
#include <QVector>

#include <atomic>
#include <optional>

#include "dusktune/track_info.hpp"

namespace dusktune {

// The same fields and meaning as the iOS app's SongAnalysis (SongData.swift),
// so both apps decide the same about a file.
struct SongAnalysis
{
    static constexpr int kCurrentVersion = 1;

    int version = kCurrentVersion;
    double duration = 0.0;     // length of the analyzed audio; a changed file gets re-analyzed
    double bpm = 0.0;          // 0 = no steady beat
    double bpmConfidence = 0.0; // 0..1
    double firstBeat = 0.0;    // beat grid = firstBeat + n * 60/bpm
    int keyIndex = -1;         // 0-11 = C..B major, 12-23 = C..B minor, -1 = unclear
    double keyConfidence = 0.0;
    double audioStart = 0.0;   // first / last moments that aren't silence
    double audioEnd = 0.0;
    double outroStart = 0.0;   // where the ending fades out, <= audioEnd

    bool hasBpm() const { return bpm > 0.0; }
    double beatPeriod() const { return hasBpm() ? 60.0 / bpm : 0.0; }
    bool isBeatReliable() const { return hasBpm() && bpmConfidence >= 0.5; } // steady enough to line beats up
};

// A musical key with its Camelot-wheel code (8A, 8B...) used for harmonic mixing.
struct MusicKey
{
    int pitchClass = 0; // 0 = C ... 11 = B
    bool isMinor = false;

    static MusicKey fromIndex(int index);
    int camelotNumber() const;   // 1-12 (C major = 8B, A minor = 8A)
    QString camelot() const;     // "8A" / "8B"
    QString shortName() const;   // "Am", "E♭"
    bool isCompatibleWith(const MusicKey& other) const; // same, relative, or one step around the wheel
    bool operator==(const MusicKey& o) const { return pitchClass == o.pitchClass && isMinor == o.isMinor; }
};

// Decodes at most the first 10 minutes. Takes seconds, so not on the UI thread; thread-safe.
std::optional<SongAnalysis> AnalyzeSongFile(const QString& path, const std::atomic<bool>* cancelled = nullptr);

// How well two songs follow each other: key and tempo agreement, 0..5.
double SongCompatibility(const SongAnalysis* a, const SongAnalysis* b);

// Harmonic shuffle: each next song is the best match among a few random candidates.
// Songs without analysis count as neutral.
QVector<int> HarmonicOrder(const QVector<TrackInfo>& items, int start,
                           const QHash<QString, SongAnalysis>& analysis);

}
