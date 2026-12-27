#include "dusktune/player_window.hpp"

#include <QBuffer>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStackedWidget>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>
#include <utility>

#include "dusktune/audiobooks_page.hpp"
#include "dusktune/ffmpeg_audio.hpp"
#include "dusktune/sync/sync_page.hpp"
#include "dusktune/sync/sync_player.hpp"
#include "dusktune/sync/sync_service.hpp"
#include "dusktune/widgets/clickable_widget.hpp"
#include "dusktune/windows_integration.hpp"

// Sync's side of the player: the phone controls this PC, this PC controls the phone, and Play on.
namespace dusktune {

namespace {

constexpr float kBackToStartSeconds = 3.0f; // Previous from the phone, further in than this: to the start (rule 62)
constexpr qint64 kNearEndMs = 15000;

// Crops before scaling, or 1024 x 1 would become half a gigabyte.
QPixmap SquareCover(const QPixmap& cover, int size, qreal radius)
{
    const int side = qMin(cover.width(), cover.height());
    const QPixmap square = cover.copy((cover.width() - side) / 2, (cover.height() - side) / 2, side, side);
    return theme::roundedPixmap(square.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), radius);
}

QString MenuText(QString text)
{
    return text.replace('&', QLatin1String("&&"));
}

}

struct PlayerWindow::SyncSide : sync::LocalPlayer
{
    explicit SyncSide(PlayerWindow& window) : w(window) {}

    // While one of these lives, the window's functions act on this PC's player.
    struct Direct
    {
        explicit Direct(SyncSide& side) : side(side), before(side.direct) { side.direct = true; }
        ~Direct() { side.direct = before; }
        SyncSide& side;
        bool before;
    };

    // The user's own queue while this PC plays the phone's songs.
    struct OwnQueue
    {
        PlaybackQueue queue;
        QString context;
        float position = 0.0f;
        QString countedPath;
        bool finishing = false; // the connection was lost: it comes back after this song
        bool nearEnd = false;   // of the leader's song; the engine's own position is back near 0 once it ran out
    };

    sync::LocalState state() const override;
    qint64 positionMs() const override { return static_cast<qint64>(w.m_engine.cursorSeconds() * 1000.0f); }
    void play() override;
    void pause() override;
    void next() override;
    void previous() override;
    void seekTo(qint64 positionMs) override;
    void setVolume(int percent) override;
    void setShuffle(ShuffleMode mode) override;
    void setRepeat(RepeatMode mode) override;
    bool canShare(const QString& path) const override;
    bool canOpen(const QString& path) const override;
    bool open(const QStringList& paths, int index, qint64 positionMs, bool play) override;
    QPair<QStringList, int> playOrder() const override;
    void continueWith(const QString& path, qint64 positionMs, bool play) override;
    void setLeading(bool on) override;
    void startFollowing() override;
    void followSong(const QString& path, qint64 positionMs, bool play) override;
    void followPause(std::optional<qint64> positionMs) override;
    void followModes(ShuffleMode shuffle, RepeatMode repeat) override;
    void endFollowing(bool finishSong) override;

    void giveQueueBack(bool load);
    void readIds();
    bool showsOther() const { return player->target() == sync::PlayTarget::There || player->isQuietFollower(); }
    bool sends() const { return !direct && player->sendsButtons(); }

    void changed();
    QString songKey() const { return player->other().title + '\n' + player->other().artist + '\n' + player->other().e + (player->other().live ? "\n" : ""); }
    void useVolumeOf(bool phone);
    void showProgress();
    void showLocal();
    void showPlayingOn();
    void notice(sync::PlayerNotice what, const QString& text);
    QString songTitle(const QString& path) const;
    void askToCopy(const QString& path);
    void sleepThere();

    PlayerWindow& w;
    std::unique_ptr<sync::SyncPlayer> player;
    bool direct = false;
    bool leading = false;
    std::optional<OwnQueue> own;

    QVector<TrackInfo> idsFor; // the songs the ids below are for: shares the library's list until that changes
    QHash<QString, QString> pathToId;
    QHash<QString, QString> idToPath;

    bool shown = false;       // the bars show the phone's player
    bool phoneVolume = false; // the volume sliders are the phone's
    bool movingSliders = false;
    int pcVolume = 100;
    int pcVolumeBeforeMute = 100;
    QPixmap cover; // of the phone's song
    QByteArray coverBytes;
    QString shownSong; // what the bars show of it, to redraw only on a change
    QString sleepSong;
    qint64 sleepSongLeftMs = 0;
};

// This PC's player, for the phone

sync::LocalState PlayerWindow::SyncSide::state() const
{
    sync::LocalState now;
    now.volume = w.ownVolume();
    now.shuffle = w.m_queue.shuffleMode();
    now.repeat = w.m_queue.repeatMode();
    if (w.m_queue.isEmpty() || !w.m_engine.isLoaded())
    {
        return now;
    }
    const TrackInfo& track = w.m_queue.currentTrack();
    now.path = track.path;
    now.title = track.title.isEmpty() ? QFileInfo(track.path).completeBaseName() : track.title;
    now.artist = track.artist;
    now.playing = w.m_engine.isPlaying();
    now.live = w.m_engine.isLive();
    if (now.live && !w.m_lastStreamTitle.isEmpty())
    {
        now.artist = now.title;
        now.title = w.m_lastStreamTitle;
    }
    now.shareable = canShare(track.path);
    now.durMs = now.live ? 0 : static_cast<qint64>(w.m_engine.lengthSeconds() * 1000.0f);
    now.rate = w.m_engine.activePitch();
    const std::optional<QVector<int>> upcoming = w.m_queue.upcoming(1); // nothing: a random pick
    now.hasNext = !own && (!w.m_queue.manualQueue().isEmpty() || !upcoming || !upcoming->isEmpty()
                           || (w.m_queue.repeatMode() == RepeatMode::All && w.m_queue.size() > 1));
    return now;
}

void PlayerWindow::SyncSide::play()
{
    if (!w.m_engine.isLoaded() || w.m_engine.isPlaying())
    {
        return;
    }
    const Direct here(*this);
    w.play();
}

void PlayerWindow::SyncSide::pause()
{
    if (!w.m_engine.isLoaded() || !w.m_engine.isPlaying())
    {
        return;
    }
    const Direct here(*this);
    w.pause();
}

void PlayerWindow::SyncSide::next()
{
    const Direct here(*this);
    w.next(false);
}

void PlayerWindow::SyncSide::previous()
{
    if (w.m_queue.isEmpty() || !w.m_engine.isLoaded())
    {
        return;
    }
    const Direct here(*this);
    if (w.m_queue.inOrder()) // a book has its own steps, by chapter
    {
        w.previous();
        return;
    }
    const TrackInfo before = w.m_queue.currentTrack();
    const float start = w.trackBegin(before);
    if (w.m_engine.cursorSeconds() <= start + kBackToStartSeconds)
    {
        const int index = w.m_queue.currentIndex();
        const bool manual = w.m_queue.isCurrentFromManualQueue();
        w.previous();
        if (w.m_queue.currentIndex() != index || w.m_queue.isCurrentFromManualQueue() != manual)
        {
            return;
        }
    }
    w.seekTo(start);
}

void PlayerWindow::SyncSide::seekTo(qint64 positionMs)
{
    if (!w.m_engine.isLoaded())
    {
        return;
    }
    const Direct here(*this);
    w.seekTo(positionMs / 1000.0f);
}

void PlayerWindow::SyncSide::setVolume(int percent)
{
    if (phoneVolume)
    {
        pcVolume = percent; // the slider is the phone's now
        w.applyVolume();
        return;
    }
    w.m_volumeSlider->setValue(percent);
}

void PlayerWindow::SyncSide::setShuffle(ShuffleMode mode)
{
    if (w.m_queue.inOrder() || mode == w.m_queue.shuffleMode())
    {
        return;
    }
    w.settleHandOff(); // the next pick depends on the mode
    w.m_queue.setShuffleMode(mode);
    w.updateShuffleRepeatLabels();
    w.refreshUpNext();
}

void PlayerWindow::SyncSide::setRepeat(RepeatMode mode)
{
    if (w.m_queue.inOrder() || mode == w.m_queue.repeatMode())
    {
        return;
    }
    w.settleHandOff();
    w.m_queue.setRepeatMode(mode);
    w.updateShuffleRepeatLabels();
    w.refreshUpNext();
}

bool PlayerWindow::SyncSide::canShare(const QString& path) const
{
    return !path.isEmpty() && !IsStreamUrl(path) && !w.isPodcast(path) && !IsInAudiobooks(path);
}

bool PlayerWindow::SyncSide::canOpen(const QString& path) const
{
    if (!QFileInfo(path).isFile())
    {
        return false;
    }
    ma_data_source* source = OpenFfmpegAudio(path);
    CloseFfmpegAudio(source);
    return source != nullptr;
}

bool PlayerWindow::SyncSide::open(const QStringList& paths, int index, qint64 positionMs, bool play)
{
    const Direct here(*this);
    if (own)
    {
        giveQueueBack(false);
    }
    w.rememberLongTrackPosition(); // the track being left, while the queue still points at it
    w.abortCrossfade();
    w.m_queue.clearManualQueue();
    w.m_queueContext = player->phoneName();
    w.m_queue.setInOrder(false);
    w.m_queue.setShuffleMode(ShuffleMode::Off); // they come in play order
    w.m_queue.setQueue(w.m_library.buildQueueFromPaths(paths), index);
    w.updateShuffleRepeatLabels();
    const bool loaded = w.loadTrack(w.m_queue.currentTrack(), play, positionMs / 1000.0f);
    w.updatePlayingFrom();
    return loaded;
}

QPair<QStringList, int> PlayerWindow::SyncSide::playOrder() const
{
    const auto [tracks, index] = w.m_queue.playOrder();
    QStringList paths;
    paths.reserve(tracks.size());
    for (const TrackInfo& track : tracks)
    {
        paths << track.path;
    }
    return {paths, index};
}

void PlayerWindow::SyncSide::continueWith(const QString& path, qint64 positionMs, bool play)
{
    const Direct here(*this);
    if (own)
    {
        giveQueueBack(false);
    }
    w.rememberLongTrackPosition();
    w.abortCrossfade();
    const float position = positionMs / 1000.0f;
    int found = -1;
    if (!w.m_queue.isEmpty() && w.m_queue.currentTrack().path != path)
    {
        const QVector<TrackInfo>& items = w.m_queue.items();
        for (int i = 1; i <= items.size() && found < 0; ++i) // what comes next first
        {
            const int at = (w.m_queue.currentIndex() + i) % items.size();
            found = items[at].path == path ? at : -1;
        }
        if (found >= 0)
        {
            w.m_queue.jumpTo(found);
        }
    }
    if (w.m_queue.isEmpty() || w.m_queue.currentTrack().path != path)
    {
        w.m_queueContext = player->phoneName();
        w.m_queue.setInOrder(false);
        w.m_queue.setQueue({w.m_library.findTrackInfo(path)}, 0);
        w.updateShuffleRepeatLabels();
    }
    w.loadTrack(w.m_queue.currentTrack(), play, position);
    w.updatePlayingFrom();
    w.refreshUpNext();
}

void PlayerWindow::SyncSide::setLeading(bool on)
{
    if (leading == on)
    {
        return;
    }
    if (on && own && !w.m_queue.isEmpty()) // the phone's song, still playing to its end, becomes this PC's own
    {
        const QString path = w.m_queue.currentTrack().path;
        continueWith(path, positionMs(), w.m_engine.isPlaying());
    }
    leading = on;
    if (on)
    {
        w.m_engine.setActivePitch(1.0f);
    }
}

// Following the phone

void PlayerWindow::SyncSide::startFollowing()
{
    if (own)
    {
        own->finishing = false;
        followPause(std::nullopt); // the last connection's song: the leader says what plays now
        return;
    }
    const Direct here(*this);
    w.rememberLongTrackPosition();
    w.abortCrossfade();
    ++w.m_streamOpenGeneration; // a station still connecting isn't wanted now
    w.clearAbRepeat();
    own = OwnQueue{w.m_queue, w.m_queueContext, w.m_engine.isLoaded() ? w.m_engine.cursorSeconds() : 0.0f, w.m_countedPath, false, false};
    w.m_engine.unload();
    w.m_queue = PlaybackQueue();
    w.m_queueContext = player->phoneName();
    w.m_abButton->setEnabled(false);
    w.refreshUpNext();
}

void PlayerWindow::SyncSide::followSong(const QString& path, qint64 positionMs, bool play)
{
    if (!own)
    {
        return;
    }
    const bool nearEnd = std::exchange(own->nearEnd, false);
    const Direct here(*this);
    const float position = positionMs / 1000.0f;
    if (!w.m_queue.isEmpty() && w.m_queue.currentTrack().path == path && w.m_engine.isLoaded())
    {
        if (!play)
        {
            w.m_engine.pause();
        }
        w.seekTo(position);
        if (play)
        {
            w.m_engine.play();
        }
        w.updatePlayPauseIcons();
        return;
    }
    // "End of track" on this PC's sleep timer: the leader moves on a little before this one gets there.
    const bool sleep = w.m_sleepMinutes == -1 && w.m_engine.isLoaded()
        && (nearEnd || (w.m_engine.lengthSeconds() - w.m_engine.cursorSeconds()) * 1000.0f < kNearEndMs);
    w.m_queue.setInOrder(false);
    w.m_queue.setQueue({w.m_library.findTrackInfo(path)}, 0);
    w.loadTrack(w.m_queue.currentTrack(), play && !sleep, position);
    if (sleep)
    {
        w.setSleepTimer(0);
        player->userPause(); // on both
    }
}

void PlayerWindow::SyncSide::followPause(std::optional<qint64> positionMs)
{
    if (!own || !w.m_engine.isLoaded())
    {
        return;
    }
    const Direct here(*this);
    w.m_engine.pause();
    if (positionMs)
    {
        own->nearEnd = false;
        w.seekTo(*positionMs / 1000.0f);
    }
    w.updatePlayPauseIcons();
}

void PlayerWindow::SyncSide::followModes(ShuffleMode shuffle, RepeatMode repeat)
{
    if (!own || (w.m_queue.shuffleMode() == shuffle && w.m_queue.repeatMode() == repeat))
    {
        return;
    }
    w.m_queue.setShuffleMode(shuffle); // for the buttons: nothing here goes on by itself
    w.m_queue.setRepeatMode(repeat);
    w.updateShuffleRepeatLabels();
}

void PlayerWindow::SyncSide::endFollowing(bool finishSong)
{
    if (!own)
    {
        return;
    }
    if (finishSong && w.m_engine.isPlaying())
    {
        own->finishing = true;
        return;
    }
    giveQueueBack(true);
}

// With `load`, its song too: paused where it was.
void PlayerWindow::SyncSide::giveQueueBack(bool load)
{
    const Direct here(*this);
    const OwnQueue mine = std::move(*own);
    own.reset();
    w.m_engine.unload();
    w.m_queue = mine.queue;
    w.m_queueContext = mine.context;
    w.m_abButton->setEnabled(true);
    w.updateShuffleRepeatLabels();
    if (!load)
    {
        return;
    }
    if (w.m_queue.isEmpty())
    {
        if (!shown)
        {
            showLocal();
        }
        return;
    }
    w.loadTrack(w.m_queue.currentTrack(), false, mine.position);
    w.m_countedPath = mine.countedPath; // the same play goes on
    w.updatePlayingFrom();
}

void PlayerWindow::SyncSide::readIds()
{
    const QVector<TrackInfo>& songs = w.m_library.tracks();
    if (!pathToId.isEmpty() && idsFor.constData() == songs.constData() && idsFor.size() == songs.size())
    {
        return;
    }
    idsFor = songs;
    pathToId.clear();
    idToPath.clear();
    pathToId.reserve(songs.size());
    idToPath.reserve(songs.size());
    for (const TrackInfo& song : songs)
    {
        const QString id = w.m_sync->store().entryId(song.path);
        if (!id.isEmpty())
        {
            pathToId.insert(song.path, id);
            idToPath.insert(id, song.path);
        }
    }
}

// The user's buttons

bool PlayerWindow::syncToggle()
{
    if (!m_syncSide || !m_syncSide->sends())
    {
        return false;
    }
    m_syncSide->player->userToggle();
    updatePlayPauseIcons();
    return true;
}

bool PlayerWindow::syncPlay()
{
    if (!m_syncSide || !m_syncSide->sends())
    {
        return false;
    }
    m_syncSide->player->userPlay();
    return true;
}

bool PlayerWindow::syncPause()
{
    if (!m_syncSide || !m_syncSide->sends())
    {
        return false;
    }
    m_syncSide->player->userPause();
    return true;
}

bool PlayerWindow::syncNext(bool fromAutoAdvance)
{
    if (!m_syncSide || m_syncSide->direct)
    {
        return false;
    }
    if (fromAutoAdvance)
    {
        return m_syncSide->own.has_value();
    }
    if (m_syncSide->sends())
    {
        m_syncSide->player->userNext();
        return true;
    }
    if (m_syncSide->own) // the phone is gone and its last song still plays: on to the user's own
    {
        m_syncSide->giveQueueBack(true);
        m_syncSide->play();
        return true;
    }
    return false;
}

bool PlayerWindow::syncPrevious()
{
    if (!m_syncSide || m_syncSide->direct)
    {
        return false;
    }
    if (m_syncSide->sends())
    {
        m_syncSide->player->userPrevious();
        return true;
    }
    if (m_syncSide->own)
    {
        m_syncSide->seekTo(0);
        return true;
    }
    return false;
}

bool PlayerWindow::syncSeek(float seconds)
{
    if (!m_syncSide || !m_syncSide->sends())
    {
        return false;
    }
    m_syncSide->player->userSeek(static_cast<qint64>(seconds * 1000.0f));
    return true;
}

bool PlayerWindow::syncSeekBy(float deltaSeconds)
{
    if (!syncShowsOther() || !m_syncSide->sends())
    {
        return false;
    }
    if (!m_syncSide->player->other().live)
    {
        m_syncSide->player->userSeek(m_syncSide->player->otherPositionMs() + static_cast<qint64>(deltaSeconds * 1000.0f));
    }
    return true;
}

bool PlayerWindow::syncCycleShuffle()
{
    if (!m_syncSide || !m_syncSide->sends())
    {
        return false;
    }
    m_syncSide->player->userCycleShuffle();
    updateShuffleRepeatLabels(); // the click toggled the button
    return true;
}

bool PlayerWindow::syncCycleRepeat()
{
    if (!m_syncSide || !m_syncSide->sends())
    {
        return false;
    }
    m_syncSide->player->userCycleRepeat();
    updateShuffleRepeatLabels();
    return true;
}

bool PlayerWindow::syncChose(const QVector<TrackInfo>& queue, int index)
{
    if (!m_syncSide || m_syncSide->direct)
    {
        return false;
    }
    if (m_syncSide->player->isFollowing())
    {
        QStringList paths;
        paths.reserve(queue.size());
        for (const TrackInfo& track : queue)
        {
            paths << track.path;
        }
        return m_syncSide->player->userChose(paths, qBound(0, index, static_cast<int>(queue.size()) - 1));
    }
    if (m_syncSide->own)
    {
        m_syncSide->giveQueueBack(false);
    }
    return false;
}

bool PlayerWindow::syncSendsButtons() const
{
    return m_syncSide && m_syncSide->sends();
}

void PlayerWindow::syncVolumeMoved()
{
    if (m_syncSide && m_syncSide->phoneVolume && !m_syncSide->movingSliders
        && m_volumeSlider->value() != qMin(100, m_syncSide->player->other().volume))
    {
        m_syncSide->player->userVolume(m_volumeSlider->value());
    }
}

bool PlayerWindow::syncHandsOver(const TrackInfo& info) const
{
    return m_syncSide && !m_syncSide->direct && m_syncSide->player->handsOver(info.path);
}

void PlayerWindow::syncHandOver()
{
    m_syncSide->player->handOverChosen();
}

void PlayerWindow::syncMoved()
{
    if (m_syncSide)
    {
        m_syncSide->player->localChanged(true);
    }
}

bool PlayerWindow::syncFollowTick()
{
    if (!m_syncSide || !m_syncSide->own)
    {
        return false;
    }
    if (m_syncSide->own->finishing && m_engine.isAtEnd())
    {
        m_syncSide->giveQueueBack(true);
    }
    else if ((m_engine.lengthSeconds() - m_engine.cursorSeconds()) * 1000.0f < kNearEndMs)
    {
        m_syncSide->own->nearEnd = true;
    }
    return true;
}

bool PlayerWindow::syncLeading() const
{
    return m_syncSide && m_syncSide->leading;
}

bool PlayerWindow::syncQuiet() const
{
    return m_syncSide && m_syncSide->direct;
}

bool PlayerWindow::syncShowsOther() const
{
    return m_syncSide && m_syncSide->shown;
}

void PlayerWindow::syncBeforeExit()
{
    if (m_syncSide && m_syncSide->own)
    {
        const bool radio = !m_syncSide->own->queue.isEmpty() && IsStreamUrl(m_syncSide->own->queue.currentTrack().path);
        m_syncSide->giveQueueBack(!radio); // nothing connects now
    }
}

bool PlayerWindow::isSounding() const
{
    if (syncShowsOther())
    {
        return m_syncSide->player->isConnected() && m_syncSide->player->other().playing;
    }
    return m_engine.isPlaying();
}

int PlayerWindow::ownVolume() const
{
    return m_syncSide && m_syncSide->phoneVolume ? m_syncSide->pcVolume : m_volumeSlider->value();
}

PlaybackQueue& PlayerWindow::userQueue()
{
    return m_syncSide && m_syncSide->own ? m_syncSide->own->queue : m_queue;
}

ShuffleMode PlayerWindow::shownShuffleMode() const
{
    return syncShowsOther() ? m_syncSide->player->other().shuffle : m_queue.shuffleMode();
}

RepeatMode PlayerWindow::shownRepeatMode() const
{
    return syncShowsOther() ? m_syncSide->player->other().repeat : m_queue.repeatMode();
}

QString PlayerWindow::shownPath() const
{
    if (syncShowsOther())
    {
        return m_syncSide->player->otherPath();
    }
    return !m_queue.isEmpty() && m_engine.isLoaded() ? m_queue.currentTrack().path : QString();
}

// What the bars show

bool PlayerWindow::syncTick()
{
    if (!m_syncSide || !m_syncSide->player->isPaired())
    {
        return false;
    }
    m_syncSide->player->tick();
    if (!m_syncSide->shown)
    {
        return false;
    }
    m_syncSide->showProgress();
    m_syncSide->sleepThere();
    return true;
}

// The sleep timer while the music plays on the phone.
void PlayerWindow::SyncSide::sleepThere()
{
    const QString song = player->other().e + '\n' + player->other().title;
    const bool ended = song != sleepSong && sleepSongLeftMs < kNearEndMs / 5; // it ran out, nobody skipped it
    if (w.m_sleepMinutes == -1 && !sleepSong.isEmpty() && ended)
    {
        player->userPause();
        w.setSleepTimer(0);
    }
    else if (w.m_sleepMinutes > 0 && w.m_sleepDeadlineMs <= QDateTime::currentMSecsSinceEpoch())
    {
        if (player->other().playing)
        {
            player->userPause();
        }
        w.setSleepTimer(0);
    }
    sleepSong = song;
    sleepSongLeftMs = player->other().durMs > 0 ? player->other().durMs - player->otherPositionMs() : kNearEndMs;
}

void PlayerWindow::SyncSide::changed()
{
    const bool nowShown = showsOther();
    const bool there = player->target() == sync::PlayTarget::There;
    if (nowShown != shown)
    {
        shown = nowShown;
        shownSong.clear();
        sleepSong.clear();
        if (!shown)
        {
            useVolumeOf(false);
            showLocal();
        }
        w.updatePlayingFrom();
        w.updatePlayingMarks();
    }
    useVolumeOf(there);
    if (shown)
    {
        if (songKey() != shownSong) // not for every state: the covers are scaled each time
        {
            w.syncShowOther();
        }
        showProgress();
    }
    w.updatePlayPauseIcons();
    w.updateShuffleRepeatLabels();
    showPlayingOn();
    w.updatePlayOnButtons();
}

void PlayerWindow::SyncSide::useVolumeOf(bool phone)
{
    movingSliders = true;
    if (phone && !phoneVolume)
    {
        pcVolume = w.m_volumeSlider->value();
        pcVolumeBeforeMute = w.m_volumeBeforeMute;
        phoneVolume = true;
        w.m_volumeSlider->setRange(0, 100); // over 100 is cut there
        w.m_bigVolumeSlider->setRange(0, 100);
        w.m_volumeBeforeMute = 0;
    }
    else if (!phone && phoneVolume)
    {
        w.m_volumeSlider->setRange(0, 200);
        w.m_bigVolumeSlider->setRange(0, 200);
        phoneVolume = false;
        w.m_volumeSlider->setValue(pcVolume);
        w.m_volumeBeforeMute = pcVolumeBeforeMute;
        w.applyVolume();
    }
    if (phoneVolume && !w.m_volumeSlider->isSliderDown() && !w.m_bigVolumeSlider->isSliderDown())
    {
        w.m_volumeSlider->setValue(qMin(100, player->other().volume)); // the big one follows it
    }
    movingSliders = false;
}

void PlayerWindow::syncShowOther()
{
    if (!syncShowsOther())
    {
        return;
    }
    SyncSide& side = *m_syncSide;
    const sync::OtherPlayer& other = side.player->other();
    const bool nothing = other.title.isEmpty() && other.durMs == 0 && !other.live;
    const QString title = nothing ? tr("Nothing is playing") : other.title;
    const bool here = side.player->isQuietFollower();

    const QString song = side.songKey();
    if (song != side.shownSong) // only then: the long title would start to scroll again each time
    {
        side.shownSong = song;
        resetTitleMarquee(title);
        setLyricsPlaceholder(here ? tr("This PC doesn't have this song.") : tr("Lyrics show here when the music plays on this PC."));
        updatePlayingMarks();
    }
    else if (m_titleMarqueeFullText != title)
    {
        resetTitleMarquee(title); // this PC's own song was loaded meanwhile
    }
    m_miniTitleFullText = title;
    applyElidedMiniTitle();
    m_formatLabel->setText(other.artist);
    m_formatLabel->setToolTip(QString());
    m_bigSubtitleLabel->setText(other.artist);
    m_bigFormatLabel->clear();

    if (side.cover.isNull())
    {
        const theme::Icon mark = other.live ? theme::Icon::Radio : theme::Icon::Track;
        m_coverArtLabel->setAlignment(Qt::AlignCenter);
        m_coverArtLabel->setPixmap(theme::generatedArt(title, m_coverArtLabel->width(), 6, mark));
        m_bigCoverArtLabel->setPixmap(theme::generatedArt(title, 340, 14, mark));
    }
    else
    {
        m_coverArtLabel->setPixmap(SquareCover(side.cover, m_coverArtLabel->width(), 6));
        m_bigCoverArtLabel->setPixmap(SquareCover(side.cover, 340, 14));
    }
    updateAmbientBackground(side.coverBytes, title);
    m_coverStack->setCurrentIndex(0); // the visualizer shows this PC's sound

    // What only this PC's own songs have.
    for (QWidget* widget : std::initializer_list<QWidget*>{m_loveButton, m_miniLoveButton, m_abButton, m_chaptersButton, m_bookmarkButton, m_upNextCard})
    {
        widget->hide();
    }
    if (m_tray)
    {
        m_tray->setToolTip(other.artist.isEmpty() ? title : title + QStringLiteral(" — ") + other.artist);
    }
    if (m_windowsMedia)
    {
        m_windowsMedia->setTrack(title, other.artist, QString(), side.coverBytes);
        m_windowsMedia->setPlaybackState(!nothing, isSounding());
    }
}

void PlayerWindow::SyncSide::showProgress()
{
    const sync::OtherPlayer& other = player->other();
    const bool connected = player->isConnected();
    const int position = static_cast<int>(player->otherPositionMs() / 1000);
    const int length = static_cast<int>(other.durMs / 1000);
    if (!w.m_seeking)
    {
        for (QSlider* slider : {w.m_seekSlider, w.m_bigSeekSlider})
        {
            const QSignalBlocker quiet(slider);
            slider->setRange(0, length);
            slider->setValue(position);
        }
    }
    const QString elapsed = FormatDuration(position);
    const QString total = other.live ? PlayerWindow::tr("LIVE") : FormatDuration(length);
    w.m_timeLabel->setText(elapsed);
    w.m_bigTimeLabel->setText(elapsed);
    w.m_durationLabel->setText(total);
    w.m_bigDurationLabel->setText(total);
    w.fitTimeLabels();
    if (w.m_windowsMedia)
    {
        w.m_windowsMedia->setProgress(position, length);
    }

    const bool something = connected && (!other.title.isEmpty() || length > 0);
    const auto enable = [](std::initializer_list<QWidget*> widgets, bool on) {
        for (QWidget* widget : widgets)
        {
            widget->setEnabled(on);
        }
    };
    enable({w.m_playButton, w.m_bigPlayButton}, something);
    enable({w.m_prevButton, w.m_bigPrevButton}, something && other.hasPrevious);
    enable({w.m_nextButton, w.m_bigNextButton}, something && other.hasNext);
    enable({w.m_seekSlider, w.m_bigSeekSlider}, something && !other.live && length > 0);
    showPlayingOn();
}

// This PC's own song again.
void PlayerWindow::SyncSide::showLocal()
{
    w.m_upNextCard->show();
    w.updateVisualizerActive();
    w.m_coverStack->setCurrentIndex(w.m_visualizerOn ? 1 : 0);
    const bool loaded = !w.m_queue.isEmpty() && w.m_engine.isLoaded();
    if (loaded)
    {
        const bool live = w.m_engine.isLive();
        w.updateNowPlayingUi(w.m_queue.currentTrack());
        w.m_seekSlider->setRange(0, static_cast<int>(w.m_engine.lengthSeconds()));
        w.setControlsEnabled(true);
        w.m_seekSlider->setEnabled(!live);
        w.m_bigSeekSlider->setEnabled(!live);
        return;
    }
    const QString title = PlayerWindow::tr("No file loaded");
    w.m_miniTitleFullText = title;
    w.applyElidedMiniTitle();
    w.resetTitleMarquee(title);
    w.m_formatLabel->setText(PlayerWindow::tr("Pick a song to start"));
    w.m_bigSubtitleLabel->clear();
    w.m_bigFormatLabel->clear();
    w.showCoverPlaceholders();
    w.updateAmbientBackground({}, QString());
    w.setLyricsPlaceholder(QString());
    for (QSlider* slider : {w.m_seekSlider, w.m_bigSeekSlider})
    {
        const QSignalBlocker quiet(slider);
        slider->setRange(0, 0);
    }
    for (QLabel* label : {w.m_timeLabel, w.m_bigTimeLabel, w.m_durationLabel, w.m_bigDurationLabel})
    {
        label->setText(QStringLiteral("0:00"));
    }
    w.updateBookUi();
    w.updateLoveButton();
    w.updatePlayingFrom();
    w.updatePlayingMarks();
    w.refreshUpNext();
    w.setControlsEnabled(false);
    if (w.m_tray)
    {
        w.m_tray->setToolTip(QStringLiteral("Dusktune"));
    }
}

// Hidden while the music only plays here.
void PlayerWindow::SyncSide::showPlayingOn()
{
    const bool there = player->target() == sync::PlayTarget::There || player->isQuietFollower();
    const bool lost = there && !player->isConnected();
    const QString text = lost  ? PlayerWindow::tr("%1 isn't connected").arg(player->phoneName())
        : there                ? PlayerWindow::tr("Playing on %1").arg(player->phoneName())
        : player->target() == sync::PlayTarget::Both ? PlayerWindow::tr("Playing on both")
                                                     : QString();
    w.m_playingOnLabel->setVisible(!text.isEmpty());
    const QString fitted = w.m_playingOnLabel->fontMetrics().elidedText(text, Qt::ElideRight, qMax(40, w.m_titleLabel->width()));
    if (w.m_playingOnLabel->text() != fitted)
    {
        w.m_playingOnLabel->setText(fitted);
        w.m_playingOnLabel->setAccessibleName(text);
        w.updatePlayingFrom();
    }
}

bool PlayerWindow::syncPlayingFrom()
{
    if (!m_syncSide || m_syncSide->player->target() == sync::PlayTarget::Here)
    {
        return false;
    }
    const sync::SyncPlayer& player = *m_syncSide->player;
    m_playingFromCaption->setText(!syncShowsOther()       ? tr("PLAYING ON THIS PC AND")
                                  : player.isConnected() ? tr("PLAYING ON")
                                                         : tr("NOT CONNECTED"));
    // 40 wide characters don't fit between the buttons of a small window.
    m_playingFromName->setText(m_playingFromName->fontMetrics().elidedText(player.phoneName(), Qt::ElideRight, 430));
    m_playingFromName->setVisible(true);
    return true;
}

// Play on

void PlayerWindow::updatePlayOnButtons()
{
    const bool paired = m_syncSide->player->isPaired();
    const bool away = m_syncSide->player->target() != sync::PlayTarget::Here;
    m_playOnButton->setChecked(away);
    m_bigPlayOnButton->setChecked(away);
    if (m_playOnButton->isHidden() != paired)
    {
        return;
    }
    m_playOnButton->setVisible(paired);
    m_bigPlayOnButton->setVisible(paired);
    // Both sides of Now Playing's top row the same width, so the middle is centered.
    const int buttons = paired ? 6 : 5;
    m_bigPlayOnButton->parentWidget()->setFixedWidth(buttons * 38 + (buttons - 1) * 4);
    m_backButton->parentWidget()->setFixedWidth(buttons * 38 + (buttons - 1) * 4);
    fitBarsToWindow();
}

void PlayerWindow::showPlayOnMenu(QWidget* anchor)
{
    updatePlayOnButtons(); // the click toggled the button
    sync::SyncPlayer* player = m_syncSide->player.get();
    const sync::PlayTarget target = player->target();
    const sync::LocalState here = m_syncSide->state();
    const bool musicOnly = !here.path.isEmpty() && !here.shareable && target == sync::PlayTarget::Here;

    QMenu menu(this);
    menu.setObjectName("PlayOnMenu");
    menu.setAccessibleName(tr("Play on"));
    const auto add = [&](const QString& text, sync::PlayTarget choice, bool enabled) {
        QAction* action = menu.addAction(text, this, [player, choice]() { player->setTarget(choice); });
        action->setCheckable(true);
        action->setChecked(target == choice);
        action->setEnabled(enabled);
    };
    add(tr("This PC"), sync::PlayTarget::Here, true);
    // Paused here, the phone can still be controlled.
    add(MenuText(player->phoneName()), sync::PlayTarget::There, player->isConnected() && (!musicOnly || !here.playing));
    add(tr("Both"), sync::PlayTarget::Both, player->isConnected() && !musicOnly);
    const QString why = !player->isConnected() ? tr("Open Dusktune on your phone")
                        : musicOnly            ? tr("Podcasts, audiobooks and radio play only on this PC")
                                               : QString();
    if (!why.isEmpty())
    {
        menu.addSeparator();
        menu.addAction(why)->setEnabled(false);
    }
    // Above the player bar's button, below Now Playing's.
    const QSize size = menu.sizeHint();
    menu.exec(anchor == m_playOnButton ? anchor->mapToGlobal(QPoint(anchor->width() - size.width(), -size.height() - 6))
                                       : anchor->mapToGlobal(QPoint(anchor->width() - size.width(), anchor->height() + 4)));
}

// A message is one line: a long song or phone name would push it out of the window.
static QString ShortName(const QWidget& w, const QString& name)
{
    return w.fontMetrics().elidedText(name.simplified(), Qt::ElideRight, 240);
}

void PlayerWindow::SyncSide::notice(sync::PlayerNotice what, const QString& text)
{
    const QString phone = ShortName(w, player->phoneName());
    switch (what)
    {
        case sync::PlayerNotice::DidNotWork:
            w.showToast(PlayerWindow::tr("That didn't work. Try again."));
            break;
        case sync::PlayerNotice::NotAllowed:
            w.showToast(PlayerWindow::tr("%1 doesn't allow this. Turn on control from the other device on its Sync page.").arg(phone));
            break;
        case sync::PlayerNotice::NotConnected:
            w.showToast(PlayerWindow::tr("%1 isn't connected. Open Dusktune on your phone.").arg(phone));
            break;
        case sync::PlayerNotice::NothingToPlay:
            w.showToast(PlayerWindow::tr("Play a song first."));
            break;
        case sync::PlayerNotice::MusicOnly:
            w.showToast(PlayerWindow::tr("Podcasts, audiobooks and radio play only on this PC."));
            break;
        case sync::PlayerNotice::NeedsUpdate:
            w.showToast(PlayerWindow::tr("Dusktune on %1 needs an update for this.").arg(phone));
            break;
        case sync::PlayerNotice::SongMissing:
            readIds();
            if (!pathToId.contains(text)) // hidden, or not in the library: Sync doesn't copy those
            {
                w.showToast(PlayerWindow::tr("%1 doesn't have “%2”.").arg(phone, ShortName(w, songTitle(text))));
                break;
            }
            // Later: this comes from the middle of a change, and the question waits for an answer.
            QTimer::singleShot(0, &w, [this, text]() { askToCopy(text); });
            break;
        case sync::PlayerNotice::CopyFailed:
            w.showToast(text == QLatin1String("busy")    ? PlayerWindow::tr("A sync is running. Try again when it has finished.")
                        : text == QLatin1String("space") ? PlayerWindow::tr("There isn't enough space on %1.").arg(phone)
                                                         : PlayerWindow::tr("Couldn't copy the song to %1.").arg(phone));
            break;
        case sync::PlayerNotice::OnlyHere:
            w.showToast(PlayerWindow::tr("%1 doesn't have “%2”, so it plays only on this PC.").arg(phone, ShortName(w, text)));
            break;
        case sync::PlayerNotice::OnlyThere:
            w.showToast(PlayerWindow::tr("This PC doesn't have “%1”, so it plays only on %2.").arg(ShortName(w, text), phone));
            break;
    }
}

QString PlayerWindow::SyncSide::songTitle(const QString& path) const
{
    const TrackInfo track = w.m_library.findTrackInfo(path);
    return track.title.isEmpty() ? QFileInfo(path).completeBaseName() : track.title;
}

void PlayerWindow::SyncSide::askToCopy(const QString& path)
{
    const QString title = ShortName(w, songTitle(path));
    const QString phone = ShortName(w, player->phoneName());
    auto* box = new QMessageBox(QMessageBox::Question, PlayerWindow::tr("Play on"),
                                PlayerWindow::tr("%1 doesn't have “%2”. Copy it and play?").arg(phone, title),
                                QMessageBox::NoButton, &w);
    box->setTextFormat(Qt::PlainText);
    box->setAttribute(Qt::WA_DeleteOnClose);
    QPushButton* copy = box->addButton(PlayerWindow::tr("Copy and Play"), QMessageBox::AcceptRole);
    box->addButton(PlayerWindow::tr("Cancel"), QMessageBox::RejectRole);
    QObject::connect(copy, &QPushButton::clicked, &w, [this, title, phone]() {
        w.showToast(PlayerWindow::tr("Copying “%1” to %2…").arg(title, phone));
        player->copyAndPlay();
    });
    box->open();
}

QWidget* PlayerWindow::buildSyncTab()
{
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* outer = new QWidget();
    auto* outerLayout = new QHBoxLayout(outer);
    outerLayout->setContentsMargins(0, 0, 12, 24);
    m_syncSection = new sync::SyncSection(*m_sync);
    m_syncSection->setMaximumWidth(760); // like Settings
    outerLayout->addWidget(m_syncSection, 1, Qt::AlignTop);
    outerLayout->addStretch(0);
    scroll->setWidget(outer);
    return scroll;
}

void PlayerWindow::setupSyncPlayer()
{
    m_syncSide = std::make_shared<SyncSide>(*this);
    SyncSide* side = m_syncSide.get();
    sync::SyncPlayer::Songs songs;
    songs.idOf = [side](const QString& path) {
        side->readIds();
        return side->pathToId.value(path);
    };
    songs.pathOf = [side](const QString& id) {
        side->readIds();
        return side->idToPath.value(id);
    };
    side->player = std::make_unique<sync::SyncPlayer>(m_sync->link(), m_sync->engine(), m_sync->store(), *side, songs);
    connect(side->player.get(), &sync::SyncPlayer::changed, this, [side]() { side->changed(); });
    connect(side->player.get(), &sync::SyncPlayer::coverChanged, this, [this, side]() {
        side->coverBytes = side->player->otherCover();
        side->cover = QPixmap();
        if (!side->coverBytes.isEmpty())
        {
            side->cover.loadFromData(side->coverBytes, "JPEG");
        }
        side->shownSong.clear(); // Windows' controls get the cover too
        syncShowOther();
    });
    connect(side->player.get(), &sync::SyncPlayer::notice, this, [side](sync::PlayerNotice what, const QString& text) { side->notice(what, text); });

    // These show texts from the phone.
    for (QLabel* label : {m_titleLabel, m_formatLabel, m_bigTitleLabel, m_bigSubtitleLabel, m_playingFromName, m_toast})
    {
        label->setTextFormat(Qt::PlainText);
    }
    side->changed();
}

}
