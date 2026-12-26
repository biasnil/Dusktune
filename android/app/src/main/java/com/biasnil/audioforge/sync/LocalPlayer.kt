package com.biasnil.audioforge.sync

import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.playback.PlayerRouting
import com.biasnil.audioforge.playback.RepeatMode
import com.biasnil.audioforge.playback.ShuffleMode
import kotlinx.coroutines.flow.StateFlow

/** What this device's player does, as far as the other device has to know. */
data class LocalPlayerState(
    val track: Track? = null,
    /** Sound comes out, or will as soon as it's loaded. */
    val playing: Boolean = false,
    /** It would play, but a call or another app has the sound. */
    val interrupted: Boolean = false,
    val durationMs: Long = 0,
    val volume: Int = 100,
    val shuffle: ShuffleMode = ShuffleMode.Off,
    val repeat: RepeatMode = RepeatMode.Off,
    val rate: Float = 1f,
    val hasNext: Boolean = false,
    /** Radio: what the station says is playing. */
    val liveTitle: String? = null,
    /** False for radio, podcasts and audiobooks: they stay on one device. */
    val shareable: Boolean = true,
    /** Goes up with every other song, jump, play and pause; not with the volume and the like. */
    val moves: Int = 0,
)

/**
 * This device's player as Sync uses it: [PhonePlayer] in the app, a made-up
 * one in tests. Main thread only, except [canOpen].
 */
interface LocalPlayer {
    val state: StateFlow<LocalPlayerState>
    /** Gets the player's buttons and the songs chosen in the app, see [PlayerRouting]. */
    var routing: PlayerRouting?

    fun positionMs(): Long
    fun play()
    fun pause()
    fun next()
    fun previous()
    fun seekTo(positionMs: Long)
    fun setVolume(percent: Int)
    fun setShuffle(mode: ShuffleMode)
    fun setRepeat(mode: RepeatMode)

    /** False for radio, podcasts and audiobooks. */
    fun canShare(track: Track): Boolean
    /** Whether the song's file is there. */
    suspend fun canOpen(track: Track): Boolean
    /** Replaces the queue, Playing Next too, and plays it in the order given. */
    fun open(tracks: List<Track>, index: Int, positionMs: Long, play: Boolean)
    /** The queue in play order, and the current song's place in it. */
    fun playOrder(): Pair<List<Track>, Int>
    /** Goes to [track] in the queue; plays it alone if it isn't in it. */
    fun continueWith(track: Track, positionMs: Long, play: Boolean)

    /** On both, as the leader: normal speed only. */
    fun setLeading(on: Boolean)

    /** On both, as the follower: puts the user's queue aside, and sends the buttons to [routing]. */
    fun startFollowing()
    fun followSong(track: Track, positionMs: Long, play: Boolean)
    /** Pauses here only; at [positionMs], if given. */
    fun followPause(positionMs: Long?)
    fun followModes(shuffle: ShuffleMode, repeat: RepeatMode)
    /** Gives the queue back, paused where it was; after the song, with [finishSong]. */
    fun endFollowing(finishSong: Boolean)
}
