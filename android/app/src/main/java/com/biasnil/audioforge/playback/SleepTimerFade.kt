package com.biasnil.audioforge.playback

import kotlin.math.abs

internal class SleepTimerFade(private val onVolumeChange: () -> Unit) {
    var timer: SleepTimer = SleepTimer.Off
        private set
    /** System.currentTimeMillis() when a Minutes timer runs out. */
    var endsAtMs: Long? = null
        private set
    /** Applied on top of the user's volume. */
    var volume = 1f
        private set

    fun start(timer: SleepTimer) {
        this.timer = timer
        endsAtMs = (timer as? SleepTimer.Minutes)?.let { System.currentTimeMillis() + it.minutes * 60_000L }
        changeVolume(1f)
    }

    fun hasRunOut(nowMs: Long): Boolean = endsAtMs?.let { nowMs >= it } == true

    fun updateFade(fading: Boolean, songLeftMs: Float) {
        val end = endsAtMs
        changeVolume(
            when {
                !fading -> 1f
                end != null -> ((end - System.currentTimeMillis()) / 30_000f).coerceIn(0f, 1f)
                timer == SleepTimer.EndOfTrack -> (songLeftMs / 10_000f).coerceIn(0f, 1f)
                else -> 1f
            }
        )
    }

    private fun changeVolume(newVolume: Float) {
        if (abs(newVolume - volume) < 0.005f && (newVolume != 1f || volume == 1f)) return
        volume = newVolume
        onVolumeChange()
    }
}
