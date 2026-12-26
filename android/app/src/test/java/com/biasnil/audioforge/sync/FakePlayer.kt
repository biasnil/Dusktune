package com.biasnil.audioforge.sync

import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.playback.PlaybackQueue
import com.biasnil.audioforge.playback.PlayerRouting
import com.biasnil.audioforge.playback.RepeatMode
import com.biasnil.audioforge.playback.ShuffleMode
import kotlinx.coroutines.flow.MutableStateFlow

/** A player without sound: its position moves with the clock. Behaves like PlaybackManager where Sync looks. */
class FakePlayer : LocalPlayer {
    override val state = MutableStateFlow(LocalPlayerState())
    override var routing: PlayerRouting? = null
    val queue = PlaybackQueue<Track>()
    /** URIs whose files are gone. */
    val gone = HashSet<String>()
    val log = ArrayList<String>()
    var following = false
        private set
    var finishing = false
        private set
    var followed: Track? = null
        private set
    var leading = false
        private set
    private var ownPosition = 0L
    private var from = 0L
    private var since = 0L

    private fun now() = System.nanoTime() / 1_000_000
    val current: Track? get() = if (following) followed else queue.currentItem
    private val routed: PlayerRouting? get() = if (following && !finishing) routing else null

    override fun positionMs(): Long = if (state.value.playing) from + now() - since else from

    private fun show(position: Long, playing: Boolean, interrupted: Boolean = false) {
        from = position
        since = now()
        state.value = state.value.copy(
            track = current, playing = playing, interrupted = interrupted, durationMs = current?.durationMs ?: 0,
            shuffle = queue.shuffleMode, repeat = queue.repeatMode, hasNext = queue.hasNext,
            shareable = current?.let(::canShare) != false, moves = state.value.moves + 1,
        )
    }

    // What the user does in the app or on the lock screen.
    fun pressPlay() = routed?.play() ?: play()
    fun pressPause() = routed?.pause() ?: pause()
    fun pressNext() = routed?.next() ?: next()
    fun choose(tracks: List<Track>, index: Int) {
        val elsewhere = routing?.chosen(tracks, index) { load(tracks, index, 0, false) }
        if (elsewhere != true) {
            following = false
            load(tracks, index, 0, true)
        }
    }

    fun load(tracks: List<Track>, index: Int, position: Long, playing: Boolean) {
        queue.setQueue(tracks, index)
        show(position, playing)
    }

    /** A call takes the sound; [interrupted] false = it's over, and the player goes on by itself. */
    fun call(interrupted: Boolean) {
        if (interrupted) show(positionMs(), playing = false, interrupted = true) else if (state.value.interrupted) show(from, true)
    }

    /** A crossfade's hand-over: the next song is some way in already. */
    fun crossfadeInto(position: Long) {
        queue.moveNext()
        show(position, true)
    }

    override fun play() = show(positionMs(), current != null)
    override fun pause() = show(positionMs(), false)
    override fun next() {
        log += "next"
        if (queue.moveNext()) show(0, true)
    }
    override fun previous() {
        if (queue.movePrevious()) show(0, true) else show(0, state.value.playing)
    }
    override fun seekTo(positionMs: Long) {
        log += "seek $positionMs"
        show(positionMs, state.value.playing)
    }
    override fun setVolume(percent: Int) {
        state.value = state.value.copy(volume = percent)
    }
    override fun setShuffle(mode: ShuffleMode) {
        queue.setShuffleMode(mode)
        state.value = state.value.copy(shuffle = mode)
    }
    override fun setRepeat(mode: RepeatMode) {
        queue.setRepeatMode(mode)
        state.value = state.value.copy(repeat = mode)
    }

    override fun canShare(track: Track) = !track.isRadio && !track.systemPodcast
    override suspend fun canOpen(track: Track) = track.uri !in gone
    override fun open(tracks: List<Track>, index: Int, positionMs: Long, play: Boolean) {
        check(!following)
        queue.setShuffleMode(ShuffleMode.Off)
        load(tracks, index, positionMs, play)
    }
    override fun playOrder() = queue.playOrder()
    override fun continueWith(track: Track, positionMs: Long, play: Boolean) {
        check(!following)
        if (queue.currentItem?.uri == track.uri || queue.jumpToFirst { it.uri == track.uri }) show(positionMs, play) else load(listOf(track), 0, positionMs, play)
    }

    override fun setLeading(on: Boolean) {
        leading = on
    }
    override fun startFollowing() {
        if (!following) ownPosition = positionMs()
        following = true
        finishing = false
        show(0, false)
    }
    override fun followSong(track: Track, positionMs: Long, play: Boolean) {
        log += "follow ${track.title} ${if (play) "play" else "wait"}"
        followed = track
        show(positionMs, play)
    }
    override fun followPause(positionMs: Long?) = show(positionMs ?: positionMs(), false)
    override fun followModes(shuffle: ShuffleMode, repeat: RepeatMode) = Unit
    override fun endFollowing(finishSong: Boolean) {
        if (finishSong && state.value.playing) {
            finishing = true
            return
        }
        following = false
        finishing = false
        followed = null
        show(ownPosition, false)
    }
}
