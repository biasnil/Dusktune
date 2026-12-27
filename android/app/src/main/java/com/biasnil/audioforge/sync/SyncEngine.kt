package com.biasnil.audioforge.sync

import com.biasnil.audioforge.data.Track
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.job
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException

/** Everything about songs in Sync, put together: the lists, the pairs and copying. */
class SyncCopying(
    link: SyncLink,
    library: LocalLibrary,
    keepAlive: SyncKeepAlive,
    /** A folder of its own, not in the backup. */
    folder: File,
    /** The paired device's fingerprint; null without one. */
    device: () -> String?,
    /** "Also sync playlists and loved songs". */
    withLists: () -> Boolean,
    scope: CoroutineScope,
    timing: SyncTiming = SyncTiming(),
) {
    private val memory = SyncMemory(File(folder, "songs.json"), scope)
    /** Which song is which. */
    val songs = SyncSongs(link, library, memory, device, scope, timing)
    private val sender = FileSender(link, library, songs)
    /** "Sync now". */
    val engine = SyncEngine(link, library, songs, FileReceiver(link, File(folder, "parts"), library::freeBytes, timing), memory, keepAlive, device, withLists, scope, timing)
}

/**
 * One Sync at a time, started here (this device is the driver) or on the
 * other device (docs/sync/SYNC_PROTOCOL.md, 7.1).
 *
 * Everything that changes [session] or a [Session] runs on [one], a single
 * thread at a time, so there are no locks. After a lost connection both
 * sides simply do their part again from the start: what was copied already
 * is skipped.
 */
class SyncEngine(
    private val link: SyncLink,
    private val library: LocalLibrary,
    private val songs: SyncSongs,
    private val receiver: FileReceiver,
    private val memory: SyncMemory,
    private val keepAlive: SyncKeepAlive,
    private val device: () -> String?,
    private val withLists: () -> Boolean,
    parent: CoroutineScope,
    private val timing: SyncTiming = SyncTiming(),
) : CopyControl {
    private val one = Dispatchers.Default.limitedParallelism(1)
    private val scope = CoroutineScope(parent.coroutineContext + one)
    private val lists = SyncLists(library, songs)

    private val _state = MutableStateFlow<CopyState>(CopyState.Idle)
    override val state: StateFlow<CopyState> = _state.asStateFlow()

    private class Choice(val here: List<SyncSong>, val there: List<String>)

    private class Session(val driver: Boolean, val lists: Boolean, val device: String?, parent: CoroutineScope) {
        val scope = CoroutineScope(parent.coroutineContext + SupervisorJob(parent.coroutineContext.job))
        /** The connection on which both sides know of this Sync. */
        val connection = MutableStateFlow(-1)
        /** The other side has said yes (or this is the other side). */
        var started = false
        /** Past the plan. */
        var copying = false
        var inLists = false
        var closing = false
        val closed = CompletableDeferred<Unit>()

        var plan: SyncPlan? = null
        var theirSongs: Map<String, SyncSong> = emptyMap()
        var choice = CompletableDeferred<Choice>()

        var want: List<SyncSong> = emptyList()
            set(value) {
                field = value
                progress = CopyProgress(
                    done = value.count { it.e in copied },
                    failed = value.count { it.e in failed },
                    total = value.size,
                    bytes = value.filter { it.e in copied || it.e in failed }.sumOf { it.size },
                    totalBytes = value.sumOf { it.size },
                )
            }
        /** Of [want], counted along: with thousands of songs it isn't added up again for each. */
        var progress = CopyProgress()
        /** Their entry -> the new song here. */
        val copied = LinkedHashMap<String, String>()
        val failed = HashSet<String>()
        /** How many of [copied] are in the library and in the pairs. */
        var kept = 0
        /** No room, or no files come through: the rest isn't asked for. */
        var noMore = false
        var noSpace = false
        var title = ""
        @Volatile var current = 0L

        fun arrived(song: SyncSong, uri: String) {
            copied[song.e] = uri
            progress = progress.copy(done = progress.done + 1, bytes = progress.bytes + song.size)
        }

        fun fail(song: SyncSong) {
            failed += song.e
            progress = progress.copy(failed = progress.failed + 1, bytes = progress.bytes + song.size)
        }

        /** For a new plan. What has arrived stays counted. */
        fun startOver() {
            choice = CompletableDeferred()
            theirDone = CompletableDeferred()
            there = CopyProgress()
            failed.clear()
            noMore = false
            noSpace = false
        }

        var freeThere = 0L
        var there = CopyProgress()
        var theirDone = CompletableDeferred<CopyProgress>()
        /** Own entry -> the copy over there. */
        val theirCopies = HashMap<String, String>()
        /** What [copyThere] gives back. */
        var oneCopy: String? = null
        val missing = LinkedHashMap<String, Int>()

        // The other side only.
        var wantParts = ArrayList<String>()
        var part: Job? = null
        var pages: List<JSONObject> = emptyList()
    }

    private enum class Bond { Together, Apart, Unpaired }

    private var session: Session? = null

    /** The other side doesn't know this Sync any more. */
    private class Forgotten : Exception()

    init {
        handle("sync.start", ::onStart)
        handle("sync.want", ::onWant)
        handle("sync.progress") { message ->
            session?.let { s ->
                val json = message.json
                s.there = CopyProgress(
                    done = json.count("done"),
                    failed = json.count("failed"),
                    total = json.count("total"),
                    bytes = json.optLong("bytes").coerceAtLeast(0),
                    totalBytes = json.optLong("of").coerceAtLeast(0),
                    title = shownText(json.text("title")),
                )
                show(s)
            }
        }
        handle("sync.pairs", ::onPairs)
        handle("sync.done") { message ->
            session?.let { s ->
                val copied = message.json.count("copied")
                val failed = message.json.count("failed")
                s.there = s.there.copy(done = copied, failed = failed, total = copied + failed, bytes = s.there.totalBytes)
                s.theirDone.complete(s.there)
                show(s)
            }
        }
        handle("sync.end") { session?.takeIf { !it.driver }?.let { s -> scope.launch { close(s, if (s.copying) result(s, stopped = false) else CopyState.Idle) } } }
        handle("sync.stop") { session?.let { s -> scope.launch { close(s, if (s.driver || s.copying) result(s, stopped = true) else CopyState.Idle) } } }
        handle("lists.put") { message ->
            val s = session?.takeIf { !it.driver && !it.closing } ?: throw SyncException("bad")
            if (!withLists()) return@handle // turned off on this device: nothing is taken, and nothing given
            s.inLists = true
            _state.value = CopyState.Lists
            lists.merge(SyncLists.read(message.json)).forEach { (name, count) -> s.missing.merge(name, count, Int::plus) }
        }
        handle("lists.get") { message ->
            val s = session?.takeIf { !it.driver && !it.closing } ?: throw SyncException("bad")
            val from = message.json.optInt("from", 0)
            if (from == 0) s.pages = if (withLists()) lists.pages() else SyncLists.pages(SentLists(emptyList(), emptyList()))
            val index = if (from == 0) 0 else s.pages.indexOfFirst { it.optInt("next", -1) == from } + 1
            if (from != 0 && index == 0) throw SyncException("bad")
            message.answer("lists", s.pages[index])
        }
    }

    /** Handlers run on [one]; whatever goes wrong in them is an error answer, never a crash. */
    private fun handle(type: String, handler: suspend (SyncIncoming) -> Unit) = link.on(type) { message ->
        withContext(one) {
            try {
                handler(message)
            } catch (e: CancellationException) {
                throw e
            } catch (e: SyncException) {
                throw e
            } catch (e: Exception) {
                throw SyncException("bad", e)
            }
        }
    }

    private fun JSONObject.count(name: String) = optInt(name).coerceIn(0, MAX_WANT)

    // What the screen calls

    override fun start() {
        scope.launch {
            if (session != null) return@launch
            val peer = link.peer.value
            if (peer == null) {
                _state.value = CopyState.Failed(CopyProblem.NotConnected)
                return@launch
            }
            val s = Session(driver = true, lists = withLists() && "lists" in peer.can, device = device(), parent = scope)
            session = s
            _state.value = CopyState.Reading
            s.scope.launch { closeWhenUnpaired(s) }
            s.scope.launch { drive(s) }
        }
    }

    override fun copy(here: Set<String>, there: Set<String>) {
        scope.launch {
            val s = session ?: return@launch
            val plan = s.plan ?: return@launch
            // Only what the plan offered.
            s.choice.complete(
                Choice(
                    here = (plan.toHere + plan.checkHere).filter { it.e in here }.mapNotNull { s.theirSongs[it.e] },
                    there = (plan.toThere + plan.checkThere).map { it.e }.filter { it in there },
                )
            )
        }
    }

    override fun stop() {
        scope.launch { session?.let { stop(it) } }
    }

    private suspend fun stop(s: Session) {
        if (s.closing) return
        val message = if (s.driver && !s.copying) "sync.end" else "sync.stop"
        scope.launch { link.tellIfPossible(message) }
        close(s, if (s.copying) result(s, stopped = true) else CopyState.Idle)
    }

    override fun dismiss() {
        scope.launch {
            if (_state.value is CopyState.Done || _state.value is CopyState.Failed) _state.value = CopyState.Idle
        }
    }

    override fun neverCopy(entries: Set<String>) {
        scope.launch {
            val s = session ?: return@launch
            val plan = s.plan ?: return@launch
            val offered = (plan.toHere + plan.toThere + plan.checkHere + plan.checkThere).map { it.e }.filter { it in entries }
            s.device?.let { memory.addNever(it, offered) }
            fun List<PlanSong>.kept() = filter { it.e !in entries }
            val left = (s.plan ?: return@launch).let { it.copy(toHere = it.toHere.kept(), toThere = it.toThere.kept(), checkHere = it.checkHere.kept(), checkThere = it.checkThere.kept()) }
            s.plan = left
            if (session === s && _state.value is CopyState.Ready) _state.value = CopyState.Ready(left)
        }
    }

    override suspend fun copyThere(track: Track): String? = copyThere(track.uri)

    suspend fun copyThere(uri: String): String? {
        var known: String? = null
        val s = withContext(one) {
            if (session != null) return@withContext null
            val song = try {
                songs.readMine().byUri[uri]?.song
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                null
            }
            known = songs.theirs(song?.e.orEmpty())
            if (known != null) return@withContext null
            val peer = link.peer.value
            if (session != null || peer == null || song == null || song.hidden || song.ext !in SYNC_EXTENSIONS || song.ext !in peer.exts) return@withContext null
            val s = Session(driver = true, lists = false, device = device(), parent = scope)
            session = s
            s.copying = true
            show(s)
            s.scope.launch { driveOne(s, song.e) }
            s
        } ?: return known
        try {
            s.closed.await()
            return s.oneCopy
        } catch (e: CancellationException) {
            withContext(NonCancellable + one) { stop(s) }
            throw e
        }
    }

    // Driver

    private suspend fun drive(s: Session) {
        val end = try {
            while (true) {
                greet(s, resume = false)
                s.plan = makePlan(s)
                _state.value = CopyState.Ready(s.plan!!)
                val choice = s.choice.await()
                s.plan = null
                s.want = choice.here
                s.copying = true
                // Refused only with the app in the background; then it goes on for as long as Android lets it.
                keepAlive.start()
                show(s)
                if (copyAll(s, choice.there)) break
                // Forgotten over there: a new plan, without what has arrived.
                s.copying = false
                _state.value = CopyState.Reading
                keep(s)
                s.startOver()
            }
            result(s, stopped = false)
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            val problem = problem(e)
            if (problem != CopyProblem.Busy) link.tellIfPossible(if (s.copying) "sync.stop" else "sync.end")
            // Something arrived before it broke off: that is what counts.
            when {
                s.copying && s.copied.isNotEmpty() -> result(s, stopped = true)
                !s.copying && problem == CopyProblem.NotConnected && pairingIsOver(s) -> CopyState.Idle
                else -> CopyState.Failed(problem)
            }
        }
        scope.launch { close(s, end) }
    }

    /** Copies one song there and nothing else, without waiting for a connection that goes. */
    private suspend fun driveOne(s: Session, e: String) {
        s.oneCopy = try {
            songs.hold(true)
            keepAlive.start()
            greet(s, resume = false)
            link.whileConnected(s.connection.value) { round(s, listOf(e)) }
            s.theirCopies[e]
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            if (s.started) link.tellIfPossible("sync.stop")
            null
        }
        // Not from inside the session: closing it waits for this.
        scope.launch { close(s, CopyState.Idle) }
    }

    /** "sync.start"; returns once the other side is ready. */
    private suspend fun greet(s: Session, resume: Boolean) {
        val connection = link.peer.value?.connection ?: throw SyncException(SyncException.LOST)
        val fields = JSONObject().put("lists", s.lists)
        if (resume) fields.put("resume", true)
        val answer = try {
            link.ask("sync.start", fields)
        } catch (e: SyncException) {
            if (resume && e.code == "not_found") throw Forgotten()
            throw e
        }
        s.connection.value = connection
        s.started = true
        s.freeThere = answer.optLong("free").coerceAtLeast(0)
    }

    private suspend fun makePlan(s: Session): SyncPlan {
        songs.hold(true)
        library.rescan() // what came or went since the last look would be copied twice, or missed
        library.checkComplete()
        val theirs = songs.readTheirs()
        songs.readMine()
        val compared = songs.compare()
        discardPartsOfSongsHere(s)
        s.theirSongs = theirs.byEntry
        val never = s.device?.let { memory.never(it) }.orEmpty()
        val exts = SYNC_EXTENSIONS intersect link.peer.value?.exts.orEmpty()
        fun List<SyncSong>.offer(exts: Set<String>) = filter { it.ext in exts && it.e !in never }.map { PlanSong(it.e, shownText(it.title), shownText(it.artist), it.size) }
        return SyncPlan(
            toHere = compared.onlyThere.offer(SYNC_EXTENSIONS),
            toThere = compared.onlyHere.offer(exts),
            checkHere = compared.checkThere.offer(SYNC_EXTENSIONS),
            checkThere = compared.checkHere.offer(exts),
            freeHere = withContext(Dispatchers.IO) { library.freeBytes() },
            freeThere = s.freeThere,
            unsupportedHere = compared.onlyThere.count { it.ext !in SYNC_EXTENSIONS },
            unsupportedThere = compared.onlyHere.count { it.ext !in exts },
        )
    }

    /** Copies, through as many connections as it takes. False when the other side has forgotten this Sync. */
    private suspend fun copyAll(s: Session, there: List<String>): Boolean {
        var tries = 0
        var last = -1
        while (true) {
            try {
                val connection = link.peer.value?.connection ?: throw SyncException(SyncException.LOST)
                tries = if (connection == last) tries + 1 else 0
                last = connection
                if (device() != s.device) throw IllegalStateException("Another device")
                link.whileConnected(connection) {
                    if (s.connection.value != connection) greet(s, resume = true)
                    show(s)
                    round(s, there)
                }
                return true
            } catch (e: Forgotten) {
                return false
            } catch (e: SyncException) {
                if (e.code != SyncException.LOST || tries >= 5) throw e
                s.connection.value = -1
                show(s)
                // An answer that came too late is no lost connection: then it's tried again after a moment.
                withTimeoutOrNull(timing.retryMs) { link.peer.first { it?.connection != last } }
                if (!connectsAgain(s)) throw e
            }
        }
    }

    private suspend fun connectsAgain(s: Session): Boolean = withTimeoutOrNull(timing.lostMs) {
        bonds(s).first { it != Bond.Apart } == Bond.Together
    } ?: false

    private suspend fun pairingIsOver(s: Session): Boolean =
        withTimeoutOrNull(UNPAIRED_WAIT_MS) { bonds(s).first { it != Bond.Apart } } == Bond.Unpaired

    private suspend fun closeWhenUnpaired(s: Session) {
        bonds(s).first { it == Bond.Unpaired }
        if (!s.copying) scope.launch { close(s, CopyState.Idle) }
    }

    private fun bonds(s: Session): Flow<Bond> =
        combine(link.peer, link.pairedName, link.problem) { peer, name, problem -> bondOf(s, peer != null, name, problem) }

    private fun bondOf(s: Session, connected: Boolean, pairedName: String?, problem: LinkProblem?): Bond = when {
        pairedName == null || device() != s.device -> Bond.Unpaired
        connected -> Bond.Together
        problem == LinkProblem.NotPairedAnyMore -> Bond.Unpaired
        else -> Bond.Apart
    }

    /** Everything after the plan, on one connection. */
    private suspend fun round(s: Session, there: List<String>) {
        s.inLists = false
        val parts = there.chunked(MAX_IDS).ifEmpty { listOf(emptyList()) }
        parts.forEachIndexed { index, ids ->
            val fields = JSONObject().put("songs", JSONArray(ids))
            if (index < parts.lastIndex) fields.put("more", true)
            link.ask("sync.want", fields)
        }
        coroutineScope {
            launch { doPart(s) }
            s.theirDone.await()
        }
        if (s.lists) {
            s.inLists = true
            _state.value = CopyState.Lists
            exchangeLists(s)
        }
        // The last word: if it gets lost, the other side ends by itself.
        link.tellIfPossible("sync.end")
    }

    private suspend fun exchangeLists(s: Session) {
        val pages = lists.pages()
        pages.forEachIndexed { index, page ->
            page.remove("next")
            if (index < pages.lastIndex) page.put("more", true)
            link.ask("lists.put", page)
        }
        s.missing.clear()
        var from = 0
        while (true) {
            val page = link.ask("lists.get", JSONObject().put("from", from))
            lists.merge(SyncLists.read(page)).forEach { (name, count) -> s.missing.merge(name, count, Int::plus) }
            if (!page.has("next")) return
            val next = page.optInt("next")
            if (next <= from) throw SyncException("bad")
            from = next
        }
    }

    // The other side

    private suspend fun onStart(message: SyncIncoming) {
        val connection = link.peer.value?.connection ?: throw SyncException(SyncException.LOST)
        if (message.json.optBoolean("resume")) {
            val s = session?.takeIf { !it.driver && !it.closing && it.device == device() } ?: throw SyncException("not_found")
            s.part?.cancelAndJoin()
            s.connection.value = connection
            ready(message)
            return
        }
        while (true) {
            val old = session ?: break
            // Both tapped: the PC goes first. A Sync that has begun is never thrown out by the other device.
            val iAmPc = link.peer.value?.isPc == false
            if (old.driver && !old.closing && (iAmPc || old.started)) throw SyncException("busy")
            close(old, CopyState.Idle)
            old.closed.join()
        }
        // Before the answer: afterwards Android may stop the app at any time.
        if (!keepAlive.start()) throw SyncException("open_app")
        val s = Session(driver = false, lists = message.json.optBoolean("lists"), device = device(), parent = scope)
        session = s
        s.started = true
        s.connection.value = connection
        songs.hold(true)
        show(s)
        s.scope.launch { watchConnection(s) }
        // As in makePlan(). If it takes longer, the driver's lib.get waits for it.
        withTimeoutOrNull(RESCAN_WAIT_MS) { library.rescan() }
        try {
            library.checkComplete()
        } catch (e: IOException) {
            scope.launch { close(s, CopyState.Idle) } // not from here: closing may wait for this
            throw SyncException("bad", e)
        }
        ready(message)
    }

    private suspend fun ready(message: SyncIncoming) =
        message.answer("sync.ready", JSONObject().put("free", withContext(Dispatchers.IO) { library.freeBytes() }))

    /** Without the driver's "resume" in time, it's over. */
    private suspend fun watchConnection(s: Session) {
        combine(link.peer, s.connection, link.pairedName, link.problem) { peer, connection, name, problem ->
            bondOf(s, peer?.connection == connection, name, problem)
        }.distinctUntilChanged().collectLatest { bond ->
            show(s)
            if (bond != Bond.Together) {
                if (bond == Bond.Apart) delay(timing.lostMs)
                scope.launch { close(s, if (s.copying) result(s, stopped = true) else CopyState.Idle) }
            }
        }
    }

    private suspend fun onWant(message: SyncIncoming) {
        val s = session?.takeIf { !it.driver && !it.closing } ?: throw SyncException("not_found")
        val ids = message.json.optJSONArray("songs") ?: throw SyncException("bad")
        if (ids.length() > MAX_IDS || s.wantParts.size + ids.length() > MAX_WANT) {
            s.wantParts = ArrayList()
            throw SyncException("bad")
        }
        for (i in 0 until ids.length()) s.wantParts += ids.optString(i)
        if (message.json.optBoolean("more")) return
        val all = s.wantParts.distinct()
        s.wantParts = ArrayList()
        s.copying = true
        s.inLists = false
        s.missing.clear() // after a reconnect the lists come again
        val before = s.part
        s.part = s.scope.launch {
            before?.cancelAndJoin()
            fetchFor(s, all)
        }
    }

    private suspend fun fetchFor(s: Session, ids: List<String>) {
        try {
            link.whileConnected(s.connection.value) {
                val known = if (ids.isEmpty() && !s.lists) emptyMap() else theirSongs()
                // One that isn't in their list has no ending, and is refused for that.
                s.want = ids.map { known[it] ?: SyncSong(it, "") }
                doPart(s)
            }
        } catch (e: SyncException) {
            // The connection went: the driver asks again when it's back.
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            // Never a crash; the user can stop it on either side.
        }
    }

    private suspend fun theirSongs(): Map<String, SyncSong> {
        repeat(3) {
            try {
                val theirs = songs.readTheirs()
                // The pairs too: the playlists that follow are nothing without them.
                songs.compare()
                return theirs.byEntry
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                delay(timing.retryMs)
            }
        }
        return emptyMap() // every song counts as failed, and the driver isn't kept waiting
    }

    private suspend fun onPairs(message: SyncIncoming) {
        val s = session ?: return
        val sent = message.json.optJSONArray("pairs") ?: return
        val pairs = (0 until minOf(sent.length(), MAX_PAIRS)).mapNotNull { i ->
            val pair = sent.optJSONArray(i) ?: return@mapNotNull null
            // The first is where the file came from: this device.
            (pair.optString(0) to pair.optString(1)).takeIf { isEntryId(it.first) && isEntryId(it.second) }
        }
        val mine = songs.mineNow().byEntry
        val real = pairs.filter { it.first in mine }
        s.theirCopies += real
        songs.addPairs(real)
    }

    // Both sides

    /** This device's part: fetches what it wants, then says what became of it. Again from the start after a lost connection. */
    private suspend fun doPart(s: Session) = coroutineScope {
        val progress = launch {
            var sent: CopyProgress? = null
            while (true) {
                delay(timing.progressMs)
                show(s)
                val now = here(s)
                if (now != sent) tellProgress(now)
                sent = now
            }
        }
        receiver.tidy()
        discardPartsOfSongsHere(s, except = s.want.map { it.e }.toSet() - s.copied.keys)
        for (song in s.want) {
            if (song.e in s.copied || song.e in s.failed) continue
            if (s.noMore) {
                s.fail(song)
                continue
            }
            s.title = shownText(song.title)
            s.current = 0
            show(s)
            try {
                val fetched = receiver.fetch(song, s.device.orEmpty()) { s.current = it }
                // Not to be cut in half by Stop: a song that is there but not known here would come twice.
                withContext(NonCancellable) {
                    val uri = library.save(fetched.file, safeSongName(fetched.name), song.ext)
                    s.arrived(song, uri)
                    // At once: the app may be closed before the last song is there.
                    s.device?.let { memory.addPairs(it, listOf(library.entryId(uri) to song.e)) }
                    // There too: after a Stop the rest of this isn't reached.
                    val pair = JSONArray().put(song.e).put(library.entryId(uri))
                    link.tellIfPossible("sync.pairs", JSONObject().put("pairs", JSONArray().put(pair)))
                    receiver.discard(s.device.orEmpty()) { it == song.e }
                }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                if (e is SyncException && e.code == SyncException.LOST) throw e
                val full = e is SyncException && e.code == "space" ||
                    e !is SyncException && withContext(Dispatchers.IO) { library.freeBytes() } < FileReceiver.KEEP_FREE / 10
                if (full) s.noSpace = true
                if (full || e is SyncException && e.code == FileReceiver.NO_TRANSFER) s.noMore = true
                if (song.e !in s.copied) s.fail(song)
            }
            s.current = 0
        }
        s.title = ""
        progress.cancel()
        show(s)
        try {
            keep(s)
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            // The scan failed. The files are there all the same, and tried again when it's over.
        }
        val now = here(s)
        tellProgress(now)
        val pairs = s.copied.map { (theirs, uri) -> JSONArray().put(theirs).put(library.entryId(uri)) }
        for (some in pairs.chunked(MAX_PAIRS)) link.tell("sync.pairs", JSONObject().put("pairs", JSONArray(some)))
        link.tell("sync.done", JSONObject().put("copied", s.copied.size).put("failed", s.failed.size))
    }

    private suspend fun discardPartsOfSongsHere(s: Session, except: Set<String> = emptySet()) =
        receiver.discard(s.device.orEmpty()) { it !in except && songs.isHere(it) }

    /** Puts what has arrived into the library, and remembers what it is a copy of. */
    private suspend fun keep(s: Session) {
        if (s.copied.size == s.kept) return
        val copied = s.copied.toMap()
        library.rescan()
        songs.readMine()
        songs.addPairs(copied.map { (theirs, uri) -> library.entryId(uri) to theirs })
        s.kept = copied.size
    }

    private suspend fun tellProgress(now: CopyProgress) = link.tell(
        "sync.progress",
        JSONObject().put("done", now.done).put("failed", now.failed).put("total", now.total).put("bytes", now.bytes).put("of", now.totalBytes).put("title", now.title),
    )

    private fun here(s: Session): CopyProgress = s.progress.copy(bytes = s.progress.bytes + s.current, title = s.title)

    private fun show(s: Session) {
        if (session !== s || s.closing || s.inLists || s.driver && !s.copying) return
        val waiting = s.started && link.peer.value?.connection != s.connection.value
        _state.value = CopyState.Copying(here(s), s.there, waiting, byOther = !s.driver)
    }

    private fun result(s: Session, stopped: Boolean): CopyState {
        val here = s.copied.size
        val there = s.there.done
        if (s.noSpace && here == 0 && there == 0) return CopyState.Failed(CopyProblem.NoSpaceHere)
        return CopyState.Done(here, there, s.failed.size + s.there.failed, stopped, s.missing.toMap())
    }

    private fun problem(e: Exception): CopyProblem = when ((e as? SyncException)?.code) {
        SyncException.LOST -> CopyProblem.NotConnected
        "busy" -> CopyProblem.Busy
        "open_app" -> CopyProblem.OpenAppOnPhone
        LocalLibrary.FOLDER -> CopyProblem.FolderHere
        "space" -> CopyProblem.NoSpaceThere
        else -> CopyProblem.Failed
    }

    /** Ends [s] and shows [end]. Must not be called from inside the session's own scope: it waits for that. */
    private suspend fun close(s: Session, end: CopyState) {
        if (s.closing) return
        s.closing = true
        withContext(NonCancellable) {
            s.scope.coroutineContext.job.cancelAndJoin()
            // A song may have arrived in the moment it was stopped.
            _state.value = if (end is CopyState.Done) end.copy(here = s.copied.size) else end
            session = null
            keepAlive.stop()
            s.closed.complete(Unit)
        }
        // Beside it: a scan can take a while, and nobody has to wait for it.
        scope.launch {
            try {
                keep(s)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                // The songs are there and are found by the next scan; by their size they're still the same songs.
            }
            if (session == null) songs.hold(false)
        }
    }

    private companion object {
        /** The driver waits 15 s for the answer. */
        const val RESCAN_WAIT_MS = 10_000L
        /** Ids in one "sync.want", and altogether. */
        const val MAX_IDS = 20_000
        const val MAX_WANT = 100_000
        const val UNPAIRED_WAIT_MS = 500L
        const val MAX_PAIRS = 5_000
    }
}
