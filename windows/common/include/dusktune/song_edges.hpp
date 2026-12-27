#pragma once

#include <QHash>
#include <QObject>
#include <QString>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace dusktune {

// Where a song's sound starts and ends, in seconds; silence outside.
struct SongEdges
{
    double begin = 0.0;
    double end = 0.0; // 0 = unknown
};

// Reads only the start and end, but a long MP3 takes seconds: not on the UI thread.
// Empty for an unreadable or silent file, or when cancelled.
std::optional<SongEdges> FindSongEdges(const QString& path, const std::atomic<bool>& cancel);

// Finds edges in the background and remembers them until the app closes. UI thread only.
class SongEdgeFinder
{
public:
    explicit SongEdgeFinder(std::function<void()> onFound);
    ~SongEdgeFinder();

    SongEdgeFinder(const SongEdgeFinder&) = delete;
    SongEdgeFinder& operator=(const SongEdgeFinder&) = delete;

    void request(const QString& path); // cheap to repeat; a changed file is read again
    std::optional<SongEdges> edges(const QString& path) const;

private:
    struct Entry
    {
        qint64 size = 0;
        qint64 modifiedMs = 0;
        qint64 checkedMs = 0;
        std::optional<SongEdges> edges; // empty: still looking, or nothing to find
    };

    void work();

    std::function<void()> m_onFound;
    QHash<QString, Entry> m_entries;
    QObject m_context; // results still on their way are dropped with it

    std::atomic<bool> m_stop{false};
    std::mutex m_mutex; // guards m_waiting
    std::condition_variable m_wake;
    std::deque<QString> m_waiting;
    std::thread m_thread; // started by the first request
};

}
