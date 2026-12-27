#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QVector>

#include <atomic>
#include <memory>

#include "dusktune/genre.hpp"
#include "dusktune/song_analysis.hpp"
#include "dusktune/track_info.hpp"

class QTimer;

namespace dusktune {

// The same as the Android and iOS apps' SongStats.
struct SongStats
{
    int playCount = 0;
    qint64 lastPlayedMs = 0; // epoch ms of the last counted play; 0 = never
    bool loved = false;
    int lyricsOffsetMs = 0;  // + shows the synced lines later
    bool played = false;     // podcast episodes: listened to the end, or marked as played

    bool isEmpty() const { return playCount == 0 && lastPlayedMs == 0 && !loved && lyricsOffsetMs == 0 && !played; }
};

// Per song, by file path: analysis, play counts, Loved, lyrics offsets, resume positions.
// Saved as JSON (analysis.json, songstats.json) a moment after each change, on a background thread.
class SongDataStore : public QObject
{
public:
    explicit SongDataStore(QObject* parent = nullptr);
    ~SongDataStore() override;

    void load();
    void save();    // starts writing any pending changes
    void saveNow(); // waits until they're written (app closing)

    // Null once the audio changed: a replaced file usually has another length.
    const SongAnalysis* analysisFor(const TrackInfo& track) const;
    void storeAnalysis(const QString& path, const SongAnalysis& analysis);
    // The song's audio was edited: its key, BPM and genre are to be found again.
    void forgetAnalysis(const QString& path);
    int analyzedCount(const QVector<TrackInfo>& tracks) const;
    const QHash<QString, SongAnalysis>& allAnalysis() const { return m_analysis; }

    // Long tracks: where playback stopped, in seconds. -1 = none.
    double resumePosition(const QString& path) const { return m_resume.value(path, -1.0); }
    void setResumePosition(const QString& path, double seconds); // < 0 clears it

    SongStats statsFor(const QString& path) const { return m_stats.value(path); }
    const QHash<QString, SongStats>& allStats() const { return m_stats; }
    void recordPlay(const QString& path);
    bool isLoved(const QString& path) const { return m_stats.value(path).loved; }
    void setLoved(const QString& path, bool loved);
    void setLyricsOffset(const QString& path, int offsetMs);
    // Marking an episode played also forgets where it was left.
    void setPlayed(const QString& path, bool played);

    // genre.json: the result for this file and the current model, if there is one.
    // Failed songs aren't retried until the file changes.
    const DetectedGenre* genreFor(const TrackInfo& track) const;
    // The tag, or the detected genre when the tag is empty or "Music"-like (ShownGenre).
    QString shownGenre(const TrackInfo& track) const { return ShownGenre(track.genre, genreFor(track)); }
    void storeGenre(const QString& path, const DetectedGenre& genre);
    int detectedGenreCount(const QVector<TrackInfo>& tracks) const;

private:
    void scheduleSave(int delayMs = 2000);
    void setStats(const QString& path, const SongStats& stats);

    QString m_folder;
    QHash<QString, SongAnalysis> m_analysis;
    QHash<QString, double> m_resume;
    QHash<QString, SongStats> m_stats;
    QHash<QString, DetectedGenre> m_genres;
    bool m_analysisDirty = false;
    bool m_statsDirty = false;
    bool m_genresDirty = false;
    QTimer* m_saveTimer = nullptr;
    QThreadPool m_writer; // one thread: files are written in the order they were saved
};

// Analyzes several songs at a time, each a second or two of CPU; results arrive on the UI thread.
// A port of the iOS LibraryAnalyzer.
class LibraryAnalyzer : public QObject
{
    Q_OBJECT

public:
    explicit LibraryAnalyzer(SongDataStore* store, QObject* parent = nullptr);
    ~LibraryAnalyzer() override;

    bool isRunning() const { return m_total > 0; }
    int done() const { return m_done; }
    int total() const { return m_total; }

    // Only tracks without a current analysis. Emits finished(true) straight away if there are none.
    void start(const QVector<TrackInfo>& tracks);
    void cancel();

signals:
    void progressChanged(int done, int total);
    void finished(bool completed); // completed = ran to the end (not cancelled)

private:
    void onResult(int generation, const TrackInfo& track, std::optional<SongAnalysis> result);

    SongDataStore* m_store;
    QThreadPool* m_pool;
    std::shared_ptr<std::atomic<bool>> m_cancelled;
    int m_generation = 0;
    int m_done = 0;
    int m_total = 0;
};

// Classifies several songs at a time with one loaded model, like the Android app's GenreAnalyzer.
// Results are kept, so stopping costs nothing.
class GenreAnalyzer : public QObject
{
    Q_OBJECT

public:
    explicit GenreAnalyzer(SongDataStore* store, QObject* parent = nullptr);
    ~GenreAnalyzer() override;

    bool isRunning() const { return m_total > 0; }
    int done() const { return m_done; }
    int total() const { return m_total; }

    void start(const QVector<TrackInfo>& tracks); // every track without a result
    void cancel();

signals:
    void progressChanged(int done, int total);
    void finished(bool completed);

private:
    void onResult(int generation, const QString& path, const DetectedGenre& result);

    SongDataStore* m_store;
    QThreadPool* m_pool;
    std::shared_ptr<std::atomic<bool>> m_cancelled;
    int m_generation = 0;
    int m_done = 0;
    int m_total = 0;
};

}
