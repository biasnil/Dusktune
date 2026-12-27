#pragma once

#include <QPair>
#include <QVector>
#include "dusktune/track_info.hpp"

#include <functional>
#include <optional>

namespace dusktune {

enum class ShuffleMode { Off, Random, Smart };
enum class RepeatMode { Off, All, One };

// What plays next: the list playback started from, with shuffle, repeat and history, and "Playing Next", the tracks
// queued by hand. Those come first, once each, untouched by shuffle and repeat. No audio or UI here.
class PlaybackQueue
{
public:
    // `id` tells two queued copies of the same file apart.
    struct QueuedTrack
    {
        quint64 id = 0;
        TrackInfo track;
    };

    // Hand-queued tracks stay queued.
    void setQueue(const QVector<TrackInfo>& queue, int startIndex);

    // Puts back the queue saved at the last exit. `list` must not be empty.
    void restore(const QVector<TrackInfo>& list, int index, const std::optional<TrackInfo>& currentManual,
                 const QVector<TrackInfo>& playingNext, ShuffleMode shuffle, RepeatMode repeat);

    bool isEmpty() const { return m_queue.isEmpty() && !m_currentManual; }
    int size() const { return m_queue.size(); }
    const TrackInfo& currentTrack() const { return m_currentManual ? *m_currentManual : m_queue[m_queueIndex]; }
    int currentIndex() const { return m_queueIndex; }
    bool isCurrentFromManualQueue() const { return m_currentManual.has_value(); }
    const QVector<TrackInfo>& items() const { return m_queue; }

    // For audiobooks: shuffle and repeat read as Off while this is set, and come back with the next list.
    // Set it before setQueue() / restore().
    void setInOrder(bool inOrder) { m_inOrder = inOrder; }
    bool inOrder() const { return m_inOrder; }

    ShuffleMode shuffleMode() const { return m_inOrder ? ShuffleMode::Off : m_shuffleMode; }
    RepeatMode repeatMode() const { return m_inOrder ? RepeatMode::Off : m_repeatMode; }
    ShuffleMode savedShuffleMode() const { return m_shuffleMode; } // the user's choice, whatever plays now
    RepeatMode savedRepeatMode() const { return m_repeatMode; }
    void cycleShuffleMode();
    void cycleRepeatMode();
    void setShuffleMode(ShuffleMode mode); // callers settle a hand-off first
    void setRepeatMode(RepeatMode mode) { m_repeatMode = mode; }

    // Picks what plays next without switching to it, so a crossfade can preload it. The pick is kept until committed
    // or cancelled. False at the end of the queue; in the shuffle modes, after one queue's worth of tracks.
    bool peekNext();
    bool hasPendingNext() const { return m_pendingManualId != 0 || m_pendingNextIndex >= 0; }
    const TrackInfo& pendingNextTrack() const;

    // Switches to the picked track. Only valid if hasPendingNext().
    void commitPendingNext();

    // Drops the pick, as when a crossfade is aborted.
    void cancelPendingNext();

    // peekNext() and commitPendingNext() in one. False, with nothing changed, at the end.
    bool moveNext();

    // Back through the play history, then one index back if shuffle is off. From a hand-queued track, back to the
    // list's track before it. False if there's nowhere to go.
    bool movePrevious();

    // Builds the Smart shuffle order, starting with `start`; empty = plain random. Harmonic Shuffle sets it.
    using SmartOrderFn = std::function<QVector<int>(const QVector<TrackInfo>& items, int start)>;
    void setSmartOrder(SmartOrderFn fn) { m_smartOrder = std::move(fn); }

    // Rebuilds the Smart order from the current track. No-op in the other modes.
    void reshuffle();

    // Up Next. Settle any hand-off in progress first: these drop the pending pick.

    const QVector<QueuedTrack>& manualQueue() const { return m_manual; }
    void playNext(const QVector<TrackInfo>& tracks);   // to the front
    void addToQueue(const QVector<TrackInfo>& tracks); // to the end
    void removeFromManualQueue(int position);
    void moveInManualQueue(int from, int to);
    void clearManualQueue();
    // The ones before it are dropped.
    void jumpToManual(int position);

    // List indices after the current track, in order. nullopt in Random shuffle, which picks only when needed.
    std::optional<QVector<int>> upcoming(int limit) const;
    // The whole queue in playing order, and the current track's place in it.
    // Random shuffle has no order, so one is made up for what hasn't played.
    QPair<QVector<TrackInfo>, int> playOrder() const;
    void jumpTo(int index);
    void removeAt(int index); // not the current one
    void updateTrack(const TrackInfo& track); // its file was edited: updates every copy of it here

private:
    void resetSmartShuffleFrom(int currentIndex);
    static QVector<int> RandomPermutation(int count);

    QVector<TrackInfo> m_queue;
    int m_queueIndex = -1;
    int m_pendingNextIndex = -1;
    QVector<int> m_history;

    QVector<QueuedTrack> m_manual;
    std::optional<TrackInfo> m_currentManual; // set while a hand-queued track is the current one
    quint64 m_pendingManualId = 0;            // the pending pick is this hand-queued track (0 = none)
    quint64 m_nextManualId = 1;

    ShuffleMode m_shuffleMode = ShuffleMode::Off;
    QVector<int> m_shuffleOrder; // used only in Smart mode
    int m_shufflePos = -1;
    RepeatMode m_repeatMode = RepeatMode::Off;
    bool m_inOrder = false;
    SmartOrderFn m_smartOrder;
};

}
