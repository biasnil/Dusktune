package com.biasnil.audioforge.playback

import androidx.annotation.OptIn
import androidx.media3.common.C
import androidx.media3.common.Player
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.ExoPlayer
import com.biasnil.audioforge.audio.AudioEffectsProcessor
import com.biasnil.audioforge.data.SongAnalysis
import com.biasnil.audioforge.data.Track

/** One player + its effects chain + what it's playing. */
@OptIn(UnstableApi::class)
internal class PlayerSlot(val effects: AudioEffectsProcessor, val player: ExoPlayer) {
    var track: Track? = null
    var replayGainDb = 0f
    var analysis: SongAnalysis? = null
    /** Smart transitions: where the audio really starts and ends (silence skipped); else 0 / MAX. */
    var beginMs = 0L
        private set
    var endMs = Long.MAX_VALUE
        private set
    /** Beat-matched crossfade: this slot's tempo adjustment, eased back to 1 afterwards. */
    var rateFactor = 1f
    private var skipSilence = false

    fun trimTo(analysis: SongAnalysis?) {
        beginMs = 0L
        endMs = Long.MAX_VALUE
        if (analysis == null) return
        if (analysis.audioStartMs > 300) beginMs = (analysis.audioStartMs - 50).coerceAtLeast(0)
        if (analysis.audioEndMs < analysis.durationMs - 300) endMs = analysis.audioEndMs + 100
        if (endMs <= beginMs + 1_000) {
            beginMs = 0L
            endMs = Long.MAX_VALUE
        }
    }

    fun skipSilence(skip: Boolean) {
        if (skip == skipSilence) return
        skipSilence = skip
        player.skipSilenceEnabled = skip
    }

    fun clearPlayer() {
        player.stop()
        player.clearMediaItems()
    }

    fun unload() {
        clearPlayer()
        track = null
        analysis = null
    }
}

/** The length of what [Player] is playing, or null while it isn't known yet. */
internal val Player.knownDurationMs: Long?
    get() = duration.takeIf { it != C.TIME_UNSET && it > 0 }
