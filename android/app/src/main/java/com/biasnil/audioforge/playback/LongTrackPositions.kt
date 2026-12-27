package com.biasnil.audioforge.playback

import com.biasnil.audioforge.data.AppStore
import com.biasnil.audioforge.data.SongDataStore
import com.biasnil.audioforge.data.Track

/**
 * Where long tracks and podcast episodes were left. Podcasts always continue
 * there; other songs if they're long and the setting is on.
 */
internal class LongTrackPositions(
    private val store: AppStore,
    private val songData: SongDataStore,
    private val isPodcast: (String) -> Boolean,
) {
    /** Where [track] was left, if it should continue from there. */
    fun resumePositionFor(track: Track): Long? {
        if (!remembers(track.uri, track.durationMs)) return null
        val saved = songData.statsFor(track.uri).resumePositionMs ?: return null
        return saved.takeIf { isWorthResuming(it, track.durationMs) }
    }

    /** Saves the position in a song that is remembered, or clears it near the start or end. */
    fun save(uri: String, positionMs: Long, durationMs: Long) {
        if (!remembers(uri, durationMs)) return
        songData.setResumePosition(uri, positionMs.takeIf { isWorthResuming(it, durationMs) })
    }

    /** [track] played to its end: nothing to resume. */
    fun clearFinished(track: Track) {
        if (track.durationMs >= PlaybackManager.LONG_TRACK_MS || isPodcast(track.uri)) songData.setResumePosition(track.uri, null)
    }

    private fun remembers(uri: String, durationMs: Long): Boolean =
        isPodcast(uri) || (store.settings.value.rememberLongTrackPosition && durationMs >= PlaybackManager.LONG_TRACK_MS)

    private fun isWorthResuming(positionMs: Long, durationMs: Long): Boolean =
        positionMs > 15_000 && positionMs < durationMs - 30_000
}
