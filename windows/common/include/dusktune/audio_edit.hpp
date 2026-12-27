#pragma once

#include <QString>
#include <QTemporaryFile>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

namespace dusktune {

// Part of the original song, in frames (one sample per channel): [start, end).
struct EditSpan
{
    qint64 start = 0;
    qint64 end = 0;

    qint64 length() const { return end - start; }
    bool operator==(const EditSpan& o) const { return start == o.start && end == o.end; }
};

// A part of the original that's been cut out, and where it was on the edited timeline.
struct EditGap
{
    qint64 position = 0;
    EditSpan source;

    bool operator==(const EditGap& o) const { return position == o.position && source == o.source; }
};

// Which parts of a song are kept, in order, and its volume change; the file itself isn't touched.
// Positions are frames on the edited timeline (cutting closes the gap) unless they say "source".
struct AudioEdit
{
    static constexpr float kMaxGainDb = 12.0f;

    QVector<EditSpan> spans;
    float gainDb = 0.0f;

    static AudioEdit whole(qint64 frames) { return {{{0, frames}}, 0.0f}; }

    qint64 length() const;
    AudioEdit cut(qint64 from, qint64 to) const;      // removes [from, to)
    AudioEdit keepOnly(qint64 from, qint64 to) const; // trims both ends
    qint64 toSource(qint64 position) const;
    // Where a moment of the original is now; one inside a cut part: where that part was.
    qint64 fromSource(qint64 sourcePosition) const;
    QVector<EditGap> gaps(qint64 sourceFrames) const; // what's been cut away, to be put back with restore()
    AudioEdit restore(const EditGap& gap) const;
    bool isChanged(qint64 sourceFrames) const { return !(*this == whole(sourceFrames)); }
    bool operator==(const AudioEdit& o) const { return spans == o.spans && gainDb == o.gainDb; }
};

// The part of the waveform on screen, of an edited song `total` frames long.
// Never narrower than minFrames nor wider than the song.
struct WaveView
{
    qint64 start = 0;
    qint64 frames = 1;
    qint64 total = 1;
    qint64 minFrames = 1;

    static WaveView whole(qint64 total, qint64 minFrames) { return {0, qMax<qint64>(1, total), total, minFrames}; }

    qint64 end() const { return start + frames; }
    WaveView zoomed(double factor, qint64 focus) const; // 2 = twice as close; `focus` stays where it is on screen
    WaveView at(qint64 newStart) const;
    WaveView scrolled(qint64 deltaFrames) const { return at(start + deltaFrames); }
    WaveView showing(qint64 position) const;         // scrolled just enough to show it, with a margin
    WaveView around(qint64 from, qint64 to) const;   // [from, to) with a little room on both sides
    WaveView forTotal(qint64 newTotal) const;        // after a cut or restore
};

float GainFactor(float db);
// The volume change that brings the loudest moment (`peak`, 1 = full scale) to -1 dB, within kMaxGainDb.
float NormalizeGainDb(float peak);

// What the file being edited is, and what it's saved as.
struct EditFormat
{
    enum class Kind { Mp3, Flac, Wav, M4a, Aac };

    Kind kind = Kind::M4a;
    bool canReplace = false; // the original's own format can be written; otherwise only an M4A copy
    int codecId = 0;         // FFmpeg's id of what's written
    int bits = 16;           // lossless formats
    int bitrateKbps = 0;     // MP3 and AAC
    QString suffix;          // of the saved file, without the dot
};

// The song decoded for editing: 16-bit samples in a memory-mapped temporary file, as a long song is too big for RAM.
// Only for listening and drawing: saving decodes the file again at full quality.
class EditSource
{
public:
    static constexpr int kPeakFrames = 256; // the loudest sample of so many frames is kept; about 6 ms at 44.1 kHz

    // Blocks, so not on the UI thread. Null with `error` set, or with `error` empty when cancelled.
    static std::shared_ptr<EditSource> open(const QString& path, const std::function<void(double)>& progress,
                                            const std::atomic<bool>& cancelled, QString* error);

    const QString& path() const { return m_path; }
    const EditFormat& format() const { return m_format; }
    int sampleRate() const { return m_sampleRate; }
    int fileChannels() const { return m_fileChannels; }
    int channels() const { return m_channels; } // of samples(): 1 or 2
    qint64 frames() const { return m_frames; }
    qint64 toMs(qint64 frames) const { return frames * 1000 / m_sampleRate; }
    qint64 fromMs(qint64 ms) const { return ms * m_sampleRate / 1000; }
    const qint16* samples() const { return m_samples; } // interleaved

    // The loudest sample in the parts `edit` keeps, before its volume change (over 1 when the song clips).
    float peakOf(const AudioEdit& edit) const;
    // `count` levels: the loudest moment of each slice of [from, to) of the edited song.
    QVector<float> levels(const AudioEdit& edit, qint64 from, qint64 to, int count) const;

    bool fileUnchanged() const; // the file is still the one that was opened

private:
    EditSource() = default;
    void addPeaks(const double* samples, int frames, int channels);
    void finishPeaks();
    float peakBetween(qint64 from, qint64 to) const; // source frames

    QString m_path;
    EditFormat m_format;
    int m_sampleRate = 44100;
    int m_fileChannels = 2;
    int m_channels = 2;
    qint64 m_frames = 0;
    qint64 m_fileSize = 0;
    qint64 m_fileModifiedMs = 0;
    QTemporaryFile m_pcm;
    const qint16* m_samples = nullptr;
    QVector<float> m_peaks;
    QVector<float> m_coarsePeaks; // the loudest of every kCoarse peaks, so a whole audiobook draws quickly
    float m_peakSoFar = 0.0f;
    int m_framesInPeak = 0;
};

// Writes the edited song into a new hidden file in `folder`, with tags, cover and chapters, and reads it back to check.
// Blocks. Returns its path, or empty with `error` set (empty when cancelled) and nothing left behind.
QString RenderEditedSong(const EditSource& source, const AudioEdit& edit, const QString& folder,
                         const std::function<void(double)>& progress, const std::atomic<bool>& cancelled, QString* error);

// Puts `rendered` in place of `original`, which comes back if anything fails.
// False with `error` set: `original` is as it was and `rendered` is gone.
bool ReplaceWithEditedSong(const QString& rendered, const QString& original, QString* error);

// Renames `rendered` to "<original's name> (edited).<suffix>", or "(edited 2)" and so on: never over another file.
// Returns the new path, or empty with `error` set.
QString KeepAsEditedCopy(const QString& rendered, const QString& original, const QString& suffix, QString* error);

}
