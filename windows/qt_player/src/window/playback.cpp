#include "dusktune/player_window.hpp"

#include "dusktune/audio_formats.hpp"
#include "dusktune/audiobooks_page.hpp"
#include "dusktune/ffmpeg_audio.hpp"
#include "dusktune/link_download.hpp"
#include "dusktune/link_preview.hpp"
#include "dusktune/sound_effects.hpp"
#include "dusktune/warnings.hpp"
#include "dusktune/widgets/click_seek_slider.hpp"
#include "dusktune/widgets/tracks_table.hpp"
#include "dusktune/windows_integration.hpp"

#include <QAction>
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSlider>
#include <QThread>

#include <cmath>

// Playback: loading, play / pause, seeking, volume, A-B repeat, sleep timer, play counts
namespace dusktune {

namespace {

// "Resume Long Tracks" applies to tracks at least this long (audiobooks, mixes).
constexpr float kLongTrackSeconds = 600.0f;

} // namespace

void PlayerWindow::openFile()
{
    QString path = QFileDialog::getOpenFileName(this, tr("Open File"), QString(),
                                                tr("Music Files") + " (" + PlayableNameFilters().join(' ') + ");;" + tr("All Files") + " (*)");
    if (!path.isEmpty())
    {
        // Not part of a library list: a queue of one.
        setQueueAndPlay({m_library.findTrackInfo(path)}, 0);
    }
}

void PlayerWindow::openStreamAndPlay(const TrackInfo& info, bool autoplay)
{
    // Connecting can take seconds, so it's done on a worker thread; the stream then comes back to loadTrack(),
    // unless something else was picked meanwhile.
    const int generation = ++m_streamOpenGeneration;
    abortCrossfade();
    m_engine.unload();
    m_miniTitleFullText = info.title;
    applyElidedMiniTitle();
    m_formatLabel->setText(tr("Connecting\u2026"));
    setControlsEnabled(false);
    const QString url = info.path;
    QThread* thread = QThread::create([this, url, generation, info, autoplay]() {
        ma_data_source* source = OpenFfmpegAudio(url);
        QMetaObject::invokeMethod(this, [this, source, generation, info, autoplay]() {
            if (generation != m_streamOpenGeneration)
            {
                CloseFfmpegAudio(source); // another station (or a song) was picked meanwhile
                return;
            }
            if (!source)
            {
                m_formatLabel->setText(tr("Couldn't connect"));
                syncShowOther();
                showToast(tr("Couldn't connect to %1. The station may be offline.").arg(info.title));
                return;
            }
            loadTrack(info, autoplay, -1.0f, source);
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

bool PlayerWindow::loadTrack(const TrackInfo& info, bool autoplay, float startAt, ma_data_source* preopened)
{
    const bool handOver = autoplay && syncHandsOver(info);
    if (!preopened)
    {
        if (IsStreamUrl(info.path))
        {
            openStreamAndPlay(info, autoplay);
            return true;
        }
        ++m_streamOpenGeneration; // a station still connecting isn't wanted now
    }
    if (m_engine.loadAndPlay(info.path, autoplay && !handOver, preopened))
    {
        findSongEdges(info);
        const bool live = m_engine.isLive();
        m_lastStreamTitle.clear();
        m_wasAtEnd = false;
        m_handOffBlocked = false;
        m_gaplessHandOff = false;
        m_countedPath.clear(); // each time a song starts, it can count as a play again
        clearAbRepeat();

        const float length = m_engine.lengthSeconds();
        // Podcasts and audiobooks always continue where they were left; other songs if long and the setting is on.
        const double resume = isPodcast(info.path) || IsInAudiobooks(info.path) || (m_rememberLongTracks && length >= kLongTrackSeconds)
            ? m_songData->resumePosition(info.path) : -1.0;
        if (live)
        {
            // From wherever the station is now.
        }
        else if (startAt >= 0.0f)
        {
            m_engine.seekToSeconds(qMin(startAt, qMax(0.0f, length - 1.0f)));
        }
        else if (IsInAudiobooks(info.path) ? resume > 0.0 && resume < length - 1.0 : resume > 15.0 && resume < length - 30.0)
        {
            m_engine.seekToSeconds(static_cast<float>(resume));
        }
        else if (const float begin = trackBegin(info); begin > 0.0f)
        {
            m_engine.seekToSeconds(begin);
        }

        m_currentReplayGainDb = info.replayGainDb;
        applyVolume();
        recordHistory(info);
        noteBookPart();
        updateNowPlayingUi(info);

        m_seekSlider->setRange(0, static_cast<int>(length));

        setControlsEnabled(true);
        m_seekSlider->setEnabled(!live);
        m_bigSeekSlider->setEnabled(!live);
        updatePlayPauseIcons();
        syncMoved();
        if (handOver)
        {
            syncHandOver();
        }
        return true;
    }
    else
    {
        if (autoplay && !syncQuiet())
        {
            ErrorReporter::warn(this, tr("Failed to load track"), tr("Could not load: %1").arg(QFileInfo(info.path).fileName()));
        }
        else
        {
            // Last session's track at launch: no dialog before the window is up.
            ErrorReporter::logOnly("Could not restore last track: " + info.path);
        }
        m_titleLabel->setText(tr("Failed to load: %1").arg(QFileInfo(info.path).fileName()));
        m_formatLabel->setText(tr("Pick a song to start"));
        m_coverArtLabel->clear();
        setControlsEnabled(false);
        // A playlist with a missing file: the way on to its other songs stays open.
        const bool others = m_queue.size() > 1 || !m_queue.manualQueue().isEmpty();
        for (QPushButton* button : {m_prevButton, m_nextButton, m_bigPrevButton, m_bigNextButton})
        {
            button->setEnabled(others);
        }
        syncShowOther();
    }
    return false;
}

void PlayerWindow::play()
{
    if (syncPlay())
    {
        return;
    }
    skipOpeningSilence(); // after Stop
    m_engine.play();
    updatePlayPauseIcons();
    updateDiscordPresence();
    syncMoved();
}

void PlayerWindow::pause()
{
    m_resumeAfterPreview = false;
    if (syncPause())
    {
        return;
    }
    // A hand-off that isn't heard yet was timed against the clock: dropped, and worked out again near the end.
    if (m_engine.isCrossfading() && !m_engine.isIncomingAudible())
    {
        abortCrossfade();
        applyVolume();
    }
    m_engine.pause();
    rememberLongTrackPosition();
    if (!m_queue.isEmpty() && isPodcast(m_queue.currentTrack().path))
    {
        refreshPodcasts(); // "12:40 left"
    }
    updatePlayPauseIcons();
    if (m_discordPresenceEnabled)
    {
        // Discord's countdown can't pause, so it's hidden while paused.
        m_discordPresence.clearPresence();
    }
    syncMoved();
}

void PlayerWindow::stop()
{
    m_resumeAfterPreview = false;
    if (syncPause())
    {
        return;
    }
    if (!m_queue.isEmpty() && (isPodcast(m_queue.currentTrack().path) || IsInAudiobooks(m_queue.currentTrack().path)))
    {
        pause(); // going back to the start would lose the place in it
        return;
    }
    m_queue.cancelPendingNext();
    m_engine.stop();
    updatePlayPauseIcons();
    if (m_discordPresenceEnabled)
    {
        m_discordPresence.clearPresence();
    }
}

void PlayerWindow::togglePlayPause()
{
    if (syncToggle())
    {
        return;
    }
    if (!m_engine.isLoaded())
    {
        return;
    }
    if (m_engine.isPlaying())
    {
        pause();
    }
    else
    {
        play();
    }
}

void PlayerWindow::setControlsEnabled(bool enabled)
{
    m_playButton->setEnabled(enabled);
    if (m_windowsMedia && !syncShowsOther())
    {
        m_windowsMedia->setPlaybackState(enabled && m_engine.isLoaded(), m_engine.isPlaying());
    }
    m_prevButton->setEnabled(enabled);
    m_nextButton->setEnabled(enabled);
    m_seekSlider->setEnabled(enabled);
    // Null on the first call: Now Playing is built after the player bar.
    for (QWidget* widget : std::initializer_list<QWidget*>{m_bigPlayButton, m_bigPrevButton, m_bigNextButton, m_bigSeekSlider})
    {
        if (widget)
        {
            widget->setEnabled(enabled);
        }
    }
}

void PlayerWindow::seekBySeconds(float deltaSeconds)
{
    if (syncSeekBy(deltaSeconds) || !m_engine.isLoaded())
    {
        return;
    }
    float target = qBound(0.0f, m_engine.cursorSeconds() + deltaSeconds, m_engine.lengthSeconds());
    seekTo(target);
}

void PlayerWindow::seekTo(float seconds, bool here)
{
    if (!here && syncSeek(seconds))
    {
        return;
    }
    if (m_engine.isLive())
    {
        return; // a station has no positions to go to
    }
    // The incoming track would keep running silently. The queue keeps its pick, so if the end is still near
    // the next tick starts the fade again, from that track's beginning.
    if (m_engine.isCrossfading())
    {
        m_engine.abortCrossfade(); // also drops a gapless hand-off's scheduled stop
        m_gaplessHandOff = false;
        applyVolume(); // the fade had turned the outgoing track down
    }
    if (m_abState == AbState::Looping && (seconds < m_abA - 0.05f || seconds > m_abB + 0.05f))
    {
        clearAbRepeat(); // jumped out of the loop
    }
    m_engine.seekToSeconds(seconds);
    m_wasAtEnd = false;
    updateDiscordPresence(); // its elapsed time would keep the old position
    syncMoved();
}

void PlayerWindow::seekToSliderValue()
{
    seekTo(static_cast<float>(m_seekSlider->value()));
    m_seeking = false;
}

void PlayerWindow::updateDiscordPresence()
{
    if (!m_discordPresenceEnabled || m_queue.isEmpty() || !m_engine.isPlaying())
    {
        return;
    }
    const TrackInfo& info = m_queue.currentTrack();
    m_discordPresence.setNowPlaying(
        info.title.isEmpty() ? QFileInfo(info.path).completeBaseName() : info.title,
        info.artist, static_cast<int>(m_engine.cursorSeconds()), static_cast<int>(m_engine.lengthSeconds()));
}

// Volume

void PlayerWindow::applyVolume()
{
    syncVolumeMoved();
    const float base = baseVolumeFor(m_currentReplayGainDb);
    if (m_engine.isCrossfading() && m_queue.hasPendingNext())
    {
        // Both songs keep their share of the fade; a gapless change hasn't got one.
        const float nextBase = baseVolumeFor(m_queue.pendingNextTrack().replayGainDb);
        m_engine.updateCrossfadeVolumes(m_gaplessHandOff ? base : base * (1.0f - m_fadeProgress),
                                        m_gaplessHandOff ? nextBase : nextBase * m_fadeProgress);
    }
    else
    {
        m_engine.setVolume(base);
    }
    m_engine.effects().tone().setListeningVolume(ownVolume() / 100.0f); // for Loudness
    if (m_linkDialog)
    {
        m_linkDialog->preview()->updateVolume();
    }
}

void PlayerWindow::adjustVolume(int delta)
{
    m_volumeSlider->setValue(qBound(0, m_volumeSlider->value() + delta, 200));
}

void PlayerWindow::toggleMute()
{
    if (m_volumeSlider->value() > 0)
    {
        m_volumeBeforeMute = m_volumeSlider->value();
        m_volumeSlider->setValue(0);
    }
    else
    {
        m_volumeSlider->setValue(m_volumeBeforeMute > 0 ? m_volumeBeforeMute : 100);
    }
}

void PlayerWindow::toggleReplayGain()
{
    m_replayGainEnabled = !m_replayGainEnabled;
    m_replayGainButton->setChecked(m_replayGainEnabled);
    m_bigReplayGainButton->setChecked(m_replayGainEnabled);
    m_replayGainSwitch->setChecked(m_replayGainEnabled); // its toggled handler sees no change: no loop
    applyVolume();
}

// A-B repeat

void PlayerWindow::cycleAbRepeat()
{
    if (!m_engine.isLoaded())
    {
        clearAbRepeat();
        return;
    }
    const float now = m_engine.cursorSeconds();
    switch (m_abState)
    {
        case AbState::Off:
            m_abState = AbState::ASet;
            m_abA = now;
            break;
        case AbState::ASet:
            if (now > m_abA + 1.0f)
            {
                m_abState = AbState::Looping;
                m_abB = now;
                if (m_engine.isCrossfading())
                {
                    abortCrossfade(); // the loop replaces the hand-off to the next song
                    applyVolume();
                }
            }
            else
            {
                m_abState = AbState::Off; // B at (or before) A: cancel
            }
            break;
        case AbState::Looping:
            m_abState = AbState::Off;
            break;
    }
    updateAbButton();
}

void PlayerWindow::clearAbRepeat()
{
    m_abState = AbState::Off;
    updateAbButton();
}

void PlayerWindow::updateAbButton()
{
    if (!m_abButton)
    {
        return;
    }
    m_abButton->setChecked(m_abState == AbState::Looping);
    m_abButton->setText(m_abState == AbState::ASet    ? QStringLiteral("A–")
                        : m_abState == AbState::Looping && !m_barsNarrow ? QStringLiteral("A–B %1–%2").arg(FormatDuration(static_cast<int>(m_abA)),
                                                                                         FormatDuration(static_cast<int>(m_abB)))
                                                        : QStringLiteral("A–B"));
    if (auto* seek = qobject_cast<ClickSeekSlider*>(m_bigSeekSlider))
    {
        seek->setRangeMarkers(m_abState == AbState::Off ? -1 : static_cast<int>(m_abA),
                              m_abState == AbState::Looping ? static_cast<int>(m_abB) : -1, theme::nowPlayingAccent(m_darkMode));
    }
    // A set, waiting for B: the accent colour, not yet filled.
    m_abButton->setStyleSheet(m_abState == AbState::ASet
        ? QString("QPushButton { color: %1; }").arg(theme::nowPlayingAccent(m_darkMode).name())
        : QString());
    switch (m_abState)
    {
        case AbState::Off:
            m_abButton->setToolTip(tr("A–B repeat: click to set the start (A)"));
            break;
        case AbState::ASet:
            m_abButton->setToolTip(tr("A–B repeat: click again to set the end (B)"));
            break;
        case AbState::Looping:
            m_abButton->setToolTip(tr("Repeating %1 to %2. Click to stop.")
                                       .arg(FormatDuration(static_cast<int>(m_abA)), FormatDuration(static_cast<int>(m_abB))));
            break;
    }
}

// Sleep timer and long tracks

void PlayerWindow::openSleepTimerMenu()
{
    QMenu menu(this);
    auto add = [&](const QString& text, int minutes) {
        QAction* action = menu.addAction(text);
        action->setCheckable(true);
        action->setChecked(m_sleepMinutes == minutes);
        connect(action, &QAction::triggered, this, [this, minutes]() { setSleepTimer(minutes); });
    };
    add(tr("Off"), 0);
    menu.addSeparator();
    for (int minutes : {5, 15, 30, 45, 60, 90})
    {
        add(tr("%1 minutes").arg(minutes), minutes);
    }
    add(tr("End of Track"), -1);
    menu.exec(m_sleepButton->mapToGlobal(QPoint(0, m_sleepButton->height())));
}

void PlayerWindow::setSleepTimer(int minutes)
{
    m_sleepMinutes = minutes;
    m_sleepDeadlineMs = minutes > 0 ? QDateTime::currentMSecsSinceEpoch() + qint64(minutes) * 60 * 1000 : 0;
    if (m_sleepVolumeFactor != 1.0f)
    {
        m_sleepVolumeFactor = 1.0f;
        applyVolume();
    }
    if (minutes == -1 && m_engine.isCrossfading())
    {
        // Stop after the playing track: no hand-off to the next one.
        abortCrossfade();
        applyVolume();
    }
    m_sleepButton->setChecked(minutes != 0);
    m_sleepButton->setToolTip(minutes == 0 ? tr("Sleep timer")
                              : minutes == -1 ? tr("Sleep timer: end of track")
                                              : tr("Sleep timer: %1 minutes").arg(minutes));
}

void PlayerWindow::updateSleepTimer(float cursor, float end)
{
    if (m_sleepMinutes == 0)
    {
        return;
    }

    float factor = 1.0f;
    if (m_sleepMinutes > 0)
    {
        const qint64 left = m_sleepDeadlineMs - QDateTime::currentMSecsSinceEpoch();
        if (left <= 0)
        {
            pause();
            setSleepTimer(0); // also restores the volume
            return;
        }
        if (m_sleepFadeOut)
        {
            factor = qBound(0.0f, left / 30000.0f, 1.0f); // fades over the last 30 s
        }
        const int minutesLeft = static_cast<int>((left + 59999) / 60000);
        m_sleepButton->setToolTip(tr("Sleep timer: %1 min left").arg(minutesLeft));
    }
    else if (m_sleepFadeOut && m_engine.isPlaying() && end > 0.0f) // a radio station has no end
    {
        factor = qBound(0.0f, (end - cursor) / m_engine.activePitch() / 10.0f, 1.0f); // last 10 s of the track
    }

    if (std::abs(factor - m_sleepVolumeFactor) > 0.005f)
    {
        m_sleepVolumeFactor = factor;
        if (!m_engine.isCrossfading())
        {
            applyVolume(); // a crossfade applies it itself, every tick
        }
    }
}

void PlayerWindow::rememberLongTrackPosition()
{
    if (m_queue.isEmpty() || !m_engine.isLoaded())
    {
        return;
    }
    const float length = m_engine.lengthSeconds();
    const QString& path = m_queue.currentTrack().path;
    if (!isPodcast(path) && !IsInAudiobooks(path) && (!m_rememberLongTracks || length < kLongTrackSeconds))
    {
        return;
    }
    const float position = m_engine.cursorSeconds();
    if (IsInAudiobooks(path))
    {
        rememberBookPosition(path, position, length);
        return;
    }
    const bool keep = position > 15.0f && position < length - 30.0f;
    m_songData->setResumePosition(m_queue.currentTrack().path, keep ? position : -1.0);
}

// Loved and play counts

void PlayerWindow::countPlayIfDue(float cursor, float length)
{
    const QString& path = m_queue.currentTrack().path;
    if (path == m_countedPath || length <= 0.0f || IsStreamUrl(path))
    {
        return;
    }
    // Half the song, but never more than 4 minutes of it.
    if (cursor >= qBound(1.0f, length / 2.0f, 240.0f))
    {
        m_countedPath = path;
        m_songData->recordPlay(path);
        refreshPlaylistsList(); // Most Played / Recently Played counts
    }
}

void PlayerWindow::toggleLoved()
{
    if (m_queue.isEmpty() || !m_engine.isLoaded())
    {
        return;
    }
    const QString path = m_queue.currentTrack().path;
    m_songData->setLoved(path, !m_songData->isLoved(path));
    syncLibraryChanged();
    updateLoveButton();
    m_tracksTable->viewport()->update(); // the row's heart
    refreshPlaylistsList(); // the Loved smart list's count
}

void PlayerWindow::updateLoveButton()
{
    // A radio station isn't a song to love (its songs come and go), nor something to loop A-B.
    const bool radio = !m_queue.isEmpty() && IsStreamUrl(m_queue.currentTrack().path);
    const bool shown = !radio && !syncShowsOther();
    m_loveButton->setVisible(shown);
    m_miniLoveButton->setVisible(shown);
    m_abButton->setVisible(shown);
    const bool hasTrack = !m_queue.isEmpty() && m_engine.isLoaded();
    const bool loved = hasTrack && m_songData->isLoved(m_queue.currentTrack().path);
    // Now Playing is always light-on-dark, whatever the theme.
    m_loveButton->setIcon(loved ? theme::icon(theme::Icon::HeartFilled, theme::tokens(true).accent, QColor(), QColor(), 22)
                                : theme::icon(theme::Icon::Heart, QColor(246, 237, 231, 200), QColor(), QColor(), 22));
    m_loveButton->setToolTip(loved ? tr("Remove from Loved") : tr("Love"));
    m_loveButton->setEnabled(hasTrack);
    const theme::Tokens& t = theme::tokens(m_darkMode);
    m_miniLoveButton->setIcon(loved ? theme::icon(theme::Icon::HeartFilled, t.accent, QColor(), QColor(), 16)
                                    : theme::icon(theme::Icon::Heart, t.textSoft, QColor(), QColor(t.textSoft.red(), t.textSoft.green(), t.textSoft.blue(), 90), 16));
    m_miniLoveButton->setToolTip(m_loveButton->toolTip());
    m_miniLoveButton->setEnabled(hasTrack);
}

} // namespace dusktune
