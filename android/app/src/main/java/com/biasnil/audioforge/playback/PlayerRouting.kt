package com.biasnil.audioforge.playback

import com.biasnil.audioforge.data.Track

/**
 * Where music really plays, when that's not (only) here: Sync's "Play on".
 * All but [chosen] are only called while this device follows the other's player.
 */
interface PlayerRouting {
    /**
     * The user chose [index] of [tracks]. True if it plays on the other
     * device; [loadPaused] then makes it this device's queue, for coming back.
     */
    fun chosen(tracks: List<Track>, index: Int, loadPaused: () -> Unit): Boolean
    fun play()
    fun pause()
    fun toggle()
    fun next()
    fun previous()
    fun seekTo(positionMs: Long)
    fun cycleShuffle()
    fun cycleRepeat()
}
