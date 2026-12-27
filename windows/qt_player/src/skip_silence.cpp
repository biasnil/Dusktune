#include "dusktune/player_window.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/ffmpeg_audio.hpp"
#include "dusktune/widgets/settings_card.hpp"
#include "dusktune/widgets/toggle_switch.hpp"

#include <QSettings>

namespace dusktune {

// Podcasts lose every pause (pause_skipper.hpp), everything else only the silence at its start and end.

void PlayerWindow::addSkipSilenceCard(QVBoxLayout* page)
{
    m_skipSilencePodcasts = AppSettings().value("skipSilencePodcasts", false).toBool();
    m_skipSilenceSongs = AppSettings().value("skipSilenceSongs", false).toBool();
    m_engine.setPauseSkipping(m_skipSilencePodcasts);
    m_engine.setSpeechCheck([this](const QString& path) { return isPodcast(path); });
    m_songEdges = std::make_unique<SongEdgeFinder>([this]() {
        if (m_engine.isPlaying())
        {
            skipOpeningSilence();
        }
    });

    SettingsCard card = AddSettingsSection(page, tr("Skip silence"));
    auto* podcasts = new ToggleSwitch();
    podcasts->setChecked(m_skipSilencePodcasts);
    podcasts->setAccessibleName(tr("Skip silence in podcasts"));
    connect(podcasts, &QAbstractButton::toggled, this, [this](bool on) {
        m_skipSilencePodcasts = on;
        AppSettings().setValue("skipSilencePodcasts", on);
        m_engine.setPauseSkipping(on);
    });
    AddSettingsRow(card, MakeSettingsRow(tr("Podcasts"), podcasts));

    auto* songs = new ToggleSwitch();
    songs->setChecked(m_skipSilenceSongs);
    songs->setAccessibleName(tr("Skip silence in songs"));
    connect(songs, &QAbstractButton::toggled, this, [this](bool on) {
        m_skipSilenceSongs = on;
        AppSettings().setValue("skipSilenceSongs", on);
        if (!m_engine.isCrossfading())
        {
            m_queue.cancelPendingNext(); // where this song ends has changed
        }
    });
    AddSettingsRow(card, MakeSettingsRow(tr("Songs"), songs));
    AddSettingsFooter(page, tr("Podcasts: shortens every pause, so episodes go faster. Songs and audiobooks: skips only "
                               "the silence before the start and at the very end. Quiet parts in the middle are kept."));
}

bool PlayerWindow::skipsSongSilence(const TrackInfo& track) const
{
    return m_skipSilenceSongs && !IsStreamUrl(track.path) && !isPodcast(track.path);
}

// The key and BPM analysis already knows, except for the end of a file it only read part of.
static bool KnowsEdges(const SongAnalysis* analysis)
{
    return analysis && analysis->duration < 600.0;
}

void PlayerWindow::findSongEdges(const TrackInfo& track)
{
    if (skipsSongSilence(track) && !KnowsEdges(m_songData->analysisFor(track)))
    {
        m_songEdges->request(track.path);
    }
}

std::optional<SongEdges> PlayerWindow::songEdges(const TrackInfo& track) const
{
    if (!skipsSongSilence(track))
    {
        return std::nullopt;
    }
    if (const SongAnalysis* analysis = m_songData->analysisFor(track); KnowsEdges(analysis))
    {
        return SongEdges{analysis->audioStart, analysis->audioEnd};
    }
    return m_songEdges->edges(track.path);
}

bool PlayerWindow::skipOpeningSilence()
{
    if (m_seeking || m_queue.isEmpty() || !m_engine.isLoaded() || m_engine.isCrossfading() || m_abState == AbState::Looping
        || !skipsSongSilence(m_queue.currentTrack()) || syncSendsButtons()) // following the phone: the jump would be on both
    {
        return false;
    }
    const float begin = trackBegin(m_queue.currentTrack());
    if (m_engine.cursorSeconds() >= begin - 0.02f)
    {
        return false;
    }
    seekTo(begin);
    return true;
}

float PlayerWindow::secondsLeft(float cursor, float end) const
{
    const std::optional<float> known = m_engine.secondsToEnd();
    return (known ? *known : end - cursor) / m_engine.activePitch();
}

}
