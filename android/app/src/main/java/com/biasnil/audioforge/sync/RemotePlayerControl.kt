package com.biasnil.audioforge.sync

import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.playback.PlayerRouting
import com.biasnil.audioforge.playback.RepeatMode
import com.biasnil.audioforge.playback.ShuffleMode
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException
import java.util.Base64
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import kotlin.coroutines.ContinuationInterceptor
import kotlin.coroutines.CoroutineContext
import kotlin.math.abs

/** Limits for a cover that's sent (docs/sync/SYNC_PROTOCOL.md, 9.1). */
const val MAX_ART_SIDE = 512
const val MAX_ART_BYTES = 300 * 1024

/**
 * Playing across two devices (docs/sync/SYNC_PROTOCOL.md, section 9): sends
 * this player's state, does what the other device asks of it, and controls
 * the other one. On "Both", one player leads and the other follows it.
 *
 * Everything here runs in [scope], on the main thread, where the player
 * lives; the link's handlers only hop over to it. Make it there, too.
 *
 * [entryOf], [trackOf] and [pairs] are also asked from other threads, a
 * whole queue at a time. [trackOf] must give null for hidden songs.
 */
class RemotePlayerControl(
    private val scope: CoroutineScope,
    private val link: SyncLink,
    private val pairs: SongPairs,
    private val local: LocalPlayer,
    /** The entry id for a song's URI. */
    private val entryOf: (uri: String) -> String,
    private val trackOf: (entry: String) -> Track?,
    /** Settings: "Allow control from the other device". */
    private val allowControl: () -> Boolean,
    /** Copies a song to the other device; its entry there, or null. */
    private val copyThere: suspend (Track) -> String?,
    private val coverOf: suspend (Track) -> ByteArray?,
    /** For going through long lists. */
    private val background: CoroutineContext = Dispatchers.Default,
) : RemoteControl {

    private enum class Role(val sent: String) { None("none"), Leader("leader"), Follower("follower") }

    /** The leader's song, as last heard. */
    private class Followed {
        var entry: String? = null
        /** Null: this device doesn't have it, and stays quiet. */
        var track: Track? = null
        var playing = false
        /** The leader was at [posMs] at [since] (this device's clock). */
        var posMs = 0L
        var since = 0L
        /** When the last `group.play` came. */
        var heardAt = 0L
        /** A call or another app took the sound here: quiet until the user presses play. */
        var held = false

        fun positionAt(now: Long): Long = if (playing) posMs + (now - since) else posMs
    }

    private class Command(val name: String, val fields: JSONObject) {
        /** Comes in a stream while the user drags; only the last one matters. */
        val fromSlider = name == "seek" || name == "volume"
    }

    /** What [copyAndPlay] copies, and what to do then. */
    private class Missing(val track: Track, val again: suspend () -> Unit)

    private val main = checkNotNull(scope.coroutineContext[ContinuationInterceptor])

    private val _player = MutableStateFlow<RemotePlayer?>(null)
    override val player: StateFlow<RemotePlayer?> = _player.asStateFlow()
    private val _playOn = MutableStateFlow(PlayOn.Here)
    override val playOn: StateFlow<PlayOn> = _playOn.asStateFlow()
    private val _cover = MutableStateFlow<ByteArray?>(null)
    override val cover: StateFlow<ByteArray?> = _cover.asStateFlow()
    private val _notices = MutableStateFlow<RemoteNotice?>(null)
    override val notices: StateFlow<RemoteNotice?> = _notices.asStateFlow()

    /** The other player as last heard, also after the connection went: for bringing the music back. */
    private var lastHeard: RemotePlayer? = null
    private var heardConnection = 0
    private var heardSeq = 0L
    private var connection: Int? = null

    private var role = Role.None
    /** The connection "Both" was started on: it ends with it. */
    private var groupConnection: Int? = null
    /** `group.start` is on its way. */
    private var starting = false
    private val followed = Followed()
    /** The other clock minus this one; null until measured. */
    private var clockOffset: Long? = null
    /** The same, from the last state: off by the time that took. */
    private var roughOffset: Long? = null
    private var groupJob: Job? = null
    private var startJob: Job? = null
    /** The song [RemoteNotice.OnlyHere] was last shown for. */
    private var toldMissing: String? = null

    private var missing: Missing? = null
    /** Partners from [copyThere], until [pairs] has them. */
    private val copied = ConcurrentHashMap<String, String>()
    /** Goes up with every [setPlayOn], so that a copy that took long doesn't undo a later choice. */
    private var choices = 0

    /** Requests from the other device, one after the other as they came. Nothing in it may [SyncLink.ask]. */
    private val inOrder = Mutex()
    /** The user's own changes of where music plays. */
    private val choosing = Mutex()
    private val commands = ArrayDeque<Command>()
    private val commandWake = Channel<Unit>(Channel.CONFLATED)
    private val stateWake = Channel<Unit>(Channel.CONFLATED)
    private val groupWake = Channel<Unit>(Channel.CONFLATED)
    /** One cover is read at a time, however many are asked for. */
    private val readingCover = Mutex()

    init {
        local.routing = Routing()
        listen()
        launched { link.peer.collect(::peerChanged) }
        launched { watchLocal() }
        launched { sendStates() }
        launched { sendCommands() }
        launched { followCover() }
    }

    /** Nothing that goes wrong here may end the app: the scope is the whole app's. */
    private fun launched(block: suspend () -> Unit): Job = scope.launch {
        try {
            block()
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            // Lost, late or broken: the next state or message sets it right.
        }
    }

    private fun listen() {
        link.on("player.state") { message ->
            val from = link.peer.value?.connection
            val at = link.clock()
            // Not waited for: a message without an answer mustn't hold up the ones behind it.
            if (from != null) launched { stateHeard(message.json, from, at) }
        }
        link.on("player.do") { message -> answering { doCommand(message.json) } }
        link.on("art.get") { message -> sendCover(message) }
        link.on("group.start") { answering { groupStarted() } }
        link.on("group.play") { message ->
            val at = link.clock()
            answering { groupPlay(message.json, at) }
        }
        link.on("group.pause") { message -> launched { inOrder.withLock { groupPaused(message.json) } } }
        link.on("group.stop") { message ->
            if (message.isRequest) answering { endGroup() } else launched { inOrder.withLock { endGroup() } }
        }
    }

    private suspend fun answering(block: suspend () -> Unit) = withContext(main) { inOrder.withLock { block() } }

    override fun noticeShown() {
        _notices.value = null
    }

    private fun notice(what: RemoteNotice) {
        _notices.value = what
    }

    private fun report(e: SyncException) = notice(if (e.code == "denied") RemoteNotice.NotAllowed else RemoteNotice.DidNotWork)

    // --- The connection and the local player ---------------------------------

    private fun peerChanged(peer: SyncPeer?) {
        val now = peer?.connection
        if (now == connection) return
        connection = now
        // The new connection's first messages can be handled before this runs.
        if (role != Role.None && groupConnection != now) endGroup(finishSong = true)
        if (heardConnection != now) {
            _player.value = null
            clockOffset = null
            roughOffset = null
        }
        commands.clear() // too late for them now
        stateWake.trySend(Unit)
    }

    private suspend fun watchLocal() {
        var moves = local.state.value.moves
        local.state.collect { now ->
            stateWake.trySend(Unit)
            val moved = now.moves != moves
            moves = now.moves
            if (moved && role == Role.Leader) groupWake.trySend(Unit)
            if (role == Role.Follower && now.interrupted && !followed.held && followed.playing && followed.track != null) {
                followed.held = true
                startJob?.cancel()
                local.followPause(null) // or it would go on by itself after the call
            }
            // Started again on this device, on the lock screen for example: the music is here now, not on both.
            if (role == Role.None && _playOn.value == PlayOn.There && now.playing && !choosing.isLocked) {
                _playOn.value = PlayOn.Here
                if (_player.value?.playing == true) command("pause")
            }
        }
    }

    // --- State ---------------------------------------------------------------

    private suspend fun sendStates() {
        var sentOn: Int? = null
        var seq = 0L
        while (true) {
            val peer = link.peer.value?.takeIf { "player" in it.can }
            if (peer != null) {
                if (peer.connection != sentOn) seq = 0
                sentOn = peer.connection
                try {
                    link.tell("player.state", stateMessage(++seq))
                } catch (e: IOException) {
                    // Gone: the next connection gets it.
                }
                delay(STATE_GAP_MS) // a slider moves many times a second
            }
            val now = local.state.value
            if (peer != null && now.playing && now.track?.isRadio != true) withTimeoutOrNull(STATE_EVERY_MS) { stateWake.receive() } else stateWake.receive()
        }
    }

    private fun stateMessage(seq: Long): JSONObject {
        val now = local.state.value
        val track = now.track
        val live = track?.isRadio == true
        return JSONObject().apply {
            put("seq", seq)
            put("playing", now.playing)
            if (track != null && !live) put("e", entryOf(track.uri))
            put("title", (now.liveTitle ?: track?.let { it.title.ifEmpty { it.fileName.substringBeforeLast('.') } }).orEmpty().take(MAX_TEXT))
            put("artist", (if (live && now.liveTitle != null) track?.title else track?.artist).orEmpty().take(MAX_TEXT))
            put("durMs", if (live) 0 else now.durationMs)
            put("posMs", if (live || track == null) 0 else local.positionMs())
            put("at", link.clock())
            put("volume", now.volume)
            put("shuffle", now.shuffle.sent)
            put("repeat", now.repeat.sent)
            put("next", now.hasNext)
            put("prev", track != null && !live)
            put("live", live)
            put("rate", now.rate.toDouble())
            put("group", role.sent)
        }
    }

    private fun stateHeard(json: JSONObject, from: Int, at: Long) {
        if (from != link.peer.value?.connection) return
        val seq = json.millis("seq") ?: return
        if (from == heardConnection && seq <= heardSeq) return
        if (from != heardConnection) clockOffset = null
        heardConnection = from
        heardSeq = seq
        val theirClock = json.millis("at")
        roughOffset = theirClock?.let { it - at }
        // How long it was on its way, if the clocks have been compared.
        val age = clockOffset?.let { offset -> theirClock?.let { at + offset - it } }?.takeIf { it in 0..MAX_AGE_MS } ?: 0
        val now = RemotePlayer(
            playing = json.optBoolean("playing"),
            e = (json.opt("e") as? String)?.takeIf { it.isNotEmpty() && it.length <= MAX_TEXT },
            title = json.shortText("title"),
            artist = json.shortText("artist"),
            durMs = json.millis("durMs") ?: 0,
            posMs = json.millis("posMs") ?: 0,
            at = at - age,
            rate = json.number("rate")?.toFloat()?.takeIf { it in 0.1f..10f } ?: 1f,
            volume = (json.number("volume") ?: 100.0).toInt().coerceIn(0, 200),
            shuffle = (shuffleOf(json.opt("shuffle")) ?: ShuffleMode.Off).sent,
            repeat = (repeatOf(json.opt("repeat")) ?: RepeatMode.Off).sent,
            hasNext = json.optBoolean("next"),
            hasPrevious = json.optBoolean("prev"),
            live = json.optBoolean("live"),
        )
        _player.value = now
        lastHeard = now
        if (role == Role.Follower) correctPosition(now)
    }

    private fun RemotePlayer.positionAt(now: Long): Long {
        val moved = if (playing && !live) posMs + ((now - at).coerceAtLeast(0) * rate).toLong() else posMs
        return if (durMs > 0) moved.coerceAtMost(durMs) else moved
    }

    // --- Covers --------------------------------------------------------------

    private suspend fun sendCover(message: SyncIncoming) {
        val track = (message.json.opt("e") as? String)?.let(trackOf) ?: throw SyncException("not_found")
        val jpeg = readingCover.withLock { coverOf(track) }?.takeIf { it.size <= MAX_ART_BYTES } ?: throw SyncException("not_found")
        message.answer("art", JSONObject().put("jpeg", withContext(background) { Base64.getEncoder().encodeToString(jpeg) }))
    }

    private suspend fun followCover() {
        _player.map { heard -> heard?.e?.let { heardConnection to it } }.distinctUntilChanged().collectLatest { shown ->
            _cover.value = null
            if (shown == null) return@collectLatest
            delay(COVER_WAIT_MS) // Next, Next, Next: only the last one's
            _cover.value = try {
                val text = link.ask("art.get", JSONObject().put("e", shown.second)).opt("jpeg") as? String
                withContext(background) { text?.let(::readCover) }
            } catch (e: SyncException) {
                null
            }
        }
    }

    /** Null for anything that isn't a JPEG of a reasonable size: it's decoded for the screen later. */
    private fun readCover(base64: String): ByteArray? {
        if (base64.length > MAX_ART_BYTES * 4 / 3 + 4) return null
        val jpeg = try {
            Base64.getDecoder().decode(base64)
        } catch (e: IllegalArgumentException) {
            return null
        }
        val (width, height) = jpegSize(jpeg) ?: return null
        return jpeg.takeIf { width in 1..MAX_ART_SHOWN && height in 1..MAX_ART_SHOWN }
    }

    // --- What the other device asks for ----------------------------------------

    private suspend fun doCommand(json: JSONObject) {
        if (!allowControl()) throw SyncException("denied")
        val what = json.opt("do") as? String ?: throw SyncException("bad")
        // Here they'd go straight back to the leader, who asks.
        if (role == Role.Follower && what != "volume" && what != "open") throw SyncException("bad")
        when (what) {
            "play" -> local.play()
            "pause" -> local.pause()
            "next" -> local.next()
            "prev" -> local.previous()
            "seek" -> local.seekTo(within(local.state.value.durationMs, json.millis("posMs") ?: throw SyncException("bad")))
            // Never above 100 from over there: nobody should get a loud surprise.
            "volume" -> local.setVolume((json.number("value") ?: throw SyncException("bad")).coerceIn(0.0, 100.0).toInt())
            "shuffle" -> local.setShuffle(shuffleOf(json.opt("value")) ?: throw SyncException("bad"))
            "repeat" -> local.setRepeat(repeatOf(json.opt("value")) ?: throw SyncException("bad"))
            "open" -> open(json)
            else -> throw SyncException("unknown")
        }
    }

    private suspend fun open(json: JSONObject) {
        val songs = json.optJSONArray("songs") ?: throw SyncException("bad")
        val index = json.millis("index") ?: throw SyncException("bad")
        if (songs.length() !in 1..MAX_SONGS || index >= songs.length()) throw SyncException("bad")
        val found = withContext(background) { List(songs.length()) { i -> (songs.opt(i) as? String)?.let(trackOf) } }
        // Looked at before anything here changes: if it can't play, the music here stays as it is.
        val current = found[index.toInt()]?.takeIf { local.canOpen(it) } ?: throw SyncException("not_found")
        // From the follower to the leader it's a song chosen for both.
        if (role == Role.Follower) leaveGroup()
        val before = found.take(index.toInt()).count { it != null }
        local.open(found.filterNotNull(), before, within(current.durationMs, json.millis("posMs") ?: 0), json.opt("play") as? Boolean ?: true)
        if (role == Role.None) _playOn.value = PlayOn.Here
    }

    private fun within(durationMs: Long, positionMs: Long): Long = if (durationMs > 0) positionMs.coerceAtMost(durationMs) else positionMs

    // --- Controlling the other device --------------------------------------------

    override fun play() = if (role == Role.Leader) local.play() else command("play")
    override fun pause() = if (role == Role.Leader) local.pause() else command("pause")
    override fun next() = if (role == Role.Leader) local.next() else command("next")
    override fun previous() = if (role == Role.Leader) local.previous() else command("prev")

    override fun seekTo(positionMs: Long) {
        val position = positionMs.coerceAtLeast(0)
        if (role == Role.Leader) local.seekTo(position) else command("seek", JSONObject().put("posMs", position))
    }

    override fun setVolume(percent: Int) = command("volume", JSONObject().put("value", percent.coerceIn(0, 100)))

    override fun setShuffle(mode: String) {
        val value = shuffleOf(mode) ?: return
        if (role == Role.Leader) local.setShuffle(value) else command("shuffle", JSONObject().put("value", value.sent))
    }

    override fun setRepeat(mode: String) {
        val value = repeatOf(mode) ?: return
        if (role == Role.Leader) local.setRepeat(value) else command("repeat", JSONObject().put("value", value.sent))
    }

    private fun command(name: String, fields: JSONObject = JSONObject()) {
        if (link.peer.value == null) return
        val next = Command(name, fields.put("do", name))
        if (next.fromSlider && commands.lastOrNull()?.name == name) commands.removeLast()
        commands.addLast(next)
        commandWake.trySend(Unit)
    }

    /** One at a time, each after the last one's answer: they can't overtake each other. */
    private suspend fun sendCommands() {
        var lastSlider = 0L
        for (wake in commandWake) {
            while (true) {
                val next = commands.firstOrNull() ?: break
                if (next.fromSlider) {
                    val wait = lastSlider + SLIDER_GAP_MS - link.clock()
                    if (lastSlider != 0L && wait > 0) {
                        delay(wait)
                        continue // dragged on meanwhile, maybe
                    }
                    lastSlider = link.clock()
                }
                commands.removeFirst()
                try {
                    link.ask("player.do", next.fields)
                } catch (e: SyncException) {
                    if (e.code == SyncException.LOST) commands.clear() else report(e)
                } catch (e: IOException) {
                    commands.clear()
                }
            }
        }
    }

    // --- Play on -------------------------------------------------------------------

    override fun setPlayOn(target: PlayOn) {
        choices++
        missing = null
        launched { choosing.withLock { move(target) } }
    }

    private suspend fun move(target: PlayOn) {
        when (target) {
            PlayOn.Here -> when {
                role == Role.Leader -> leaveGroup()
                role == Role.Follower || _playOn.value == PlayOn.There -> bringBack(pauseThere = true)
            }
            PlayOn.There -> when {
                role == Role.Follower -> {
                    leaveGroup()
                    _playOn.value = PlayOn.There
                }
                role == Role.Leader || _playOn.value != PlayOn.There -> handOver(playThere = false)
            }
            PlayOn.Both -> if (role == Role.None) {
                val wasThere = _playOn.value == PlayOn.There
                if (wasThere && !bringBack(pauseThere = false)) return
                // Not on both after all: the music came here, so it stops there.
                if (!startGroup() && wasThere) command("pause")
            }
        }
    }

    override fun copyAndPlay() {
        val wanted = missing ?: return
        missing = null
        val choice = choices
        launched {
            val entry = copyThere(wanted.track)
            if (choice != choices) return@launched
            if (entry == null) return@launched notice(RemoteNotice.DidNotWork)
            copied[entryOf(wanted.track.uri)] = entry
            choosing.withLock { wanted.again() }
        }
    }

    private fun songMissing(track: Track, target: PlayOn, again: suspend () -> Unit) {
        missing = Missing(track, again)
        notice(RemoteNotice.SongMissing(track.title.ifEmpty { track.fileName }, target))
    }

    /** The entry over there for one of this device's songs. */
    private fun partnerOf(track: Track): String? = entryOf(track.uri).let { pairs.theirs(it) ?: copied[it] }

    /** The fields of `open` for playing [index] of [tracks] there; null if that song isn't there. Others that aren't are left out. */
    private suspend fun openFields(tracks: List<Track>, index: Int): JSONObject? = withContext(background) {
        val entries = tracks.map(::partnerOf)
        if (entries.getOrNull(index) == null) return@withContext null
        val songs = entries.filterNotNull()
        val at = entries.subList(0, index).count { it != null }
        val sent = if (songs.size > MAX_SONGS) songs.subList(at, minOf(songs.size, at + MAX_SONGS)) else songs
        JSONObject().put("do", "open").put("songs", JSONArray(sent)).put("index", if (songs.size > MAX_SONGS) 0 else at)
    }

    /** Moves the music to the other device. */
    private suspend fun handOver(playThere: Boolean) {
        if (link.peer.value?.can?.contains("player") != true) return notice(RemoteNotice.DidNotWork)
        val now = local.state.value
        val track = now.track
        // Nothing plays here: what plays there mustn't be replaced by a list that was left paused.
        val leading = role == Role.Leader
        val playing = playThere || now.playing || leading && _player.value?.playing == true // a call only stops this one
        if (track == null || !playing && _player.value?.playing == true) {
            leaveGroup()
            _playOn.value = PlayOn.There
            return
        }
        if (!now.shareable) return notice(RemoteNotice.DidNotWork)
        val (tracks, index) = local.playOrder()
        val fields = openFields(tracks, index)
        if (local.state.value.track?.uri != track.uri) return handOver(playThere) // the next song started meanwhile
        if (fields == null) return songMissing(track, PlayOn.There) { handOver(playThere) }
        leaveGroup()
        try {
            link.ask("player.do", fields.put("posMs", local.positionMs()).put("play", playing))
        } catch (e: SyncException) {
            return report(e) // the music goes on here
        }
        // Its own state follows; until then, this is what it plays.
        val position = local.positionMs()
        val opened = (_player.value ?: RemotePlayer()).copy(
            playing = playing, e = partnerOf(track), title = track.title, artist = track.artist, durMs = now.durationMs,
            posMs = position, at = link.clock(), rate = 1f, live = false,
        )
        if (link.peer.value != null) _player.value = opened
        lastHeard = opened
        local.pause()
        _playOn.value = PlayOn.There
        // The list came along; so does how it repeats.
        if (_player.value?.repeat != now.repeat.sent) setRepeat(now.repeat.sent)
    }

    /** Goes on here with what the other device plays. False if that can't be: this device doesn't have it. */
    private suspend fun bringBack(pauseThere: Boolean): Boolean {
        val there = lastHeard
        val connected = link.peer.value != null
        // Without a connection nobody knows how far it went on: the last state it sent counts.
        val position = there?.let { if (connected) it.positionAt(link.clock()) else it.posMs } ?: 0
        val track = there?.e?.takeIf { !there.live }?.let { e -> pairs.mine(e) ?: copied.entries.firstOrNull { it.value == e }?.key }?.let(trackOf)
        leaveGroup()
        _playOn.value = PlayOn.Here
        if (there == null || track == null) {
            if (there?.playing == true) notice(RemoteNotice.DidNotWork)
            return false
        }
        local.continueWith(track, position, there.playing)
        if (pauseThere && connected && there.playing) command("pause")
        return true
    }

    /** A song chosen here plays on the leader, and so on both. */
    private suspend fun openOnLeader(tracks: List<Track>, index: Int) {
        val fields = openFields(tracks, index) ?: return songMissing(tracks[index], PlayOn.Both) { openOnLeader(tracks, index) }
        if (role != Role.Follower) return
        try {
            link.ask("player.do", fields.put("posMs", 0).put("play", true))
        } catch (e: SyncException) {
            report(e)
        }
    }

    // --- Both, as either ---------------------------------------------------------

    /** Ends "Both" here. The leader plays on; the follower gives the user's queue back. */
    private fun endGroup(finishSong: Boolean = false) {
        val was = role
        if (was == Role.None) return
        role = Role.None
        groupConnection = null
        startJob?.cancel()
        _playOn.value = PlayOn.Here
        if (was == Role.Leader) local.setLeading(false) else local.endFollowing(finishSong && !followed.held && followed.track != null)
        followed.apply {
            entry = null
            track = null
            playing = false
            held = false
        }
        toldMissing = null
        stateWake.trySend(Unit)
        groupJob?.cancel() // last: this can be running in it
    }

    /** [endGroup], and tells the other device. */
    private suspend fun leaveGroup() {
        if (role == Role.None) return
        endGroup()
        // On its own: the leader's loop, which can be the one asking for this, has just been cancelled.
        launched { link.tell("group.stop") }.join()
    }

    /** Five round trips; the quickest says most about the other clock. */
    private suspend fun measureClock() {
        var best = Long.MAX_VALUE
        repeat(CLOCK_TRIES) {
            val sent = link.clock()
            val theirs = try {
                link.ask("ping").millis("now")
            } catch (e: SyncException) {
                return
            }
            val received = link.clock()
            if (theirs != null && received - sent < best) {
                best = received - sent
                clockOffset = theirs - (sent + received) / 2
            }
        }
    }

    // --- Both, as the leader -------------------------------------------------------

    /** False if it didn't start. */
    private suspend fun startGroup(): Boolean {
        val peer = link.peer.value
        val now = local.state.value
        val track = now.track
        if (peer == null || "both" !in peer.can || track == null || !now.shareable) {
            notice(RemoteNotice.DidNotWork)
            return false
        }
        if (partnerOf(track) == null) {
            songMissing(track, PlayOn.Both) { startGroup() }
            return false
        }
        starting = true
        try {
            link.ask("group.start")
        } catch (e: SyncException) {
            if (role == Role.Follower) return true
            // Both were tapped at once: the PC leads, and its own start is on the way.
            if (e.code == "busy" && withTimeoutOrNull(BUSY_WAIT_MS) { _playOn.first { it == PlayOn.Both } } != null) return true
            report(e)
            return false
        } finally {
            starting = false
        }
        if (role == Role.Follower) return true
        if (link.peer.value?.connection != peer.connection) return false
        role = Role.Leader
        groupConnection = peer.connection
        toldMissing = null
        _playOn.value = PlayOn.Both
        local.setLeading(true)
        stateWake.trySend(Unit)
        groupJob?.cancel()
        groupJob = launched {
            measureClock()
            while (role == Role.Leader) {
                tellFollower()
                groupWake.receive()
                delay(GROUP_GAP_MS) // a new song is a jump and a start at once
            }
        }
        return true
    }

    /** What the follower should do now. Ten quick skips are one or two of these. */
    private suspend fun tellFollower() {
        while (groupWake.tryReceive().isSuccess) Unit
        val now = local.state.value
        val track = now.track
        if (track == null || !now.shareable) return leaveGroup() // radio and podcasts play on one device
        if (now.interrupted) return // a call here is no reason to stop there
        try {
            if (!now.playing) return link.tell("group.pause", JSONObject().put("posMs", local.positionMs()))
            val fields = JSONObject().put("posMs", within(now.durationMs, local.positionMs() + LEAD_MS))
            partnerOf(track)?.let { fields.put("e", it) }
            (clockOffset ?: roughOffset)?.let { fields.put("startAt", link.clock() + it + LEAD_MS) }
            link.ask("group.play", fields)
            toldMissing = null
        } catch (e: SyncException) {
            if (role != Role.Leader) return
            if (e.code == "not_found") {
                if (toldMissing != track.uri) notice(RemoteNotice.OnlyHere(track.title.ifEmpty { track.fileName }))
                toldMissing = track.uri
            } else {
                // It isn't following any more, or can't be reached.
                if (e.code == "denied") report(e)
                leaveGroup()
            }
        }
    }

    // --- Both, as the follower -------------------------------------------------------

    private fun groupStarted() {
        if (!allowControl()) throw SyncException("denied")
        val peer = link.peer.value ?: throw SyncException("bad")
        // When both start it at once, the PC leads.
        if ((starting || role == Role.Leader) && !peer.isPc) throw SyncException("busy")
        if (role == Role.Leader) endGroup()
        role = Role.Follower
        groupConnection = peer.connection
        followed.held = false
        missing = null
        local.startFollowing()
        _playOn.value = PlayOn.Both
        stateWake.trySend(Unit)
        groupJob?.cancel()
        groupJob = launched { measureClock() }
    }

    private suspend fun groupPlay(json: JSONObject, at: Long) {
        if (role != Role.Follower || groupConnection != link.peer.value?.connection) throw SyncException("bad")
        if (!allowControl()) {
            endGroup()
            throw SyncException("denied")
        }
        val entry = json.opt("e") as? String
        val position = json.millis("posMs") ?: 0
        // A time that makes no sense counts as now.
        val startAt = json.millis("startAt")?.takeIf { it - at in -MAX_LATE_MS..MAX_AHEAD_MS } ?: at
        val found = entry?.let(trackOf)?.takeIf { it.uri == followed.track?.uri || local.canOpen(it) }
        if (role != Role.Follower) throw SyncException("bad") // ended while the file was looked for
        startJob?.cancel()
        followed.entry = entry
        followed.track = found
        followed.playing = true
        followed.posMs = position
        followed.since = startAt
        followed.heardAt = at
        if (found == null) {
            local.followPause(null)
            tellMissingHere()
            throw SyncException("not_found")
        }
        toldMissing = null
        if (!followed.held) playAlong()
    }

    /** Plays the leader's song from where the leader is now. */
    private fun playAlong() {
        val track = followed.track ?: return
        val position = followed.positionAt(link.clock())
        startJob?.cancel()
        when {
            track.durationMs > 0 && position >= track.durationMs -> local.followSong(track, track.durationMs, play = false) // over by now
            position >= 0 -> local.followSong(track, position, play = true)
            else -> {
                // Early: the file is open by the time the leader starts.
                local.followSong(track, 0, play = false)
                startJob = launched {
                    delay(-position)
                    local.followSong(track, followed.positionAt(link.clock()).coerceAtLeast(0), play = true)
                }
            }
        }
    }

    /** The title only comes with the leader's next state. */
    private fun tellMissingHere() {
        startJob = launched {
            delay(STATE_GAP_MS * 4)
            val title = _player.value?.title.orEmpty()
            if (toldMissing == title) return@launched
            toldMissing = title
            notice(RemoteNotice.OnlyHere(title, here = false))
        }
    }

    private fun groupPaused(json: JSONObject) {
        if (role != Role.Follower || groupConnection != link.peer.value?.connection) return
        val position = json.millis("posMs") ?: followed.positionAt(link.clock()).coerceAtLeast(0)
        followed.playing = false
        followed.posMs = position
        followed.since = link.clock()
        val track = followed.track ?: return
        startJob?.cancel()
        if (!followed.held) local.followPause(within(track.durationMs, position))
    }

    /** Both players keep their own time; this one only jumps when it's far off. */
    private fun correctPosition(leader: RemotePlayer) {
        local.followModes(shuffleOf(leader.shuffle) ?: ShuffleMode.Off, repeatOf(leader.repeat) ?: RepeatMode.Off)
        val entry = followed.entry ?: return
        val e = leader.e ?: return
        val now = link.clock()
        if (!leader.playing || !followed.playing || now - followed.heardAt < SETTLE_MS) return
        if (pairs.mine(e) != entry && pairs.theirs(entry) != e) return // about another song
        followed.posMs = leader.posMs
        followed.since = leader.at
        if (followed.held || !local.state.value.playing) return
        val position = followed.positionAt(now)
        if (abs(position - local.positionMs()) <= MAX_DRIFT_MS) return
        if (leader.durMs > 0 && position >= leader.durMs) return
        followed.track?.let { local.followSong(it, position, play = true) }
    }

    /** This player's buttons, and songs chosen in the app, while music plays somewhere else too. */
    private inner class Routing : PlayerRouting {
        override fun chosen(tracks: List<Track>, index: Int, loadPaused: () -> Unit): Boolean {
            val track = tracks.getOrNull(index) ?: return false
            choices++ // a copy that is still on its way for "Copy it and play" is not played any more
            missing = null
            if (role == Role.Follower) {
                if (!local.canShare(track)) {
                    launched { leaveGroup() }
                    return false
                }
                launched { openOnLeader(tracks, index) }
                return true
            }
            if (role != Role.None || _playOn.value != PlayOn.There) return false
            if (link.peer.value == null || !local.canShare(track)) {
                _playOn.value = PlayOn.Here
                return false
            }
            loadPaused()
            launched { choosing.withLock { handOver(playThere = true) } }
            return true
        }

        override fun play() {
            if (!followed.held) return command("play")
            // Only this device was quiet: it joins in again.
            followed.held = false
            if (followed.playing) playAlong() else command("play")
        }

        override fun pause() = command("pause")

        override fun toggle() = if (!followed.held && _player.value?.playing == true) pause() else play()

        override fun next() = command("next")
        override fun previous() = command("prev")
        override fun seekTo(positionMs: Long) = command("seek", JSONObject().put("posMs", positionMs))

        override fun cycleShuffle() {
            val now = shuffleOf(_player.value?.shuffle) ?: return
            command("shuffle", JSONObject().put("value", now.next().sent))
        }

        override fun cycleRepeat() {
            val now = repeatOf(_player.value?.repeat) ?: return
            command("repeat", JSONObject().put("value", now.next().sent))
        }
    }

    private companion object {
        const val MAX_SONGS = 5000
        const val MAX_TEXT = 500
        /** Covers over this are ignored. */
        const val MAX_ART_SHOWN = 1024
        const val STATE_EVERY_MS = 10_000L
        const val STATE_GAP_MS = 100L
        /** At most five a second while a slider moves. */
        const val SLIDER_GAP_MS = 200L
        const val COVER_WAIT_MS = 300L
        const val CLOCK_TRIES = 5
        /** How far ahead the follower is told to start. */
        const val LEAD_MS = 500L
        const val GROUP_GAP_MS = 40L
        const val MAX_DRIFT_MS = 2_000L
        /** After a song start or seek, both need a moment. */
        const val SETTLE_MS = 1_000L
        const val MAX_AGE_MS = 15_000L
        const val MAX_LATE_MS = 60_000L
        const val MAX_AHEAD_MS = 5_000L
        const val BUSY_WAIT_MS = 2_000L
    }
}

private val ShuffleMode.sent: String get() = name.lowercase(Locale.ROOT)
private val RepeatMode.sent: String get() = name.lowercase(Locale.ROOT)
private fun shuffleOf(value: Any?): ShuffleMode? = ShuffleMode.entries.firstOrNull { it.sent == value }
private fun repeatOf(value: Any?): RepeatMode? = RepeatMode.entries.firstOrNull { it.sent == value }

private fun JSONObject.number(name: String): Double? = (opt(name) as? Number)?.toDouble()?.takeIf { it.isFinite() }

/** Null if it's missing or can't be a time; capped, so that adding to it can't overflow. */
private fun JSONObject.millis(name: String): Long? = number(name)?.takeIf { it >= 0 }?.coerceAtMost(1e15)?.toLong()

/** Text for the screen: no control or direction characters, not endless. */
private fun JSONObject.shortText(name: String): String =
    (opt(name) as? String).orEmpty().take(500).filterNot { it.isISOControl() || it in '\u202a'..'\u202e' || it in '\u2066'..'\u2069' }

/** Width and height from a JPEG's header, without decoding it. Null if it isn't one. */
internal fun jpegSize(data: ByteArray): Pair<Int, Int>? {
    fun at(i: Int) = data[i].toInt() and 0xff
    if (data.size < 4 || at(0) != 0xff || at(1) != 0xd8) return null
    var i = 2
    while (i + 9 <= data.size) {
        if (at(i) != 0xff) return null
        val marker = at(i + 1)
        when {
            marker == 0xff -> i++ // padding
            // Start of frame, all kinds; C4, C8 and CC are something else.
            marker in 0xc0..0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc ->
                return (at(i + 7) shl 8 or at(i + 8)) to (at(i + 5) shl 8 or at(i + 6))
            marker == 0x01 || marker in 0xd0..0xd7 -> i += 2 // no length
            marker == 0xd9 || marker == 0xda -> return null
            else -> i += 2 + maxOf(2, at(i + 2) shl 8 or at(i + 3))
        }
    }
    return null
}
