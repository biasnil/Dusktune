package com.biasnil.audioforge.playback

import com.biasnil.audioforge.data.Track

sealed interface SleepTimer {
    data object Off : SleepTimer
    data class Minutes(val minutes: Int) : SleepTimer
    data object EndOfTrack : SleepTimer
}

/** Off -> A marked -> looping A..B -> Off. */
sealed interface AbRepeat {
    data object Off : AbRepeat
    data class ASet(val aMs: Long) : AbRepeat
    data class Looping(val aMs: Long, val bMs: Long) : AbRepeat
}

internal fun AbRepeat.next(positionMs: Long): AbRepeat = when (this) {
    AbRepeat.Off -> AbRepeat.ASet(positionMs)
    is AbRepeat.ASet -> if (positionMs > aMs + 1_000) AbRepeat.Looping(aMs, positionMs) else AbRepeat.Off
    is AbRepeat.Looping -> AbRepeat.Off
}

/** A song that couldn't be played, for the message the UI shows. */
sealed interface PlaybackError {
    /** The song's title (or file name). */
    val name: String

    /** It was skipped and the next song is playing. */
    data class Skipped(override val name: String) : PlaybackError

    /** Playback stopped on it. */
    data class Failed(override val name: String) : PlaybackError
}

/** What the UI shows about playback. The position isn't in here -- it's polled, see [PlaybackManager.positionMs]. */
data class PlaybackState(
    val current: Track? = null,
    val isPlaying: Boolean = false,
    val durationMs: Long = 0,
    val shuffleMode: ShuffleMode = ShuffleMode.Off,
    val repeatMode: RepeatMode = RepeatMode.Off,
    /** 0-200; above 100 boosts. */
    val volumePercent: Int = 100,
    /** Playback speed (pitch is kept). */
    val rate: Float = 1f,
    val sleepTimer: SleepTimer = SleepTimer.Off,
    /** System.currentTimeMillis() when a Minutes timer runs out. */
    val sleepEndsAtMs: Long? = null,
    val abRepeat: AbRepeat = AbRepeat.Off,
    /** Radio: what the station says is playing (its ICY StreamTitle), if it says. */
    val liveTitle: String? = null,
) {
    /** 10 minutes or more (audiobooks, mixes): ±15 s buttons, and the position is remembered. */
    val isLongTrack: Boolean get() = durationMs >= PlaybackManager.LONG_TRACK_MS
}
