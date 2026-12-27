package com.biasnil.audioforge.playback

import android.content.Context
import android.os.SystemClock
import android.util.Log
import androidx.annotation.OptIn
import androidx.media3.common.MediaItem
import androidx.media3.common.Metadata
import androidx.media3.common.PlaybackParameters
import androidx.media3.common.PlaybackException
import androidx.media3.common.Player
import androidx.media3.common.Tracks
import androidx.media3.common.util.UnstableApi
import androidx.media3.extractor.metadata.icy.IcyInfo
import com.biasnil.audioforge.audio.AudioEffectsProcessor
import com.biasnil.audioforge.audio.pitchFactor
import com.biasnil.audioforge.audio.VisualizerTap
import com.biasnil.audioforge.audio.dbToLinear
import com.biasnil.audioforge.data.AppSettings
import com.biasnil.audioforge.data.AppStore
import com.biasnil.audioforge.data.AnalysisStore
import com.biasnil.audioforge.data.PlayLogStore
import com.biasnil.audioforge.data.RadioStation
import com.biasnil.audioforge.data.toTrack
import com.biasnil.audioforge.data.SongDataStore
import com.biasnil.audioforge.data.harmonicOrder
import com.biasnil.audioforge.data.Track
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import kotlin.math.abs

/**
 * The desktop's AudioEngine + queue handling. Two ExoPlayers stand in for
 * the desktop's two sound slots: one plays the current track, the other
 * (made for the first crossfade) fades the next one in during a crossfade
 * and then becomes the current one. Each player runs an
 * [AudioEffectsProcessor] (EQ + volume/ReplayGain gain); player.volume is
 * only used for the fade itself.
 *
 * Lives for the whole app process; [PlaybackService] exposes the active
 * player to the system as a media session. Main thread only.
 */
@OptIn(UnstableApi::class)
class PlaybackManager(
    context: Context,
    private val store: AppStore,
    private val queueStore: QueueStore,
    private val songData: SongDataStore,
    /** The listening log behind Settings -> Listening stats. */
    playLog: PlayLogStore,
    private val analysisStore: AnalysisStore,
    private val scope: CoroutineScope,
    /** Whether a song (by URI) is a podcast episode: those always resume and get marked played. */
    private val isPodcast: (String) -> Boolean = { false },
) {
    private val appContext: Context = context.applicationContext
    private val sharedEffects = SharedEffects(appContext)
    /** Karaoke key change, as the players' pitch factor (1 = the song's own key). */
    private var pitch = 1f
    /** Changes when Android's own spatial audio is switched on or off. */
    private var audioAttributes = audioAttributesFor(store.settings.value)

    /** The second slot is added by the first crossfade ([ensureIncoming]): most people never need it. */
    private val slots = arrayListOf(newSlot())
    private var activeIndex = 0
    private val active: PlayerSlot get() = slots[activeIndex]
    /** Only once there has been a crossfade. */
    private val incoming: PlayerSlot get() = slots[1 - activeIndex]
    private var crossfading = false
    /** This crossfade's length, in real time. */
    private var fadeLengthMs = 0f
    /** Gapless: the next song is queued in the active player, which moves to it on the exact sample. */
    private var gaplessQueued = false
    /** A beat-matched crossfade waiting to start the next song on a beat. */
    private var beatStartJob: Job? = null

    private val queue = PlaybackQueue<Track>()
    private var volumePercent = store.settings.value.volumePercent
    private var contextName: String? = null

    private var rate = 1f
    private val sleep = SleepTimerFade { slots.forEach(::applyGain) }
    private var abRepeat: AbRepeat = AbRepeat.Off
    private val listening = ListeningLog(playLog, songData, isPodcast)
    private val longTrackPositions = LongTrackPositions(store, songData, isPodcast)
    /** The settings last applied (declared before init, which applies the first ones). */
    private var appliedSettings: AppSettings? = null
    /** Songs that failed in a row (skipping stops after a run of them, so a dead queue can't spin). */
    private var consecutiveFailures = 0
    /** The lyric line shown on the lock screen / Android Auto in place of the artist (null = the artist). */
    private var nowPlayingLine: String? = null
    /** Radio: the station's ICY title (see [PlaybackState.liveTitle]). */
    private var liveTitle: String? = null

    /** Sync's "Play on": where buttons and chosen songs go. Null until Sync is used, as is [onChange]. */
    var routing: PlayerRouting? = null
    /** Tells Sync about a change; moved = another song, a jump, or play/pause. */
    var onChange: ((moved: Boolean) -> Unit)? = null
    /** Set while this device plays along with the other one's player; [queue] stays the user's own meanwhile. */
    private var following: Following? = null
    /** Playing on both, and this player leads. */
    private var leading = false
    /** The last pause was another app (or a call) taking the sound, or headphones unplugged. */
    private var soundTaken = false
    /** [rate], except on both: the other device only plays at normal speed. */
    private val playRate: Float get() = if (leading || following != null) 1f else rate

    /** Spectrum of what's being heard, for the Now Playing visualizer. */
    val visualizer = VisualizerTap()

    private val bitPerfect = BitPerfectSwitch(appContext) { updateBitPerfect() }
    /** Effects -> USB DAC: whether the music goes out bit-perfect now, and if not, why. */
    val bitPerfectState: StateFlow<BitPerfectState> = bitPerfect.state

    private val _state = MutableStateFlow(PlaybackState(volumePercent = volumePercent))
    val state: StateFlow<PlaybackState> = _state.asStateFlow()

    private val _queue = MutableStateFlow(QueueSnapshot())
    val queueState: StateFlow<QueueSnapshot> = _queue.asStateFlow()
    private var publishedQueueVersion = queue.version
    private var queueSaveJob: Job? = null
    private var lastPositionSaveMs = 0L
    private var lastLongPositionSaveMs = 0L

    private val _errors = MutableSharedFlow<PlaybackError>(extraBufferCapacity = 4)
    val errors: SharedFlow<PlaybackError> = _errors.asSharedFlow()

    /**
     * What the media session (notification, lock screen, headphone buttons)
     * controls: the active player, re-wrapped whenever a crossfade swaps them.
     */
    private val _sessionPlayer = MutableStateFlow<Player>(QueueForwardingPlayer(active.player, this))
    val sessionPlayer: StateFlow<Player> = _sessionPlayer.asStateFlow()

    /** Wakes the idle tick at once (playback started, a fade or timer began). Declared before init, which starts the tick. */
    private val tickWake = Channel<Unit>(Channel.CONFLATED)

    init {
        active.player.setAudioAttributes(audioAttributes, /* handleAudioFocus = */ true)
        active.effects.visualizer = visualizer

        scope.launch {
            store.settings.collect { settings -> applyAudioSettings(settings) }
        }
        // The desktop's 200 ms update tick, at 100 ms for smoother fades -- but
        // only while something needs it. Idle (paused, nothing fading), it
        // ticks once a second (enough for the sleep timer) or when woken.
        scope.launch {
            while (isActive) {
                tick()
                if (needsFastTick()) delay(FAST_TICK_MS)
                else withTimeoutOrNull(IDLE_TICK_MS) { tickWake.receive() }
            }
        }
    }

    private fun wakeTick() {
        tickWake.trySend(Unit)
    }

    private fun needsFastTick(): Boolean =
        slots.any { it.player.isPlaying || it.player.playWhenReady && it.player.playbackState == Player.STATE_BUFFERING } ||
            crossfading || active.rateFactor != 1f || beatStartJob?.isActive == true || sleep.volume != 1f

    // Transport

    /**
     * Replaces the queue and starts [startIndex] -- the desktop's
     * setQueueAndPlay(). [from] names the list for Up next ("Next From ...");
     * [startMs] starts it there (an audiobook bookmark).
     */
    fun playQueue(tracks: List<Track>, startIndex: Int, from: String? = null, startMs: Long = 0L) {
        if (tracks.isEmpty()) return
        val playsElsewhere = routing?.chosen(tracks, startIndex.coerceIn(tracks.indices)) {
            openQueue(tracks, startIndex, from, startMs, play = false)
        }
        if (playsElsewhere != true) openQueue(tracks, startIndex, from, startMs)
    }

    /**
     * A song found by searching: plays at once, and the queue goes on after it.
     * Without music there, [library] (the whole song list) plays from that song:
     * a book or episode would go on with its next part, not where it was left.
     */
    fun playFound(track: Track, library: List<Track>, from: String? = null) {
        val index = library.indexOfFirst { it.uri == track.uri }
        val tracks = if (index >= 0) library else listOf(track)
        if (queue.currentItem?.let(::canShare) != true) return playQueue(tracks, index.coerceAtLeast(0), from)
        val playsElsewhere = routing?.chosen(tracks, index.coerceAtLeast(0)) { insertNow(track, play = false) }
        if (playsElsewhere != true) insertNow(track, play = true)
    }

    private fun insertNow(track: Track, play: Boolean) {
        forgetFollowing()
        abortHandOff()
        // The song that's playing already starts again, rather than being there twice.
        if (queue.currentItem?.uri != track.uri) queue.playNow(track)
        load(queue.currentItem ?: return, 0L, play)
    }

    /**
     * [playQueue] on this device, wherever music plays now. [exactStart]:
     * 0 is the start, also for a song that would resume. [inOrder] turns
     * shuffle off: the list comes in the order it should play.
     */
    fun openQueue(
        tracks: List<Track>,
        startIndex: Int,
        from: String? = null,
        startMs: Long = 0L,
        play: Boolean = true,
        exactStart: Boolean = false,
        inOrder: Boolean = false,
    ) {
        if (tracks.isEmpty()) return
        forgetFollowing()
        abortHandOff()
        contextName = from
        if (inOrder) queue.setShuffleMode(ShuffleMode.Off)
        queue.setQueue(tracks, startIndex)
        // 0 = where the song was left, for those that resume (see LongTrackPositions).
        queue.currentItem?.let { load(it, startMs, play, exactStart) }
    }

    /** Plays an internet radio station: it replaces the queue. */
    fun playStation(station: RadioStation) = playQueue(listOf(station.toTrack()), 0)

    /** The list in a random order (the iOS album page's Shuffle button). */
    fun playShuffled(tracks: List<Track>, from: String? = null) = playQueue(tracks.shuffled(), 0, from)

    fun togglePlayPause() {
        leader?.let { return it.toggle() }
        if (active.player.isPlaying) pause() else play()
    }

    fun play() {
        leader?.let { return it.play() }
        if (queue.isEmpty && following == null) return
        val held = heldForEdit
        if (held != null) {
            // Its file is being rewritten: it plays once it's back (preparing the empty player would end it).
            if (!held.isOverdue) active.player.play() else active.track?.let { load(it, held.positionMs, play = true) }
            return
        }
        val player = active.player
        when (player.playbackState) {
            Player.STATE_ENDED -> player.seekTo(0) // end of the queue: play the last track again
            Player.STATE_IDLE -> player.prepare() // after an error
        }
        if (active.track?.isRadio == true) player.seekToDefaultPosition()
        player.play() // a fading-in track follows along, see SlotListener.onPlayWhenReadyChanged
    }

    fun pause() = leader?.pause() ?: active.player.pause()

    /** A manual skip always hard-cuts, discarding any fade in progress (same as the desktop). */
    fun next() {
        leader?.let { return it.next() }
        if (following != null) {
            // Only finishing the song of a "Both" that ended: on to the user's own queue.
            endFollowing()
            return play()
        }
        abortHandOff()
        queue.cancelPendingNext()
        advance(fromAutoAdvance = false)
    }

    /** More than 3 s in: back to the start of this song (like iOS); otherwise the previous song. */
    fun previous() {
        leader?.let { return it.previous() }
        if (following != null) return seekTo(0)
        abortHandOff()
        queue.cancelPendingNext()
        if (active.track != null && active.player.currentPosition > active.beginMs + RESTART_THRESHOLD_MS) {
            seekTo(active.beginMs)
        } else if (queue.movePrevious()) {
            queue.currentItem?.let(::load)
        } else {
            seekTo(active.beginMs)
        }
    }

    /**
     * A seek during a crossfade drops the fade instead of moving only the
     * outgoing track. The queue keeps its pending pick, so if the new
     * position is still inside the crossfade window the fade restarts into
     * the same track, from its beginning.
     */
    fun seekTo(positionMs: Long) {
        leader?.let { return it.seekTo(positionMs.coerceAtLeast(0)) }
        if (active.track?.isRadio == true) return // live: nothing to seek in
        abortHandOff()
        val target = positionMs.coerceAtLeast(0)
        val ab = abRepeat
        if (ab is AbRepeat.Looping && (target < ab.aMs || target > ab.bMs)) {
            abRepeat = AbRepeat.Off
            publish()
        }
        active.player.seekTo(target)
    }

    /** ±15 s on long tracks. */
    fun skipBy(deltaMs: Long) {
        val duration = active.player.knownDurationMs ?: Long.MAX_VALUE
        seekTo((active.player.currentPosition + deltaMs).coerceIn(0, duration))
    }

    /** Playback speed; the pitch stays the same. */
    fun setRate(newRate: Float) {
        rate = newRate.coerceIn(0.25f, 4f)
        playRateChanged()
    }

    fun setSleepTimer(timer: SleepTimer) {
        sleep.start(timer)
        wakeTick()
        if (timer == SleepTimer.EndOfTrack && crossfading) {
            // Stop after the song that's playing: don't hand over to the next one.
            abortHandOff()
            queue.cancelPendingNext()
        }
        publish()
    }

    private var visualizerUsers = 0

    /**
     * The spectrum costs CPU per sample, so it's only measured while something shows it: Now Playing's
     * visualizer and the Settings previews each acquire it while on screen
     * and release it after, so one closing doesn't switch it off for the other.
     */
    fun acquireVisualizer() {
        visualizerUsers++
        visualizer.enabled = true
    }

    fun releaseVisualizer() {
        visualizerUsers = (visualizerUsers - 1).coerceAtLeast(0)
        visualizer.enabled = visualizerUsers > 0
    }

    /**
     * Lyrics on the lock screen / Android Auto: shows [line] in place of the
     * artist (null = the artist again). Called when the line being sung changes.
     */
    fun setNowPlayingLine(line: String?) {
        if (line == nowPlayingLine) return
        nowPlayingLine = line
        (_sessionPlayer.value as? QueueForwardingPlayer)?.lyricLine = line
    }

    /** Off -> mark A (here) -> mark B (here; loops A..B) -> off. */
    fun cycleAbRepeat() {
        if (active.track == null || following != null) return
        abRepeat = abRepeat.next(active.player.currentPosition)
        if (abRepeat is AbRepeat.Looping && crossfading) {
            abortHandOff()
            queue.cancelPendingNext()
        }
        publish()
    }

    fun positionMs(): Long = active.player.currentPosition

    fun cycleShuffleMode() = leader?.cycleShuffle() ?: editQueue { queue.cycleShuffleMode() }

    fun cycleRepeatMode() = leader?.cycleRepeat() ?: editQueue { queue.cycleRepeatMode() }

    /** This device's own mode, also while its buttons go to the other one. */
    fun setShuffleMode(mode: ShuffleMode) = editQueue { queue.setShuffleMode(mode) }

    fun setRepeatMode(mode: RepeatMode) = editQueue { queue.setRepeatMode(mode) }

    // Queue editing (Play next / Add to queue / Up next)

    /** Returns false if nothing was playing, in which case [tracks] start playing instead. */
    fun playNext(tracks: List<Track>): Boolean {
        if (tracks.isEmpty()) return false
        if (queue.isEmpty) {
            playQueue(tracks, 0)
            return false
        }
        editQueue { queue.playNext(tracks) }
        return true
    }

    /** Returns false if nothing was playing, in which case [tracks] start playing instead. */
    fun addToQueue(tracks: List<Track>): Boolean {
        if (tracks.isEmpty()) return false
        if (queue.isEmpty) {
            playQueue(tracks, 0)
            return false
        }
        editQueue { queue.addToQueue(tracks) }
        return true
    }

    fun moveUpcoming(entryId: Long, toIndex: Int) = editQueue { queue.moveUpcoming(entryId, toIndex) }

    fun removeUpcoming(entryId: Long) = editQueue { queue.removeUpcoming(entryId) }

    fun clearUpcoming() {
        if (following == null) editQueue { queue.clearUpcoming() }
    }

    /** Just the "Playing Next" songs. */
    fun clearQueued() {
        if (following == null) editQueue { queue.clearQueued() }
    }

    /** Plays queue entry [entryId] now (a tap in Up next). */
    fun jumpTo(entryId: Long) {
        if (following != null) return // Up next shows no other songs then
        val route = routing
        val track = if (route == null) null else _queue.value.let { it.upcoming + it.played }.firstOrNull { it.id == entryId }?.item
        val playsElsewhere = track != null && route?.chosen(listOf(track), 0) { jumpTo(entryId, play = false) } == true
        if (!playsElsewhere) jumpTo(entryId, play = true)
    }

    private fun jumpTo(entryId: Long, play: Boolean) {
        abortHandOff()
        if (queue.jumpTo(entryId)) queue.currentItem?.let { load(it, 0L, play) }
    }

    /** Every song in the queue, in queue order (for Save as playlist). */
    fun queuedTracks(): List<Track> = queue.items

    /**
     * Brings back last session's queue, paused where it was. Does nothing if
     * something has started playing meanwhile. Songs no longer in the
     * library (looked up with [trackFor]) are dropped.
     */
    fun restoreQueue(saved: SavedQueue<String>, position: SavedPosition?, trackFor: (String) -> Track?) {
        if (!queue.isEmpty) return
        val resolved = saved.mapItemsNotNull(trackFor) ?: return
        contextName = saved.context
        queue.restore(resolved)
        val track = queue.currentItem ?: return
        val startMs = position?.takeIf { it.uri == track.uri }?.positionMs ?: 0L
        following?.let { // the player is busy with the other device's song
            it.ownPositionMs = startMs
            return publish()
        }
        load(track, startMs = startMs, play = false)
    }

    // Sync: "Play on"

    /** The song on both, which only the other device's player chooses. */
    private class Following(var ownPositionMs: Long, val ownCountedUri: String?) {
        var track: Track? = null
        /** The connection went: this song plays to its end, with its own buttons again. */
        var finishing = false
        var shuffleMode = ShuffleMode.Off
        var repeatMode = RepeatMode.Off
    }

    /** Whether this player's buttons go to the other device now. */
    val isFollowing: Boolean get() = following?.finishing == false
    private val leader: PlayerRouting? get() = if (isFollowing) routing else null

    /** Sound comes out, or will as soon as it's loaded. */
    val isSounding: Boolean
        get() = active.player.run {
            playWhenReady && playbackSuppressionReason == Player.PLAYBACK_SUPPRESSION_REASON_NONE &&
                (playbackState == Player.STATE_READY || playbackState == Player.STATE_BUFFERING)
        }

    /** It would play, but a call or another app has the sound. */
    val isInterrupted: Boolean
        get() = active.player.run {
            if (playWhenReady) playbackSuppressionReason != Player.PLAYBACK_SUPPRESSION_REASON_NONE else soundTaken
        }

    val hasNext: Boolean get() = queue.hasNext

    /** The queue in play order and the current song's place in it. */
    fun playOrder(): Pair<List<Track>, Int> = following?.track?.let { listOf(it) to 0 } ?: queue.playOrder()

    /** Radio, podcasts and audiobooks only play on one device. */
    fun canShare(track: Track): Boolean = !track.isRadio && !isPodcast(track.uri)

    /** Plays at normal speed while the other device follows. */
    fun setLeading(on: Boolean) {
        if (leading == on) return
        // The other device's song, still playing to its end, becomes this device's own.
        if (on) following?.takeIf { it.finishing }?.track?.let { continueWith(it, active.player.currentPosition, isSounding) }
        leading = on
        playRateChanged()
    }

    private fun playRateChanged() {
        slots.forEach(::applyRate)
        updateBitPerfect()
        publish()
    }

    /** Music comes back from the other device: [track] in the queue if it's there, alone if not. */
    fun continueWith(track: Track, positionMs: Long, play: Boolean) {
        endFollowing()
        abortHandOff()
        queue.cancelPendingNext()
        when {
            queue.currentItem?.uri == track.uri && active.player.mediaItemCount > 0 -> {
                seekTo(positionMs)
                if (play) play() else pause()
            }
            queue.currentItem?.uri == track.uri || queue.jumpToFirst { it.uri == track.uri } ->
                queue.currentItem?.let { load(it, positionMs, play, exactStart = true) }
            else -> openQueue(listOf(track), 0, startMs = positionMs, play = play, exactStart = true)
        }
    }

    /** Puts the user's own song aside, paused, to play what the other device plays. */
    fun startFollowing() {
        following?.let {
            if (it.finishing) {
                it.finishing = false
                active.player.pause()
                publish()
            }
            return
        }
        abortHandOff()
        queue.cancelPendingNext()
        active.player.pause()
        rememberLongTrackPosition()
        abRepeat = AbRepeat.Off
        following = Following(heldForEdit?.positionMs ?: active.player.currentPosition, listening.countedUri)
        playRateChanged()
    }

    /** Plays [track] from exactly there, or waits there. */
    fun followSong(track: Track, positionMs: Long, play: Boolean) {
        val follow = following ?: return
        val loaded = follow.track?.uri == track.uri && active.player.mediaItemCount > 0 &&
            active.player.playbackState != Player.STATE_IDLE
        val timerDue = play && isEndOfSongTimerDue(follow, track)
        follow.track = track
        if (loaded) {
            if (!play) active.player.pause()
            active.player.seekTo(positionMs)
            if (play) active.player.play()
            publish()
        } else {
            load(track, positionMs, play && !timerDue, exactStart = true)
        }
        if (timerDue) {
            setSleepTimer(SleepTimer.Off)
            pause() // on both, as when the timer ends on the leader
        }
    }

    /** The leader goes on to [next] a little before this player has reached the end itself. */
    private fun isEndOfSongTimerDue(follow: Following, next: Track): Boolean {
        if (sleep.timer != SleepTimer.EndOfTrack || follow.track == null || follow.track?.uri == next.uri) return false
        // Not known while a song is still being opened: then it hasn't come near its end.
        val length = active.player.knownDurationMs ?: return false
        return length - active.player.currentPosition < TIMER_MARGIN_MS
    }

    /** Pauses only here; at [positionMs], if given. */
    fun followPause(positionMs: Long?) {
        if (following == null) return
        active.player.pause()
        if (positionMs != null && following?.track != null) active.player.seekTo(positionMs)
    }

    /** The other player's modes, for the buttons that change them. */
    fun followModes(shuffle: ShuffleMode, repeat: RepeatMode) {
        val follow = following ?: return
        if (follow.shuffleMode == shuffle && follow.repeatMode == repeat) return
        follow.shuffleMode = shuffle
        follow.repeatMode = repeat
        publish()
    }

    /** Gives the user's own queue back, paused where it was; with [finishSong], once this song has ended. */
    fun endFollowing(finishSong: Boolean = false) {
        val follow = following ?: return
        if (finishSong && isSounding) {
            follow.finishing = true
            publish()
            return
        }
        forgetFollowing()
        val own = queue.currentItem
        if (own != null) {
            load(own, follow.ownPositionMs, play = false, exactStart = true)
            listening.countedUri = follow.ownCountedUri // the same play goes on
        } else {
            active.player.pause()
            active.clearPlayer()
            publish()
        }
    }

    private fun forgetFollowing() {
        if (following == null) return
        // Closes its play in the log; without a track, nothing of it is saved as the user's own.
        listening.finish()
        following = null
        active.track = null
        playRateChanged()
    }

    /**
     * Runs a queue edit. The queue drops its next pick on any edit; if a
     * crossfade is already fading into that song and it's still next
     * afterwards, the fade carries on, otherwise it's dropped (and starts
     * again into the new next song on the next tick).
     */
    private fun editQueue(edit: () -> Unit) {
        val fadingInto = if (crossfading || gaplessQueued) queue.pendingNextEntry?.id else null
        edit()
        if (fadingInto != null) {
            val stillNext = queue.peekNext() && queue.pendingNextEntry?.id == fadingInto &&
                (queue.repeatMode != RepeatMode.One || crossfading) // a queued gapless song would still play
            if (!stillNext) {
                abortHandOff()
                queue.cancelPendingNext()
            }
        }
        publish()
    }

    /** 0-200. Applies immediately; call [saveVolume] when the user lets go of the slider. */
    fun setVolume(percent: Int) {
        volumePercent = percent.coerceIn(0, AppSettings.MAX_VOLUME_PERCENT)
        slots.forEach(::applyGain)
        publish()
    }

    fun saveVolume() {
        val percent = volumePercent
        store.update { it.copy(volumePercent = percent) }
    }

    // Tag edits

    /** The song whose file was taken away for a tag edit, and where to go on in it. */
    class FileEditHold internal constructor(internal val uri: String, internal var positionMs: Long) {
        private val sinceMs = SystemClock.elapsedRealtime()
        /** The edit never reported back (its screen was closed), so don't wait for it. */
        internal val isOverdue: Boolean get() = SystemClock.elapsedRealtime() - sinceMs > FILE_EDIT_TIMEOUT_MS
    }

    private var fileEdit: FileEditHold? = null

    /** The edit the current song is out of the player for; null if it's loaded, or another song is current. */
    private val heldForEdit: FileEditHold?
        get() = fileEdit?.takeIf { active.track?.uri == it.uri && active.player.mediaItemCount == 0 }

    /**
     * Stops reading [uri] while its file is rewritten (like the desktop's
     * writeTrackFile()): returns a hold if it was the playing track, to pass
     * to [resumeAfterFileEdit]; a crossfade into it is just dropped.
     */
    fun releaseFileForEdit(uri: String): FileEditHold? {
        if (crossfading && incoming.track?.uri == uri) abortHandOff() // the queue keeps its pick
        if (active.track?.uri != uri) return null
        abortHandOff()
        val hold = FileEditHold(uri, heldForEdit?.positionMs ?: active.player.currentPosition)
        active.clearPlayer()
        fileEdit = hold
        return hold
    }

    /**
     * Puts the edited track's new tags into the queue and, if it was playing,
     * reloads it where it was -- unless another song was started meanwhile.
     * The player kept its play/pause state, with any change made since.
     */
    fun resumeAfterFileEdit(updated: Track, hold: FileEditHold?) {
        queue.updateItems { if (it.uri == updated.uri) updated else it }
        if (hold != null && hold === heldForEdit) {
            val slot = active
            slot.track = updated
            slot.player.setMediaItem(updated.toMediaItem(), hold.positionMs)
            slot.player.prepare()
        }
        following?.let { if (it.track?.uri == updated.uri) it.track = updated }
        if (hold === fileEdit) fileEdit = null
        publish()
        onChange?.invoke(true)
    }

    // Internals

    private fun advance(fromAutoAdvance: Boolean) {
        following?.let { follow ->
            // The other device chooses what's next; here, the end of the song is the end.
            if (follow.finishing) {
                endFollowing()
            } else if (sleep.timer == SleepTimer.EndOfTrack) {
                setSleepTimer(SleepTimer.Off)
                pause()
            }
            return
        }
        if (queue.isEmpty) return
        if (fromAutoAdvance && sleep.timer == SleepTimer.EndOfTrack) {
            // Sleep timer "end of current song": stop here, rewound.
            setSleepTimer(SleepTimer.Off)
            active.player.pause()
            active.player.seekTo(0)
            return
        }
        if (fromAutoAdvance && queue.repeatMode == RepeatMode.One) {
            listening.countedUri = null // each repeat counts as a play
            active.track?.let(listening::start)
            active.player.seekTo(active.beginMs)
            active.player.play()
            return
        }
        if (queue.moveNext()) {
            queue.currentItem?.let(::load)
        }
        // else: end of the queue -- stays stopped on the last track
    }

    /** Hard cut to [track] on the active player. */
    private fun load(track: Track) = load(track, startMs = 0L, play = true)

    private fun load(track: Track, startMs: Long, play: Boolean, exactStart: Boolean = false) {
        rememberLongTrackPosition() // of the song being left
        if (!play) active.player.pause()
        val slot = active
        // Back to a song whose file is still being rewritten: resumeAfterFileEdit loads it.
        val edit = fileEdit?.takeIf { it.uri == track.uri && !it.isOverdue }
        if (edit != null) slot.clearPlayer()
        prepareSlot(slot, track)
        songStarted()
        slot.player.volume = 1f
        val start = if (startMs == 0L && !exactStart) longTrackPositions.resumePositionFor(track) ?: slot.beginMs else startMs
        if (edit != null) {
            edit.positionMs = start
        } else {
            slot.player.setMediaItem(track.toMediaItem(), start)
            slot.player.prepare()
        }
        if (play) slot.player.play()
        publish()
        onChange?.invoke(true)
    }

    /** Sets [slot] up for [track]: its analysis, silence trim (smart transitions), normal speed, gain. */
    private fun prepareSlot(slot: PlayerSlot, track: Track) {
        slot.track = track
        slot.replayGainDb = 0f // until this file's tags are read, see onTracksChanged
        slot.analysis = analysisStore.analysisFor(track)
        slot.rateFactor = 1f
        slot.effects.heardSound = false
        applyRate(slot)
        applySkipSilence(slot)
        // Following, the other device's positions count from the real start.
        slot.trimTo(slot.analysis.takeIf { following == null && store.settings.value.smartEnabled })
        applyGain(slot)
    }

    private fun applyRate(slot: PlayerSlot) {
        slot.player.playbackParameters = PlaybackParameters(playRate * slot.rateFactor, pitch)
    }

    private fun effectiveRate(slot: PlayerSlot): Float = playRate * slot.rateFactor

    private fun songStarted() {
        listening.countedUri = null
        abRepeat = AbRepeat.Off
        setLiveTitle(null)
        active.track?.let(listening::start)
    }

    private fun setLiveTitle(title: String?) {
        if (title == liveTitle) return
        liveTitle = title
        (_sessionPlayer.value as? QueueForwardingPlayer)?.liveTitle = title
        publish()
    }

    private fun tick() {
        val now = System.currentTimeMillis()
        followOutputChanges()
        if (sleep.hasRunOut(now)) {
            pause()
            setSleepTimer(SleepTimer.Off)
        }

        val player = active.player
        listening.tick(now, player.isPlaying)
        val track = active.track ?: return
        listening.saveCheckpointIfDue(now)
        // Radio is live: no position to save, no play count, no crossfade or end. Only the sleep timer's fade.
        if (track.isRadio) {
            updateSleepFade(player.currentPosition, Long.MAX_VALUE)
            return
        }
        val length = player.knownDurationMs ?: return
        val cursor = player.currentPosition
        listening.setLength(length)

        if (following != null) {
            // Joined somewhere in the song, so only what was really heard counts; and the position isn't the user's own.
            listening.countIfHeard(track)
            updateSleepFade(cursor, length)
            return
        }
        savePositionIfDue(now, track, cursor)
        if (player.isPlaying) trackProgress(track, cursor, length)
        updateSleepFade(cursor, length)
        if (crossfading) {
            updateCrossfade(cursor, length)
            return
        }
        easeRateBack()
        if (player.isPlaying) approachEnd(cursor, length)
    }

    private fun followOutputChanges() {
        val settings = store.settings.value
        sharedEffects.updateTone(settings)
        slots.forEach(::applySkipSilence)
        // The song's format is only known once its audio starts.
        if (settings.bitPerfectUsb && bitPerfect.isUndecidedFor(active.player.audioFormat)) updateBitPerfect()
    }

    /** While playing, remembers the position every few seconds in case the app is killed. */
    private fun savePositionIfDue(now: Long, track: Track, cursor: Long) {
        if (!active.player.isPlaying || now - lastPositionSaveMs < POSITION_SAVE_INTERVAL_MS) return
        lastPositionSaveMs = now
        queueStore.savePosition(track.uri, cursor)
        if (now - lastLongPositionSaveMs < LONG_POSITION_SAVE_INTERVAL_MS) return
        lastLongPositionSaveMs = now
        rememberLongTrackPosition()
    }

    private fun trackProgress(track: Track, cursor: Long, length: Long) {
        val ab = abRepeat
        if (ab is AbRepeat.Looping && cursor >= ab.bMs) active.player.seekTo(ab.aMs)
        listening.countAtPosition(track, cursor, length)
        if (length > 0 && cursor >= length - PODCAST_PLAYED_WITHIN_MS && isPodcast(track.uri)) {
            songData.setPlayed(track.uri, true)
        }
    }

    /** Glides back to normal speed after a beat-matched crossfade. */
    private fun easeRateBack() {
        if (active.rateFactor == 1f) return
        val difference = 1f - active.rateFactor
        active.rateFactor = if (abs(difference) < 0.002f) 1f else active.rateFactor + difference * 0.06f
        applyRate(active)
    }

    private fun approachEnd(cursor: Long, length: Long) {
        // Smart transitions: the trimmed end (silence after the music) counts as the end.
        if (active.endMs < length - 300 && cursor >= active.endMs) {
            if (gaplessQueued) active.player.seekToNextMediaItem() else advance(fromAutoAdvance = true)
            return
        }
        if (sleep.timer != SleepTimer.EndOfTrack && abRepeat == AbRepeat.Off && queue.repeatMode != RepeatMode.One) {
            prepareHandOff(cursor, length)
        }
    }

    /**
     * Lines up the next song before this one ends: a crossfade, or a
     * gapless hand-off (the next song queued in this player, which starts it
     * on the exact sample this one ends) -- the iOS app's prepareHandOff().
     */
    private fun prepareHandOff(cursor: Long, length: Long) {
        if (gaplessQueued) return
        val settings = store.settings.value
        val end = minOf(active.endMs, length)
        val remaining = (end - cursor) / effectiveRate(active)
        val fade = settings.crossfadeSeconds * 1000f
        // Don't decide anything until the end is near.
        if (remaining > maxOf(fade * 2.5f, 12_000f)) return
        if (!queue.peekNext()) return
        val next = queue.pendingNextItem ?: return
        val current = active.track ?: return

        // Bit-perfect output can't mix two songs: they play gapless instead.
        val useCrossfade = settings.crossfadeEnabled && !bitPerfect.isActive && length > fade * 2 &&
            !(settings.smartEnabled && isSameAlbum(current, next))
        if (useCrossfade) {
            val fadeLength = if (settings.smartEnabled) smartFadeLength(fade, end) else fade
            if (remaining <= fadeLength) startCrossfade(next, fadeLength)
        } else if (remaining <= GAPLESS_QUEUE_AHEAD_MS) {
            // Queued well ahead, so the player has the next file open in time.
            active.player.addMediaItem(next.toMediaItem())
            gaplessQueued = true
            Log.i(TAG, "Gapless: queued ${next.fileName}")
        }
    }

    /**
     * Songs of the same album stay gapless (live albums, DJ mixes). The artist
     * must match too: untagged songs get their folder's name as album ("Music").
     */
    private fun isSameAlbum(current: Track, next: Track): Boolean =
        current.album.isNotBlank() &&
            current.album.trim().equals(next.album.trim(), ignoreCase = true) &&
            current.artist.trim().equals(next.artist.trim(), ignoreCase = true)

    private fun smartFadeLength(fade: Float, end: Long): Float {
        val analysis = active.analysis ?: return fade
        val outro = end - analysis.outroStartMs
        return if (outro > fade) minOf(outro.toFloat(), fade * 2, 12_000f) else fade
    }

    /** The gapless hand-off happened: the active player moved on to the queued song. */
    private fun completeGapless() {
        gaplessQueued = false
        val slot = active
        slot.track?.let(longTrackPositions::clearFinished)
        queue.commitPendingNext()
        val track = queue.currentItem ?: return
        prepareSlot(slot, track)
        songStarted()
        val index = slot.player.currentMediaItemIndex
        if (index > 0) slot.player.removeMediaItems(0, index) // the finished song
        if (slot.beginMs > 0) slot.player.seekTo(slot.beginMs)
        publish()
        onChange?.invoke(true)
    }

    /** Takes a queued gapless song back out of the active player. */
    private fun cancelGapless() {
        if (!gaplessQueued) return
        gaplessQueued = false
        val player = active.player
        val after = player.currentMediaItemIndex + 1
        if (after < player.mediaItemCount) player.removeMediaItems(after, player.mediaItemCount)
    }

    private fun updateSleepFade(cursor: Long, length: Long) {
        sleep.updateFade(
            fading = store.settings.value.sleepFadeOut && active.player.isPlaying,
            songLeftMs = (length - cursor) / playRate,
        )
    }

    /** Saves (or clears, near the start or end) the position of the long track or episode that's playing. */
    private fun rememberLongTrackPosition() {
        val track = active.track ?: return
        if (following != null) return
        if (heldForEdit != null) return // the empty player is at 0; saved when it was stopped
        val duration = active.player.knownDurationMs ?: track.durationMs
        longTrackPositions.save(track.uri, active.player.currentPosition, duration)
    }

    private fun newSlot(): PlayerSlot {
        val effects = sharedEffects.newProcessor()
        return PlayerSlot(effects, buildPlayer(appContext, effects, audioAttributes)).also {
            it.player.addListener(SlotListener(it))
        }
    }

    /**
     * The slot to fade the next song in on. A new one gets what the changes
     * so far set on the slots there were; the audio attributes come with the
     * player, and rate, silence skipping and gain with [prepareSlot].
     */
    private fun ensureIncoming(): PlayerSlot {
        if (slots.size == 1) {
            slots += newSlot().apply {
                effects.limiterEnabled = store.settings.value.limiterEnabled
                effects.bypass = bitPerfect.isActive
            }
        }
        return incoming
    }

    private fun startCrossfade(next: Track, fadeLength: Float) {
        val slot = ensureIncoming()
        prepareSlot(slot, next)
        slot.player.volume = 0f
        var startMs = slot.beginMs
        var waitMs = 0L
        if (store.settings.value.beatMatchEnabled) {
            matchBeats(slot)?.let { match ->
                slot.rateFactor = match.rateFactor
                applyRate(slot)
                startMs = match.startMs
                waitMs = match.waitMs
            }
        }
        Log.i(TAG, "Crossfade ${fadeLength.toInt()} ms into ${next.fileName}, start $startMs ms, " +
            "beat wait $waitMs ms, tempo x${slot.rateFactor}")
        slot.player.setMediaItem(next.toMediaItem(), startMs)
        slot.player.prepare()
        fadeLengthMs = maxOf(fadeLength, 1_000f)
        crossfading = true
        if (waitMs <= 0) slot.player.play() else playOnBeat(slot, waitMs)
    }

    /** Starts [slot] on the outgoing song's beat: once the player is ready, waits out the rest. */
    private fun playOnBeat(slot: PlayerSlot, waitMs: Long) {
        val target = SystemClock.elapsedRealtime() + waitMs
        beatStartJob = scope.launch {
            while (slot.player.playbackState != Player.STATE_READY && SystemClock.elapsedRealtime() < target) delay(5)
            delay((target - SystemClock.elapsedRealtime()).coerceAtLeast(0))
            if (crossfading && slot === incoming && active.player.playWhenReady) slot.player.play()
        }
    }

    private fun matchBeats(slot: PlayerSlot): BeatMatch? {
        val outgoing = active.analysis ?: return null
        val next = slot.analysis ?: return null
        return beatMatch(
            outgoing = outgoing,
            positionMs = active.player.currentPosition,
            rate = effectiveRate(active),
            incoming = next,
            incomingBeginMs = slot.beginMs,
        )
    }

    private fun updateCrossfade(cursor: Long, length: Long) {
        val remaining = (minOf(active.endMs, length) - cursor) / effectiveRate(active)
        val progress = 1f - (remaining / fadeLengthMs).coerceIn(0f, 1f)
        active.player.volume = 1f - progress
        // The incoming song may not have started yet (beat-matched start on a beat).
        incoming.player.volume = progress
        if (remaining <= 50 || active.player.playbackState == Player.STATE_ENDED) {
            finalizeCrossfade()
        }
    }

    /** The faded-in player becomes the active one (the desktop's finalizeCrossfade()). */
    private fun finalizeCrossfade() {
        if (!crossfading) return
        crossfading = false
        beatStartJob?.cancel()
        beatStartJob = null
        // Still waiting for its beat (the outgoing song ran out first): start it now.
        if (!incoming.player.isPlaying && active.player.playWhenReady) incoming.player.play()
        rememberLongTrackPosition()
        val old = active
        activeIndex = 1 - activeIndex
        songStarted()

        // Hand audio focus over: only the active player holds it, or the two would take it from each other.
        active.player.setAudioAttributes(audioAttributes, true)
        active.player.volume = 1f
        old.player.setAudioAttributes(audioAttributes, false)
        old.unload()
        old.rateFactor = 1f
        applyRate(old)

        // The visualizer follows the player that's heard.
        old.effects.visualizer = null
        active.effects.visualizer = visualizer

        queue.commitPendingNext()
        _sessionPlayer.value = QueueForwardingPlayer(active.player, this).also {
            it.lyricLine = nowPlayingLine
            it.liveTitle = liveTitle
        }
        publish()
        onChange?.invoke(true)
    }

    /**
     * Drops a hand-off in progress (a fade, or a queued gapless song),
     * leaving the current track playing at full volume. Doesn't touch the queue.
     */
    private fun abortHandOff() {
        cancelGapless()
        if (!crossfading) return
        crossfading = false
        beatStartJob?.cancel()
        beatStartJob = null
        incoming.unload()
        active.player.volume = 1f
    }

    private fun applyAudioSettings(settings: AppSettings) {
        val old = appliedSettings
        appliedSettings = settings
        sharedEffects.updateCorrectionAndChannels(settings)
        applyPitch(settings)
        sharedEffects.updateTone(settings, force = true)
        slots.forEach { it.effects.limiterEnabled = settings.limiterEnabled }
        sharedEffects.updateEqualizerAndSpace(settings)
        applyAudioAttributes(settings)
        slots.forEach(::applyGain)
        updateBitPerfect()
        applyTransitionSettings(old, settings)
    }

    private fun applyPitch(settings: AppSettings) {
        val newPitch = pitchFactor(settings.karaokeKeySemitones)
        if (newPitch == pitch) return
        pitch = newPitch
        slots.forEach(::applyRate)
    }

    private fun applyAudioAttributes(settings: AppSettings) {
        val attributes = audioAttributesFor(settings)
        if (attributes == audioAttributes) return
        audioAttributes = attributes
        // Only the active player holds audio focus (see the crossfade hand-off).
        slots.forEach { it.player.setAudioAttributes(attributes, it === active) }
    }

    private fun applyTransitionSettings(old: AppSettings?, settings: AppSettings) {
        if (!settings.crossfadeEnabled && crossfading) abortHandOff()
        // Trim points only change for songs loaded from now on; the current one keeps its own.
        if (old != null && old.smartEnabled != settings.smartEnabled && !crossfading) {
            abortHandOff()
            queue.cancelPendingNext()
        }
        if (old == null || old.harmonicEnabled != settings.harmonicEnabled) {
            queue.smartOrder = if (settings.harmonicEnabled) {
                { items, start -> harmonicOrder(items, start, analysisStore::analysisFor) }
            } else null
            if (old != null) editQueue { queue.reshuffle() }
        }
    }

    /**
     * Skip silence: podcasts skip every pause; songs only the silence before
     * their first sound and in their last [SONG_END_SILENCE_MS] (a pause
     * mid-song is part of the music). Radio never. Checked on every tick.
     */
    private fun applySkipSilence(slot: PlayerSlot) {
        val settings = store.settings.value
        val track = slot.track
        val skip = when {
            track == null || track.isRadio || following != null -> false
            isPodcast(track.uri) -> settings.skipSilencePodcasts
            !settings.skipSilenceSongs -> false
            !slot.effects.heardSound -> true
            else -> {
                val length = slot.player.knownDurationMs ?: return
                length - slot.player.currentPosition < SONG_END_SILENCE_MS
            }
        }
        slot.skipSilence(skip)
    }

    /** Bit-perfect USB output, if it can be; the effects are then bypassed on both players. */
    private fun updateBitPerfect() {
        bitPerfect.update(
            wanted = store.settings.value.bitPerfectUsb,
            format = active.player.audioFormat,
            normalSpeedAndKey = playRate == 1f && pitch == 1f,
        )
        slots.forEach { it.effects.bypass = bitPerfect.isActive }
    }

    /** The desktop's baseVolumeFor(): volume x ReplayGain (if on) x EQ post-gain (if the EQ is on). */
    private fun applyGain(slot: PlayerSlot) {
        val settings = store.settings.value
        var gain = volumePercent / 100f
        if (settings.replayGainEnabled) gain *= dbToLinear(slot.replayGainDb)
        if (settings.eqEnabled) gain *= dbToLinear(settings.eqPostGainDb)
        slot.effects.gain = gain * sleep.volume
    }

    private fun publish() {
        val follow = following
        val current = follow?.track ?: queue.currentItem
        publishState(follow, current)
        publishQueue(follow, current)
        onChange?.invoke(false)
    }

    private fun publishState(follow: Following?, current: Track?) {
        val player = active.player
        val theirs = follow?.takeIf { !it.finishing } // after that the buttons are this device's own again
        _state.value = PlaybackState(
            current = current,
            isPlaying = player.isPlaying,
            durationMs = player.knownDurationMs ?: current?.durationMs ?: 0L,
            shuffleMode = theirs?.shuffleMode ?: queue.shuffleMode,
            repeatMode = theirs?.repeatMode ?: queue.repeatMode,
            volumePercent = volumePercent,
            rate = playRate,
            sleepTimer = sleep.timer,
            sleepEndsAtMs = sleep.endsAtMs,
            abRepeat = abRepeat,
            liveTitle = liveTitle,
        )
    }

    private fun publishQueue(follow: Following?, current: Track?) {
        val queueChanged = queue.version != publishedQueueVersion
        if (queueChanged) {
            publishedQueueVersion = queue.version
            scheduleQueueSave()
        }
        if (follow != null) {
            // Up next would show the user's own songs under one that isn't among them.
            _queue.value = QueueSnapshot(current = current?.let { QueueEntry(FOLLOWED_ENTRY, it) })
        } else if (queueChanged || _queue.value.current?.id == FOLLOWED_ENTRY) {
            _queue.value = queue.snapshot(contextName)
        }
    }

    /** Saves the queue a moment after it last changed, so a burst of edits is one write. */
    private fun scheduleQueueSave() {
        queueSaveJob?.cancel()
        queueSaveJob = scope.launch {
            delay(QUEUE_SAVE_DELAY_MS)
            queueStore.save(queue.save()?.let { saved -> saved.mapItemsNotNull { it.uri }?.copy(context = contextName) })
        }
    }

    private inner class SlotListener(private val slot: PlayerSlot) : Player.Listener {

        override fun onIsPlayingChanged(isPlaying: Boolean) {
            wakeTick()
            if (slot !== active) return
            if (isPlaying) consecutiveFailures = 0
            // Paused (or stopped): where to resume next launch.
            if (!isPlaying) {
                if (following == null) slot.track?.let { queueStore.savePosition(it.uri, slot.player.currentPosition) }
                rememberLongTrackPosition()
            }
            publish()
        }

        override fun onPlaybackStateChanged(playbackState: Int) {
            wakeTick()
            if (slot !== active) return
            if (playbackState == Player.STATE_ENDED) {
                // Crossfade-off path, or a fade that couldn't start (end of queue).
                if (crossfading) finalizeCrossfade() else advance(fromAutoAdvance = true)
            }
            publish()
        }

        /**
         * Pause/play from anywhere (the app, the notification, a phone call
         * taking audio focus, headphones unplugged) lands on the active
         * player; the track fading in follows it, so it never keeps playing
         * on its own.
         */
        override fun onPlayWhenReadyChanged(playWhenReady: Boolean, reason: Int) {
            if (slot === active && crossfading) {
                incoming.player.playWhenReady = playWhenReady
            }
            if (slot !== active) return
            soundTaken = !playWhenReady && (reason == Player.PLAY_WHEN_READY_CHANGE_REASON_AUDIO_FOCUS_LOSS ||
                reason == Player.PLAY_WHEN_READY_CHANGE_REASON_AUDIO_BECOMING_NOISY)
            onChange?.invoke(true)
        }

        override fun onPlaybackSuppressionReasonChanged(playbackSuppressionReason: Int) {
            if (slot === active) onChange?.invoke(true)
        }

        override fun onPositionDiscontinuity(oldPosition: Player.PositionInfo, newPosition: Player.PositionInfo, reason: Int) {
            if (slot === active && reason == Player.DISCONTINUITY_REASON_SEEK) onChange?.invoke(true)
        }

        override fun onMediaItemTransition(mediaItem: MediaItem?, reason: Int) {
            // The active player reached the queued gapless song (on its own, or skipped there at a trimmed end).
            if (slot !== active || !gaplessQueued) return
            if (reason != Player.MEDIA_ITEM_TRANSITION_REASON_AUTO && reason != Player.MEDIA_ITEM_TRANSITION_REASON_SEEK) return
            if (mediaItem?.mediaId == queue.pendingNextItem?.uri) completeGapless() else cancelGapless()
        }

        /** Radio stations send what's playing as ICY metadata ("Artist - Title"). */
        override fun onMetadata(metadata: Metadata) {
            if (slot !== active || slot.track?.isRadio != true) return
            for (i in 0 until metadata.length()) {
                val icy = metadata[i] as? IcyInfo ?: continue
                setLiveTitle(icy.title?.trim()?.takeIf { it.isNotEmpty() })
            }
        }

        override fun onTracksChanged(tracks: Tracks) {
            slot.replayGainDb = readReplayGainDb(tracks) ?: 0f
            applyGain(slot)
        }

        override fun onPlayerError(error: PlaybackException) {
            when {
                slot !== active -> dropFailedFade(error)
                slot.track?.isRadio == true && error.errorCode == PlaybackException.ERROR_CODE_BEHIND_LIVE_WINDOW -> {
                    slot.player.seekToDefaultPosition()
                    slot.player.prepare()
                }
                following != null -> {
                    // Not the user's queue: nothing to skip to, and no message for a song they didn't choose here.
                    Log.w(TAG, "Couldn't play along", error)
                    if (following?.finishing == true) endFollowing() else publish()
                }
                else -> skipFailedSong(error)
            }
        }

        /**
         * Like the iOS app: skips it with a short message instead of stopping the queue
         * (up to a run of failures, so a queue of missing files doesn't spin).
         */
        private fun skipFailedSong(error: PlaybackException) {
            val track = slot.track
            Log.w(TAG, "Couldn't play ${track?.fileName}", error)
            abortHandOff()
            consecutiveFailures++
            val wasPlaying = slot.player.playWhenReady
            val skipped = consecutiveFailures <= MAX_SKIPPED_IN_A_ROW && wasPlaying && queue.moveNext()
            val name = track?.title?.ifEmpty { track.fileName }.orEmpty()
            _errors.tryEmit(if (skipped) PlaybackError.Skipped(name) else PlaybackError.Failed(name))
            if (skipped) queue.currentItem?.let(::load) else publish()
        }

        /**
         * The next track failed to load for a crossfade: it gets another go
         * (and reports the error) on the normal advance.
         */
        private fun dropFailedFade(error: PlaybackException) {
            Log.w(TAG, "Crossfade preload failed for ${slot.track?.fileName}", error)
            abortHandOff()
            queue.cancelPendingNext()
        }
    }

    companion object {
        /** With this little left, the leader's next song counts as the end of this one. */
        private const val TIMER_MARGIN_MS = 15_000L
        /** The one song in [queueState] while following. */
        private const val FOLLOWED_ENTRY = -1L
        /** Tracks this long get ±15 s buttons and remember where you stopped. */
        const val LONG_TRACK_MS = 10 * 60_000L
        /** A podcast episode counts as played once this close to its end (outros, ads). */
        const val PODCAST_PLAYED_WITHIN_MS = 30_000L
        private const val TAG = "PlaybackManager"
        private const val FAST_TICK_MS = 100L
        /** Paused / stopped: the sleep timer is still checked this often. */
        private const val IDLE_TICK_MS = 1_000L
        private const val POSITION_SAVE_INTERVAL_MS = 5_000L
        private const val LONG_POSITION_SAVE_INTERVAL_MS = 60_000L
        private const val QUEUE_SAVE_DELAY_MS = 1_000L
        private const val RESTART_THRESHOLD_MS = 3_000L
        /** How early the next song is queued for a gapless hand-off. */
        private const val GAPLESS_QUEUE_AHEAD_MS = 10_000f
        private const val MAX_SKIPPED_IN_A_ROW = 10
        /** Rewriting a song's file for a tag edit takes seconds; after this long nobody is coming back with it. */
        private const val FILE_EDIT_TIMEOUT_MS = 60_000L
        /** Songs' skip silence covers this much of the end (a long silent outro, not a pause). */
        private const val SONG_END_SILENCE_MS = 10_000L
    }
}
