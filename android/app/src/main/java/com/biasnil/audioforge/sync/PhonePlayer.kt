package com.biasnil.audioforge.sync

import android.content.Context
import android.graphics.Bitmap
import android.net.Uri
import com.biasnil.audioforge.data.CoverArtLoader
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.playback.PlaybackManager
import com.biasnil.audioforge.playback.PlayerRouting
import com.biasnil.audioforge.playback.RepeatMode
import com.biasnil.audioforge.playback.ShuffleMode
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.withContext
import java.io.ByteArrayOutputStream
import kotlin.math.max
import kotlin.math.roundToInt

/** [PlaybackManager] as Sync uses it. Make it on the main thread. */
class PhonePlayer(context: Context, private val manager: PlaybackManager) : LocalPlayer {
    private val resolver = context.applicationContext.contentResolver
    private var moves = 0
    private val _state = MutableStateFlow(read())
    override val state: StateFlow<LocalPlayerState> = _state

    init {
        manager.onChange = { moved ->
            if (moved) moves++
            _state.value = read()
        }
    }

    override var routing: PlayerRouting? by manager::routing

    private fun read(): LocalPlayerState {
        val now = manager.state.value
        return LocalPlayerState(
            track = now.current,
            playing = manager.isSounding,
            interrupted = manager.isInterrupted,
            durationMs = now.durationMs,
            volume = now.volumePercent,
            shuffle = now.shuffleMode,
            repeat = now.repeatMode,
            rate = now.rate,
            hasNext = manager.hasNext,
            liveTitle = now.liveTitle,
            shareable = now.current?.let(manager::canShare) != false,
            moves = moves,
        )
    }

    override fun positionMs(): Long = manager.positionMs().coerceAtLeast(0)
    override fun play() = manager.play()
    override fun pause() = manager.pause()
    override fun next() = manager.next()
    override fun previous() = manager.previous()
    override fun seekTo(positionMs: Long) = manager.seekTo(positionMs)
    override fun setShuffle(mode: ShuffleMode) = manager.setShuffleMode(mode)
    override fun setRepeat(mode: RepeatMode) = manager.setRepeatMode(mode)

    override fun setVolume(percent: Int) {
        manager.setVolume(percent)
        manager.saveVolume()
    }

    override fun canShare(track: Track): Boolean = manager.canShare(track)

    override suspend fun canOpen(track: Track): Boolean = withContext(Dispatchers.IO) {
        try {
            resolver.openAssetFileDescriptor(Uri.parse(track.uri), "r")?.use { true } ?: false
        } catch (e: Exception) {
            false // gone, or a folder that isn't shared with the app any more
        }
    }

    override fun open(tracks: List<Track>, index: Int, positionMs: Long, play: Boolean) =
        manager.openQueue(tracks, index, startMs = positionMs, play = play, exactStart = true, inOrder = true)

    override fun playOrder(): Pair<List<Track>, Int> = manager.playOrder()
    override fun continueWith(track: Track, positionMs: Long, play: Boolean) = manager.continueWith(track, positionMs, play)
    override fun setLeading(on: Boolean) = manager.setLeading(on)
    override fun startFollowing() = manager.startFollowing()
    override fun followSong(track: Track, positionMs: Long, play: Boolean) = manager.followSong(track, positionMs, play)
    override fun followPause(positionMs: Long?) = manager.followPause(positionMs)
    override fun followModes(shuffle: ShuffleMode, repeat: RepeatMode) = manager.followModes(shuffle, repeat)
    override fun endFollowing(finishSong: Boolean) = manager.endFollowing(finishSong)
}

/** [track]'s cover for the other device: a JPEG, at most [MAX_ART_SIDE] px and [MAX_ART_BYTES]. Null without one. */
suspend fun CoverArtLoader.forOtherDevice(track: Track): ByteArray? {
    val cover = load(track, MAX_ART_SIDE) ?: return null
    return withContext(Dispatchers.Default) {
        val longest = max(cover.width, cover.height)
        // The loader fits the shorter side. Its bitmap is shared with the screens: never recycled here.
        val fitted = if (longest <= MAX_ART_SIDE) cover else Bitmap.createScaledBitmap(
            cover,
            max(1, (cover.width.toFloat() * MAX_ART_SIDE / longest).roundToInt()),
            max(1, (cover.height.toFloat() * MAX_ART_SIDE / longest).roundToInt()),
            true,
        )
        listOf(88, 75, 55, 35).firstNotNullOfOrNull { quality ->
            val out = ByteArrayOutputStream()
            if (fitted.compress(Bitmap.CompressFormat.JPEG, quality, out)) out.toByteArray().takeIf { it.size <= MAX_ART_BYTES } else null
        }
    }
}
