package com.biasnil.audioforge.sync

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.conflate
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.security.MessageDigest

/**
 * The two song lists (docs/sync/SYNC_PROTOCOL.md, section 6): gives this
 * device's to the other one, reads the other's, and keeps up to date which
 * song is which. Nothing here runs on the main thread.
 */
class SyncSongs(
    private val link: SyncLink,
    private val library: LocalLibrary,
    private val memory: SyncMemory,
    /** The paired device's fingerprint. */
    private val device: () -> String?,
    parent: CoroutineScope,
    private val timing: SyncTiming = SyncTiming(),
) : SongPairs {

    class Mine(val rev: String, val songs: List<LocalSong>) {
        val byEntry: Map<String, LocalSong> = songs.associateBy { it.song.e }
        val byUri: Map<String, LocalSong> = songs.associateBy { it.uri }
    }

    class Theirs(val device: String?, val connection: Int, val rev: String, val songs: List<SyncSong>) {
        val byEntry: Map<String, SyncSong> = songs.associateBy { it.e }
    }

    /** How the lists compare, from this device's side. Hidden songs are in none of these: they're there, and never copied. */
    class Compared(val onlyHere: List<SyncSong>, val onlyThere: List<SyncSong>, val checkHere: List<SyncSong>, val checkThere: List<SyncSong>)

    private class Maps(
        val device: String?,
        val theirs: Map<String, String> = emptyMap(),
        val mine: Map<String, String> = emptyMap(),
        val here: Set<String> = emptySet(),
    )

    private val scope = CoroutineScope(parent.coroutineContext + Dispatchers.Default)
    @Volatile private var mine: Mine? = null
    @Volatile private var theirs: Theirs? = null
    @Volatile private var maps = Maps(null)
    /** The revision the other device was told, or has read, last. */
    @Volatile private var told = ""
    private val mineLock = Mutex()
    private val readLock = Mutex()
    private val mapsLock = Mutex()
    private val news = MutableStateFlow(0)
    private val held = MutableStateFlow(false)

    private val _revision = MutableStateFlow(0)
    override val revision: StateFlow<Int> = _revision.asStateFlow()

    override fun theirs(e: String): String? = maps.takeIf { it.device == device() }?.theirs?.get(e)
    override fun mine(e: String): String? = maps.takeIf { it.device == device() }?.mine?.get(e)
    fun isHere(e: String): Boolean = maps.let { it.device == device() && e in it.here }

    init {
        link.on("lib.get") { answerPage(it) }
        link.on("lib.changed") { news.update { n -> n + 1 } }
        scope.launch {
            combine(link.peer, news, held) { peer, _, wait -> peer.takeUnless { wait } }.conflate().collect { peer ->
                if (peer != null && "library" in peer.can) keepUp(peer.connection)
            }
        }
        scope.launch {
            library.changes.conflate().collect {
                try {
                    val now = readMine()
                    if (now.rev != told && link.peer.value != null) {
                        told = now.rev
                        link.tell("lib.changed", JSONObject().put("rev", now.rev))
                    }
                    if (!held.value && theirs != null) compare()
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    // No connection, or the music can't be read now; the next change or connection tries again.
                }
                delay(timing.changedMs)
            }
        }
    }

    /** While files are copied both lists change all the time: nothing is read until it's over, then once. */
    fun hold(hold: Boolean) {
        held.value = hold
    }

    private suspend fun keepUp(connection: Int) {
        repeat(3) {
            if (link.peer.value?.connection != connection) return
            try {
                readTheirs()
                if (mine == null) readMine()
                compare()
                return
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                delay(timing.retryMs)
            }
        }
    }

    // This device's list

    suspend fun mineNow(): Mine = mine ?: readMine()

    suspend fun readMine(): Mine = mineLock.withLock {
        withContext(Dispatchers.Default) {
            val songs = library.songs().distinctBy { it.song.e }.take(MAX_SONGS)
            val digest = MessageDigest.getInstance("SHA-256")
            for (song in songs) digest.update(song.song.toString().toByteArray())
            val rev = digest.digest().toHex().take(16)
            mine?.takeIf { it.rev == rev && it.songs == songs } ?: Mine(rev, songs).also { mine = it }
        }
    }

    /** Where the song with entry [e] of this device is, for playing it; null for one that isn't in the Songs list. */
    fun shownUri(e: String): String? = mine?.byEntry?.get(e)?.takeIf { !it.song.hidden }?.uri

    private suspend fun answerPage(message: SyncIncoming) {
        val from = message.json.optInt("from", 0)
        val list = try {
            if (from == 0) readMine() else mineNow()
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            // Never an empty list instead: everything would be copied again.
            throw SyncException("open_app", e)
        }
        if (from < 0 || from > list.songs.size) throw SyncException("bad")
        told = list.rev
        val page = JSONArray()
        var bytes = 0
        var next = from
        while (next < list.songs.size && next - from < PAGE_SONGS) {
            val song = list.songs[next].song.toJson()
            bytes += song.toString().toByteArray().size + 1
            if (bytes > PAGE_BYTES) break // a page always has room for one: texts are cut
            page.put(song)
            next++
        }
        val fields = JSONObject().put("rev", list.rev).put("from", from).put("total", list.songs.size).put("songs", page)
        if (next < list.songs.size) fields.put("next", next)
        message.answer("lib.page", fields)
    }

    // The other's list

    /** The other device's list, read again unless it's still the same. */
    suspend fun readTheirs(): Theirs = readLock.withLock {
        withContext(Dispatchers.Default) {
            val connection = link.peer.value?.connection ?: throw SyncException(SyncException.LOST)
            val known = theirs?.takeIf { it.connection == connection }
            repeat(5) {
                val read = readPages(connection, known)
                if (read != null) return@withContext read.also { theirs = it }
                delay(timing.retryMs) // it changed while it was read
            }
            throw SyncException("changed")
        }
    }

    private suspend fun readPages(connection: Int, known: Theirs?): Theirs? {
        val songs = ArrayList<SyncSong>()
        val seen = HashSet<String>()
        val device = device()
        var rev: String? = null
        var from = 0
        while (true) {
            val page = link.ask("lib.get", JSONObject().put("from", from))
            val pageRev = page.text("rev")
            if (rev == null) {
                rev = pageRev
                if (known != null && known.rev == rev) return known
            } else if (rev != pageRev) return null
            val list = page.optJSONArray("songs") ?: throw SyncException("bad")
            for (i in 0 until list.length()) {
                val song = list.optJSONObject(i)?.toSong() ?: continue
                if (seen.add(song.e)) songs += song
            }
            if (songs.size > MAX_SONGS) throw SyncException("bad")
            if (!page.has("next")) return Theirs(device, connection, rev, songs)
            val next = page.optInt("next", -1)
            if (next <= from || next > MAX_SONGS || list.length() == 0) throw SyncException("bad")
            from = next
        }
    }

    // Which is which

    /** Compares the lists as they were read last, and updates the pairs. */
    suspend fun compare(): Compared = mapsLock.withLock {
        val here = mineNow()
        val device = device()
        val there = theirs?.takeIf { it.device == device } ?: throw SyncException(SyncException.LOST)
        val known = device?.let { memory.pairs(it) }.orEmpty()
        withContext(Dispatchers.Default) {
            val context = currentCoroutineContext()
            val own = here.songs.map { it.song }
            // Both devices have to put them in the same order: the PC's list comes first.
            val weArePhone = link.peer.value?.isPc != false
            val result = if (weArePhone) SongMatch.partners(there.songs, own, known.mapTo(HashSet()) { it.second to it.first }) { context.ensureActive() }
            else SongMatch.partners(own, there.songs, known) { context.ensureActive() }
            val toTheirs = if (weArePhone) result.pcOf else result.phoneOf
            val toMine = if (weArePhone) result.phoneOf else result.pcOf
            fun shown(mine: String, theirs: String) = here.byEntry[mine]?.song?.hidden == false && there.byEntry[theirs]?.hidden == false
            use(Maps(device, toTheirs.filter { shown(it.key, it.value) }, toMine.filter { shown(it.value, it.key) }, toMine.keys))
            fun List<SyncSong>.shown() = filterNot { it.hidden }
            if (weArePhone) Compared(result.phoneOnly.shown(), result.pcOnly.shown(), result.phoneToCheck.shown(), result.pcToCheck.shown())
            else Compared(result.pcOnly.shown(), result.phoneOnly.shown(), result.pcToCheck.shown(), result.phoneToCheck.shown())
        }
    }

    private fun use(new: Maps) {
        val old = maps
        maps = new
        if (old.device != new.device || old.theirs != new.theirs || old.mine != new.mine) _revision.update { it + 1 }
    }

    /** Copies that were just made, (own entry, theirs): the same songs from now on. They count at once, before the lists are read again. */
    suspend fun addPairs(pairs: Collection<Pair<String, String>>) {
        val device = device() ?: return
        if (pairs.isEmpty()) return
        memory.addPairs(device, pairs)
        val here = mineNow()
        mapsLock.withLock {
            val now = maps.takeIf { it.device == device } ?: Maps(device)
            val real = pairs.filter { here.byEntry[it.first]?.song?.hidden == false }
            use(Maps(device, real.toMap() + now.theirs, real.associate { it.second to it.first } + now.mine, now.here + pairs.map { it.second }))
        }
    }

    private fun SyncSong.toJson() = JSONObject()
        .put("e", e).put("title", title.cut(MAX_TEXT)).put("artist", artist.cut(MAX_TEXT)).put("album", album.cut(MAX_TEXT))
        .put("durMs", durMs).put("size", size).put("ext", ext).put("year", year).put("track", track).put("loved", loved).put("hidden", hidden)

    private fun JSONObject.toSong(): SyncSong? {
        val e = text("e")
        if (!isEntryId(e)) return null
        return SyncSong(
            e = e,
            title = text("title").cut(MAX_TEXT),
            artist = text("artist").cut(MAX_TEXT),
            album = text("album").cut(MAX_TEXT),
            durMs = optLong("durMs").coerceAtLeast(0),
            size = optLong("size").coerceAtLeast(0),
            ext = text("ext").take(10),
            year = optInt("year"),
            track = optInt("track"),
            loved = optBoolean("loved"),
            hidden = optBoolean("hidden"),
        )
    }

    private companion object {
        const val MAX_SONGS = 100_000
        const val MAX_TEXT = 500
        const val PAGE_SONGS = 500
        const val PAGE_BYTES = 900 * 1024
    }
}

/** A text field; "" when it's missing or null. */
internal fun JSONObject.text(name: String): String = if (isNull(name)) "" else optString(name)
