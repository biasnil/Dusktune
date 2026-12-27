#include "dusktune/player_window.hpp"

#include "dusktune/audiobooks_page.hpp"
#include "dusktune/song_analysis.hpp"
#include "dusktune/warnings.hpp"

#include <QSlider>

#include <cmath>

namespace dusktune {

void PlayerWindow::abortCrossfade()
{
    m_engine.abortCrossfade(); // also clears a gapless hand-off's scheduled stop
    m_queue.cancelPendingNext();
    m_gaplessHandOff = false;
}

const SongAnalysis* PlayerWindow::analysisOf(const TrackInfo& track) const
{
    // A book's files play whole: their positions and ends must stay exact.
    return m_analysisCompleted && !IsInAudiobooks(track.path) ? m_songData->analysisFor(track) : nullptr;
}

float PlayerWindow::trackBegin(const TrackInfo& track) const
{
    const SongAnalysis* analysis = m_smartTransitions ? analysisOf(track) : nullptr;
    if (analysis && analysis->audioStart > 0.3)
    {
        return static_cast<float>(analysis->audioStart - 0.05);
    }
    if (const std::optional<SongEdges> edges = songEdges(track); edges && edges->begin > 0.3)
    {
        return static_cast<float>(edges->begin - 0.05);
    }
    return 0.0f;
}

float PlayerWindow::trackEnd(const TrackInfo& track, float length) const
{
    if (m_skipSilencePodcasts && isPodcast(track.path))
    {
        return length; // silence at the end is shortened like any other pause
    }
    const SongAnalysis* analysis = m_smartTransitions ? analysisOf(track) : nullptr;
    if (analysis && length > 0.0f && analysis->audioEnd < length - 0.3)
    {
        const float end = static_cast<float>(analysis->audioEnd + 0.1);
        if (end > trackBegin(track) + 1.0f) // a nonsensical trim (e.g. a near-silent file) is ignored
        {
            return end;
        }
    }
    if (const std::optional<SongEdges> edges = songEdges(track); edges && edges->end > 0.0 && edges->end < length - 0.3)
    {
        const float end = static_cast<float>(edges->end + 0.1);
        if (end > trackBegin(track) + 1.0f)
        {
            return end;
        }
    }
    return length;
}

void PlayerWindow::prepareHandOff(float cursor, float end)
{
    const float remaining = secondsLeft(cursor, end); // wall-clock seconds left
    const float fade = static_cast<float>(m_crossfadeSeconds);
    if (remaining > qMax(fade * 2.5f, 12.0f))
    {
        return; // nothing to decide until the end is near
    }
    if (!m_queue.peekNext())
    {
        return; // end of the queue
    }
    const TrackInfo& current = m_queue.currentTrack();
    const TrackInfo& next = m_queue.pendingNextTrack();
    findSongEdges(next);

    bool useCrossfade = m_crossfadeEnabled && m_engine.lengthSeconds() > fade * 2.0f
        && !IsInAudiobooks(current.path) && !IsInAudiobooks(next.path); // no two readers at once
    // Smart: consecutive tracks of the same album stay gapless (live albums, DJ mixes).
    if (useCrossfade && m_smartTransitions && m_analysisCompleted && !current.album.isEmpty()
        && current.album == next.album && current.artist == next.artist)
    {
        useCrossfade = false;
    }

    if (useCrossfade)
    {
        float length = fade;
        // Smart: a long fade-out at the end becomes the crossfade.
        const SongAnalysis* analysis = m_smartTransitions ? analysisOf(current) : nullptr;
        if (analysis)
        {
            const float outro = end - static_cast<float>(analysis->outroStart);
            if (outro > fade)
            {
                length = qMin(qMin(outro, fade * 2.0f), 12.0f);
            }
        }
        if (remaining <= length)
        {
            // A skipped pause can bring the end closer than the fade is long.
            startHandOff(false, m_engine.isSkippingPauses() ? qMin(length, remaining) : length);
        }
    }
    else if (remaining <= 1.5f && (!m_engine.isSkippingPauses() || m_engine.secondsToEnd()))
    {
        startHandOff(true, 0.0f);
    }
}

void PlayerWindow::startHandOff(bool gapless, float fadeLength)
{
    const TrackInfo& next = m_queue.pendingNextTrack();
    const float cursor = m_engine.cursorSeconds();
    const float pitch = m_engine.activePitch();
    const float end = trackEnd(m_queue.currentTrack(), m_engine.lengthSeconds());

    float startPosition = trackBegin(next);
    float delay = 0.0f;
    float nextPitch = 1.0f;
    if (gapless)
    {
        // Start the next track on the exact sample this one stops.
        delay = qMax(0.0f, secondsLeft(cursor, end));
    }
    else if (m_beatMatchedCrossfade && !syncLeading())
    {
        // The next track's tempo is matched to this one's (within 8%, counting half/double time)
        // and its first beat starts on one of this track's beats.
        const SongAnalysis* outgoing = analysisOf(m_queue.currentTrack());
        const SongAnalysis* incoming = analysisOf(next);
        if (outgoing && incoming && outgoing->isBeatReliable() && incoming->isBeatReliable())
        {
            double ratio = 1.0;
            double bestDistance = 1e9;
            for (double r : {outgoing->bpm / incoming->bpm, outgoing->bpm * 2.0 / incoming->bpm,
                             outgoing->bpm / (incoming->bpm * 2.0)})
            {
                if (std::abs(r - 1.0) < bestDistance)
                {
                    bestDistance = std::abs(r - 1.0);
                    ratio = r;
                }
            }
            if (bestDistance <= 0.08)
            {
                // This track's next beat, at least 0.15 s away.
                const double outPeriod = outgoing->beatPeriod();
                double beats = std::ceil((cursor - outgoing->firstBeat) / outPeriod);
                double beatTime = outgoing->firstBeat + beats * outPeriod;
                if ((beatTime - cursor) / pitch < 0.15)
                {
                    beatTime += outPeriod;
                }
                // The next track's first beat at or after where its audio starts.
                const double inPeriod = incoming->beatPeriod();
                const double skipped = std::max(0.0, std::ceil((startPosition - incoming->firstBeat) / inPeriod));
                startPosition = static_cast<float>(std::max(0.0, incoming->firstBeat + skipped * inPeriod));
                delay = static_cast<float>((beatTime - cursor) / pitch);
                nextPitch = static_cast<float>(ratio) * pitch;
            }
        }
    }

    const float nextVolume = gapless ? baseVolumeFor(next.replayGainDb) : 0.0f;
    if (!m_engine.startCrossfadeTo(next.path, startPosition, delay, nextPitch, nextVolume))
    {
        // It gets another go (and is skipped if it still can't play) on the normal advance.
        ErrorReporter::logOnly("Hand-off preload failed for: " + next.path);
        m_handOffBlocked = true;
        m_queue.cancelPendingNext();
        return;
    }
    if (gapless)
    {
        m_engine.scheduleActiveStop(delay);
    }
    m_gaplessHandOff = gapless;
    m_fadeLength = qMax(fadeLength, 1.0f);
    m_fadeProgress = 0.0f;
}

void PlayerWindow::updateCrossfadeProgress(float cursor, float end)
{
    if (!m_queue.hasPendingNext())
    {
        // Shouldn't happen, every queue change settles a hand-off first; without the track there's nothing to fade to.
        ErrorReporter::logOnly("Crossfade without a pending track -- aborted");
        m_engine.abortCrossfade();
        m_gaplessHandOff = false;
        applyVolume();
        return;
    }
    if (m_gaplessHandOff)
    {
        // No fade: switch over once the next track is playing.
        if (m_engine.isIncomingAudible())
        {
            finalizeCrossfade();
        }
        return;
    }

    const float remaining = secondsLeft(cursor, end);
    const float progress = 1.0f - qBound(0.0f, remaining / m_fadeLength, 1.0f);
    m_fadeProgress = progress;

    const float activeBase = baseVolumeFor(m_currentReplayGainDb);
    const float nextBase = baseVolumeFor(m_queue.pendingNextTrack().replayGainDb);
    // The incoming track may not have started yet (a beat-matched start on a beat).
    m_engine.updateCrossfadeVolumes(activeBase * (1.0f - progress), nextBase * progress);

    if (remaining <= 0.05f || m_engine.isAtEnd())
    {
        finalizeCrossfade();
    }
}

float PlayerWindow::baseVolumeFor(float replayGainDb) const
{
    float linear = ownVolume() / 100.0f;
    if (m_replayGainEnabled)
    {
        linear *= std::pow(10.0f, replayGainDb / 20.0f);
    }
    linear *= std::pow(10.0f, m_eqPostGainDb / 20.0f);
    return linear * m_sleepVolumeFactor;
}

void PlayerWindow::finalizeCrossfade()
{
    rememberLongTrackPosition(); // the outgoing track, while it's still the current one
    m_engine.finalizeCrossfade();
    m_queue.commitPendingNext();
    recordHistory(m_queue.currentTrack());
    noteBookPart();
    m_countedPath.clear();
    clearAbRepeat();
    m_gaplessHandOff = false;
    m_handOffBlocked = false;

    const TrackInfo& info = m_queue.currentTrack();
    m_currentReplayGainDb = info.replayGainDb;
    applyVolume();
    updateNowPlayingUi(info);

    int length = static_cast<int>(m_engine.lengthSeconds());
    m_seekSlider->setRange(0, length);

    m_wasAtEnd = false;
    syncMoved();
}

} // namespace dusktune
