package com.biasnil.audioforge.playback

import com.biasnil.audioforge.data.ListenTracker
import com.biasnil.audioforge.data.PlayEntry
import com.biasnil.audioforge.data.PlayKind
import com.biasnil.audioforge.data.PlayLogStore
import com.biasnil.audioforge.data.SongDataStore
import com.biasnil.audioforge.data.Track

internal class ListeningLog(
    private val playLog: PlayLogStore,
    private val songData: SongDataStore,
    private val isPodcast: (String) -> Boolean,
) {
    /** The track whose play has been counted (once per time it's played). */
    var countedUri: String? = null
    private val tracker = ListenTracker()
    private var lastTickMs = 0L
    private var lastCheckpointMs = 0L

    /** Logs the song before (if it counted as a play) and starts timing [track]. */
    fun start(track: Track) {
        val entry = PlayEntry(
            uri = track.uri,
            title = track.title,
            artist = track.artist,
            album = track.album,
            startedAtMs = System.currentTimeMillis(),
            listenedMs = 0,
            kind = when {
                track.isRadio -> PlayKind.Radio
                isPodcast(track.uri) -> PlayKind.Podcast
                else -> PlayKind.Music
            },
        )
        save(tracker.start(entry, track.durationMs))
    }

    /** Logs the current song (if it counted as a play) and stops timing. */
    fun finish() = save(tracker.finish())

    private fun save(finished: PlayEntry?) {
        if (finished != null) playLog.append(finished) else playLog.checkpoint(null)
    }

    /** Listening time, in real time (100 ms ticks; a stalled tick adds at most a second). */
    fun tick(nowMs: Long, isPlaying: Boolean) {
        if (isPlaying) tracker.listened(nowMs - lastTickMs)
        lastTickMs = nowMs
    }

    fun saveCheckpointIfDue(nowMs: Long) {
        if (nowMs - lastCheckpointMs < CHECKPOINT_MS) return
        lastCheckpointMs = nowMs
        tracker.counted?.let(playLog::checkpoint)
    }

    fun setLength(lengthMs: Long) = tracker.setLength(lengthMs)

    /** Counts a play once the song has reached its half (or 4 minutes). */
    fun countAtPosition(track: Track, positionMs: Long, lengthMs: Long) {
        if (countedUri == track.uri) return
        val needed = (lengthMs / 2).coerceIn(1_000L, 240_000L)
        if (positionMs >= needed) countPlay(track)
    }

    /** Counts a play by what was really heard, for a song joined somewhere in the middle. */
    fun countIfHeard(track: Track) {
        if (tracker.counted != null && countedUri != track.uri) countPlay(track)
    }

    private fun countPlay(track: Track) {
        countedUri = track.uri
        songData.recordPlay(track.uri)
    }

    private companion object {
        const val CHECKPOINT_MS = 10_000L
    }
}
