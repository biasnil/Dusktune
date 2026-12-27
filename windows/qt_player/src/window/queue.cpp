#include "dusktune/player_window.hpp"

#include "dusktune/app_files.hpp"
#include "dusktune/audiobooks_page.hpp"
#include "dusktune/ffmpeg_audio.hpp"
#include "dusktune/warnings.hpp"
#include "dusktune/widgets/up_next_panel.hpp"

#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>

#include <algorithm>

// Queue, Up Next, next / previous, shuffle and repeat
namespace dusktune {

namespace {

// A list of only audiobook files plays straight through, whatever shuffle and repeat are set to.
bool IsBookList(const QVector<TrackInfo>& tracks)
{
    return !tracks.isEmpty()
        && std::all_of(tracks.begin(), tracks.end(), [](const TrackInfo& t) { return IsInAudiobooks(t.path); });
}

QString QueueStatePath()
{
    return AppDataFolder() + "/queue.json";
}

QJsonArray PathsToJson(const QVector<TrackInfo>& tracks)
{
    QJsonArray array;
    for (const TrackInfo& t : tracks)
    {
        array << t.path;
    }
    return array;
}

} // namespace

void PlayerWindow::setQueueAndPlay(const QVector<TrackInfo>& queue, int startIndex, const QString& context, float startAt)
{
    if (queue.isEmpty() || syncChose(queue, startIndex))
    {
        return;
    }
    rememberLongTrackPosition(); // the track being left, while the queue still points at it
    abortCrossfade();
    m_queueContext = context;
    m_queue.setInOrder(IsBookList(queue));
    m_queue.setQueue(queue, startIndex);
    updateShuffleRepeatLabels();
    loadTrack(m_queue.currentTrack(), true, startAt);
    updatePlayingFrom();
}

void PlayerWindow::next(bool fromAutoAdvance)
{
    if (syncNext(fromAutoAdvance))
    {
        return;
    }
    rememberLongTrackPosition();
    if (!fromAutoAdvance)
    {
        abortCrossfade(); // a manual skip always cuts
    }

    if (m_queue.isEmpty())
    {
        return;
    }
    if (!fromAutoAdvance && m_queue.manualQueue().isEmpty() && stepChapter(true))
    {
        return;
    }

    if (fromAutoAdvance)
    {
        // Shows in warnings.log why a track did or didn't advance.
        // shuffle: 0=Off 1=Random 2=Smart   repeat: 0=Off 1=All 2=One
        ErrorReporter::logOnly(QString("Auto-advance: shuffle=%1 repeat=%2 index=%3 queueSize=%4")
            .arg(static_cast<int>(m_queue.shuffleMode()))
            .arg(static_cast<int>(m_queue.repeatMode()))
            .arg(m_queue.currentIndex())
            .arg(m_queue.size()));
    }

    if (fromAutoAdvance && m_queue.repeatMode() == RepeatMode::One)
    {
        m_countedPath.clear(); // the repeat is another play
        seekTo(trackBegin(m_queue.currentTrack()));
        m_engine.play();
        updateDiscordPresence();
        return;
    }

    if (!m_queue.moveNext())
    {
        return; // end of queue, nothing more to play
    }
    loadTrack(m_queue.currentTrack(), true, partStart());
}

void PlayerWindow::previous()
{
    if (syncPrevious())
    {
        return;
    }
    rememberLongTrackPosition();
    abortCrossfade();
    if (m_queue.isEmpty() || stepChapter(false))
    {
        return;
    }
    const bool wasManual = m_queue.isCurrentFromManualQueue();
    if (m_queue.movePrevious())
    {
        loadTrack(m_queue.currentTrack(), true, wasManual ? -1.0f : partStart()); // back to a book from a queued song: where it was
    }
}

void PlayerWindow::cycleShuffleMode()
{
    if (syncCycleShuffle())
    {
        return;
    }
    if (m_queue.inOrder())
    {
        updateShuffleRepeatLabels(); // the click toggled the button
        showToast(tr("Audiobooks play in order"));
        return;
    }
    settleHandOff(); // the next pick depends on the mode
    m_queue.cycleShuffleMode();
    updateShuffleRepeatLabels();
    refreshUpNext();
}

void PlayerWindow::cycleRepeatMode()
{
    if (syncCycleRepeat())
    {
        return;
    }
    if (m_queue.inOrder())
    {
        updateShuffleRepeatLabels(); // the click toggled the button
        showToast(tr("Audiobooks play in order"));
        return;
    }
    settleHandOff(); // the next pick depends on the mode
    m_queue.cycleRepeatMode();
    updateShuffleRepeatLabels();
    refreshUpNext();
}

void PlayerWindow::updateShuffleRepeatLabels()
{
    // The glyph shows the mode: a dot for Smart shuffle, a "1" for Repeat One.
    QString shuffleText;
    theme::Icon shuffleIcon = theme::Icon::Shuffle;
    switch (shownShuffleMode())
    {
        case ShuffleMode::Off:    shuffleText = tr("Shuffle: Off"); break;
        case ShuffleMode::Random: shuffleText = tr("Shuffle: Random"); break;
        case ShuffleMode::Smart:  shuffleText = tr("Shuffle: Smart"); shuffleIcon = theme::Icon::ShuffleSmart; break;
    }

    QString repeatText;
    theme::Icon repeatIcon = theme::Icon::Repeat;
    switch (shownRepeatMode())
    {
        case RepeatMode::Off: repeatText = tr("Repeat: Off"); break;
        case RepeatMode::All: repeatText = tr("Repeat: All"); break;
        case RepeatMode::One: repeatText = tr("Repeat: One"); repeatIcon = theme::Icon::RepeatOne; break;
    }

    const bool shuffleOn = shownShuffleMode() != ShuffleMode::Off;
    const bool repeatOn = shownRepeatMode() != RepeatMode::Off;
    const bool inOrder = m_queue.inOrder() && !syncShowsOther();
    const theme::Tokens& t = theme::tokens(m_darkMode);
    const QIcon shuffle = theme::icon(shuffleIcon, t.textStrong, t.accent, t.border, 16);
    const QIcon repeat = theme::icon(repeatIcon, t.textStrong, t.accent, t.border, 16);
    // Now Playing's: light, whatever the theme.
    const QColor npMuted(246, 237, 231, 165);
    const QColor npAccent = theme::nowPlayingAccent(m_darkMode);
    const QIcon bigShuffle = theme::icon(shuffleIcon, npMuted, npAccent, QColor(246, 237, 231, 70));
    const QIcon bigRepeat = theme::icon(repeatIcon, npMuted, npAccent, QColor(246, 237, 231, 70));

    for (QPushButton* button : {m_shuffleButton, m_bigShuffleButton})
    {
        if (button)
        {
            button->setIcon(button == m_bigShuffleButton ? bigShuffle : shuffle);
            button->setChecked(shuffleOn);
            button->setToolTip(inOrder ? tr("Audiobooks play in order") : shuffleText + "  (Ctrl+S)");
        }
    }
    for (QPushButton* button : {m_repeatButton, m_bigRepeatButton})
    {
        if (button)
        {
            button->setIcon(button == m_bigRepeatButton ? bigRepeat : repeat);
            button->setChecked(repeatOn);
            button->setToolTip(inOrder ? tr("Audiobooks play in order") : repeatText + "  (Ctrl+R)");
        }
    }
}

// Up Next

void PlayerWindow::settleHandOff()
{
    if (!m_engine.isCrossfading())
    {
        m_queue.cancelPendingNext(); // a pick made for an upcoming hand-off
        return;
    }
    if (!m_gaplessHandOff && m_engine.isIncomingAudible())
    {
        finalizeCrossfade(); // already heard: it becomes the current track
    }
    else
    {
        abortCrossfade();
        applyVolume();
    }
}

void PlayerWindow::playNextTracks(const QVector<TrackInfo>& tracks)
{
    if (tracks.isEmpty())
    {
        return;
    }
    if (userQueue().isEmpty())
    {
        setQueueAndPlay(tracks, 0); // nothing queued yet: just play them
        return;
    }
    settleHandOff();
    userQueue().playNext(tracks);
    refreshUpNext();
    showToast(tracks.size() == 1 ? tr("“%1” plays next.").arg(tracks.first().title)
                                 : tr("%1 songs play next.").arg(tracks.size()));
}

void PlayerWindow::addTracksToQueue(const QVector<TrackInfo>& tracks)
{
    if (tracks.isEmpty())
    {
        return;
    }
    if (userQueue().isEmpty())
    {
        setQueueAndPlay(tracks, 0);
        return;
    }
    settleHandOff();
    userQueue().addToQueue(tracks);
    refreshUpNext();
    showToast(tracks.size() == 1 ? tr("Added “%1” to the queue.").arg(tracks.first().title)
                                 : tr("Added %1 songs to the queue.").arg(tracks.size()));
}

void PlayerWindow::setUpNextVisible(bool visible)
{
    m_upNextOpen = visible;
    if (visible)
    {
        fitSidebarToWindow(); // before the panel shows: showing it lays the window out right away
    }
    m_upNextPanel->setVisible(visible);
    if (!visible)
    {
        // The panel's room is given back first, or the window would grow for both.
        for (QWidget* widget = m_upNextPanel->parentWidget(); widget && widget != m_stack; widget = widget->parentWidget())
        {
            if (widget->layout())
            {
                widget->layout()->activate();
            }
        }
        fitSidebarToWindow();
    }
    m_queueButton->setChecked(visible);
    refreshUpNext();
}

void PlayerWindow::refreshUpNext()
{
    updateUpNextCard(); // Now Playing's, shown whether or not the panel is
    if (!m_upNextPanel->isVisible())
    {
        return; // rebuilt when it's opened
    }

    UpNextContent content;
    if (!m_queue.isEmpty() && m_engine.isLoaded())
    {
        content.current = m_queue.currentTrack();
    }
    for (const PlaybackQueue::QueuedTrack& queued : m_queue.manualQueue())
    {
        content.playingNext << queued.track;
    }
    content.contextName = m_queueContext;
    // History: what played before the current track (the last entry is the current one).
    const int pastCount = m_playHistory.size() - (content.current ? 1 : 0);
    for (int i = qMax(0, pastCount - 20); i < pastCount; ++i)
    {
        content.history << m_playHistory[i];
    }
    if (std::optional<QVector<int>> upcoming = m_queue.upcoming(300))
    {
        QVector<QPair<int, TrackInfo>> items;
        for (int index : *upcoming)
        {
            items << qMakePair(index, m_queue.items()[index]);
        }
        content.upcoming = items;
    }
    content.smartShuffle = m_queue.shuffleMode() == ShuffleMode::Smart;
    content.repeating = m_queue.repeatMode() != RepeatMode::Off;
    m_upNextPanel->setContent(content);
}

void PlayerWindow::saveQueueAsPlaylist()
{
    QStringList paths;
    if (!m_queue.isEmpty())
    {
        paths << m_queue.currentTrack().path;
    }
    for (const PlaybackQueue::QueuedTrack& queued : m_queue.manualQueue())
    {
        paths << queued.track.path;
    }
    for (int index : m_queue.upcoming(5000).value_or(QVector<int>()))
    {
        paths << m_queue.items()[index].path;
    }
    if (paths.isEmpty())
    {
        ErrorReporter::info(this, tr("Nothing to save"), tr("The queue is empty -- play something first."));
        return;
    }

    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save Queue as Playlist"), tr("Playlist name:"),
                                               QLineEdit::Normal, tr("Queue"), &ok).trimmed();
    if (!ok)
    {
        return;
    }
    PlaylistData playlist;
    playlist.name = name.isEmpty() ? tr("Queue") : name;
    playlist.trackPaths = paths;
    m_library.addPlaylist(playlist);
    refreshPlaylistsList();
    showToast(tr("Saved the queue as “%1”.").arg(playlist.name));
}

void PlayerWindow::recordHistory(const TrackInfo& track)
{
    if (!m_playHistory.isEmpty() && m_playHistory.last().path == track.path)
    {
        return; // the same track again (e.g. restored on launch, or Repeat One)
    }
    m_playHistory << track;
    if (m_playHistory.size() > 100)
    {
        m_playHistory.removeFirst();
    }
}

// The saved queue

// The list, Playing Next, the modes, the position and History: the next launch picks up there, paused.
void PlayerWindow::saveQueueState()
{
    if (!m_queue.isEmpty() && IsStreamUrl(m_queue.currentTrack().path))
    {
        return; // radio: the music queue saved before it stays (and nothing connects at the next launch)
    }
    QJsonObject state;
    if (!m_queue.isEmpty() && m_queue.size() > 0)
    {
        state["list"] = PathsToJson(m_queue.items());
        state["index"] = m_queue.currentIndex();
        state["context"] = m_queueContext;
        if (m_queue.isCurrentFromManualQueue())
        {
            state["currentManual"] = m_queue.currentTrack().path;
        }
        QVector<TrackInfo> playingNext;
        for (const PlaybackQueue::QueuedTrack& queued : m_queue.manualQueue())
        {
            playingNext << queued.track;
        }
        state["playingNext"] = PathsToJson(playingNext);
        state["position"] = m_engine.isLoaded() ? static_cast<double>(m_engine.cursorSeconds()) : 0.0;
    }
    state["shuffle"] = static_cast<int>(m_queue.savedShuffleMode());
    state["repeat"] = static_cast<int>(m_queue.savedRepeatMode());
    state["history"] = PathsToJson(m_playHistory);

    WriteJsonFile(QueueStatePath(), state);
}

void PlayerWindow::restoreQueueState()
{
    const QJsonObject state = ReadJsonFile(QueueStatePath());
    if (state.isEmpty())
    {
        return; // first launch, or never played anything
    }

    // Files deleted or moved since are left out.
    auto tracksFrom = [this](const QJsonArray& paths) {
        QVector<TrackInfo> tracks;
        for (const QJsonValue& value : paths)
        {
            const QString path = value.toString();
            if (!path.isEmpty() && QFileInfo::exists(path))
            {
                tracks << m_library.findTrackInfo(path);
            }
        }
        return tracks;
    };

    m_playHistory = tracksFrom(state["history"].toArray());

    const auto shuffle = static_cast<ShuffleMode>(qBound(0, state["shuffle"].toInt(), 2));
    const auto repeat = static_cast<RepeatMode>(qBound(0, state["repeat"].toInt(), 2));

    // The list: find where the saved index's track ended up after dropping missing files.
    const QJsonArray savedList = state["list"].toArray();
    const int savedIndex = state["index"].toInt();
    QVector<TrackInfo> list;
    int index = 0;
    for (int i = 0; i < savedList.size(); ++i)
    {
        const QString path = savedList[i].toString();
        if (!QFileInfo::exists(path))
        {
            continue;
        }
        if (i <= savedIndex)
        {
            index = list.size();
        }
        list << m_library.findTrackInfo(path);
    }

    std::optional<TrackInfo> currentManual;
    const QString manualPath = state["currentManual"].toString();
    if (!manualPath.isEmpty() && QFileInfo::exists(manualPath))
    {
        currentManual = m_library.findTrackInfo(manualPath);
    }

    if (list.isEmpty())
    {
        // Nothing to resume: just the modes.
        while (m_queue.shuffleMode() != shuffle)
        {
            m_queue.cycleShuffleMode();
        }
        while (m_queue.repeatMode() != repeat)
        {
            m_queue.cycleRepeatMode();
        }
        updateShuffleRepeatLabels();
        return;
    }

    m_queueContext = state["context"].toString();
    m_queue.setInOrder(IsBookList(list));
    m_queue.restore(list, index, currentManual, tracksFrom(state["playingNext"].toArray()), shuffle, repeat);
    updateShuffleRepeatLabels();
    loadTrack(m_queue.currentTrack(), /*autoplay=*/false, static_cast<float>(state["position"].toDouble()));
    // The bar's title has no real width yet at startup: cut to fit once it's laid out.
    QTimer::singleShot(0, this, &PlayerWindow::applyElidedMiniTitle);
}

} // namespace dusktune
