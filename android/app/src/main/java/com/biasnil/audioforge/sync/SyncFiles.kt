package com.biasnil.audioforge.sync

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.security.MessageDigest
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger

/** Runs [block] as long as connection number [connection] is there, and throws [SyncException.LOST] when it goes. */
internal suspend fun <T> SyncLink.whileConnected(connection: Int, block: suspend CoroutineScope.() -> T): T = coroutineScope {
    val watch = launch {
        peer.first { it?.connection != connection }
        throw SyncException(SyncException.LOST)
    }
    try {
        block()
    } finally {
        watch.cancel()
    }
}

/** Sends a message nobody waits for, when that's still possible. */
internal suspend fun SyncLink.tellIfPossible(type: String, fields: JSONObject = JSONObject()) {
    withContext(NonCancellable) {
        withTimeoutOrNull(2_000) {
            try {
                tell(type, fields)
            } catch (e: SyncException) {
                // Not connected: the other side finds out by itself.
            }
        }
    }
}

/** Gives the other device the files it asks for (docs/sync/SYNC_PROTOCOL.md, 7.2). */
class FileSender(private val link: SyncLink, private val library: LocalLibrary, private val songs: SyncSongs) {
    private val turn = Mutex()
    /** One file at a time; a new request means the one before was given up. */
    private val newest = AtomicInteger()
    /** Goes up for as long as the app runs, so that a number never comes twice on a connection. */
    private val numbers = AtomicInteger()
    private val cancelled: MutableSet<Int> = ConcurrentHashMap.newKeySet()

    init {
        link.on("file.get") { send(it) }
        link.on("file.cancel") { message ->
            // Only a number that was given out, so that the set can't be filled up from outside.
            message.json.optInt("n").takeIf { it in 1..numbers.get() }?.let(cancelled::add)
        }
    }

    private suspend fun send(request: SyncIncoming) {
        val me = newest.incrementAndGet()
        val at = request.json.optLong("at", 0)
        val asked = request.json.text("ver")
        val entry = songs.mineNow().byEntry[request.json.text("e")]
        if (entry == null || entry.song.hidden || entry.song.ext !in SYNC_EXTENSIONS) throw SyncException("not_found")
        if (at < 0 || at > 0 && asked.isEmpty()) throw SyncException("bad")
        turn.withLock {
            if (newest.get() != me) throw SyncException("busy")
            val file = try {
                withContext(Dispatchers.IO) { library.open(entry.uri) }
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                throw SyncException("not_found", e)
            }
            try {
                if (asked.isNotEmpty() && asked != file.version || at > file.size) throw SyncException("changed")
                send(request, entry, file, at, me)
            } finally {
                withContext(NonCancellable + Dispatchers.IO) { runCatching { file.close() } }
            }
        }
    }

    private suspend fun send(request: SyncIncoming, entry: LocalSong, file: LocalFile, at: Long, me: Int) {
        val n = numbers.incrementAndGet()
        val song = entry.song
        val name = if (song.artist.isEmpty() || song.title.isEmpty() || song.title == entry.fileBase) entry.fileBase.ifEmpty { song.title } else "${song.artist} - ${song.title}"
        request.answer(
            "file.begin",
            JSONObject().put("n", n).put("size", file.size).put("ver", file.version).put("ext", song.ext).put("name", name.cut(500)),
        )
        val digest = MessageDigest.getInstance("SHA-256")
        val buffer = ByteArray(SyncFrames.MAX_FILE_DATA)
        var done = 0L
        try {
            while (done < file.size) {
                if (newest.get() != me || cancelled.remove(n)) return
                // Up to `at` it is only read for the checksum.
                val until = if (done < at) at else file.size
                val count = withContext(Dispatchers.IO) { file.stream.read(buffer, 0, minOf(buffer.size.toLong(), until - done).toInt()).also { if (it > 0) digest.update(buffer, 0, it) } }
                if (count <= 0) throw SyncException("changed")
                if (done >= at) link.sendBytes(n, buffer, count)
                done += count
            }
            if (withContext(Dispatchers.IO) { file.currentVersion() } != file.version) throw SyncException("changed")
        } catch (e: SyncException) {
            throw e
        } catch (e: IOException) {
            throw SyncException("not_found", e)
        }
        link.tell("file.end", JSONObject().put("n", n).put("sha256", digest.digest().toHex()))
    }
}

/** A whole and checked file, still in its temporary place. */
class FetchedFile(val file: File, val name: String)

/**
 * Asks for files and writes them to [folder] (docs/sync/SYNC_PROTOCOL.md,
 * 7.2). What was cut off stays there for a week, to go on with.
 */
class FileReceiver(
    private val link: SyncLink,
    private val folder: File,
    private val freeBytes: () -> Long,
    private val timing: SyncTiming = SyncTiming(),
) {
    @Volatile private var open: Incoming? = null

    init {
        link.on("file.end") { message -> open?.takeIf { it.n == message.json.optInt("n", -1) }?.end(message.json.text("sha256")) }
        // The sender couldn't read on after file.begin.
        link.on("error") { message -> open?.takeIf { it.request == message.json.optInt("re", -1) }?.result?.complete(message.json.text("code").ifEmpty { "bad" }) }
        link.onBytes { n, data -> open?.takeIf { it.n == n }?.write(data) }
    }

    /** Throws away parts nobody came back for. */
    suspend fun tidy() = withContext(Dispatchers.IO) {
        val old = System.currentTimeMillis() - KEEP_MS
        folder.walkBottomUp().filter { it.isFile && it.lastModified() < old }.forEach { it.delete() }
    }

    suspend fun discard(device: String, isDone: (entry: String) -> Boolean) = withContext(Dispatchers.IO) {
        folderOf(device).listFiles { file -> isDone(file.nameWithoutExtension) }?.forEach { it.delete() }
    }

    private fun folderOf(device: String) = File(folder, device.filter { it.isLetterOrDigit() }.take(16).ifEmpty { "device" })

    /**
     * Copies one song of the other device's list. Throws a [SyncException]:
     * [SyncException.LOST] when the connection went (the part stays), "space",
     * [NO_TRANSFER] when nothing comes through although the device is there, or
     * another code when this song can't be copied.
     */
    suspend fun fetch(song: SyncSong, device: String, received: (Long) -> Unit): FetchedFile {
        if (!isEntryId(song.e) || song.hidden || song.ext !in SYNC_EXTENSIONS) throw SyncException("bad")
        val connection = link.peer.value?.connection ?: throw SyncException(SyncException.LOST)
        val base = folderOf(device)
        val part = File(base, song.e + ".part")
        val info = File(base, song.e + ".json")
        var wrong = 0
        var silent = 0
        while (true) {
            var resumed = false
            try {
                return once(song, part, info, connection, received) { resumed = it }
            } catch (e: SyncException) {
                if (e.code == SyncException.LOST) {
                    // The files' own connection can go alone: a few more tries, with what is there.
                    if (link.peer.value?.connection != connection) throw e
                    if (++silent >= 5) throw SyncException(NO_TRANSFER, e)
                    delay(timing.retryMs)
                    continue
                }
                withContext(NonCancellable + Dispatchers.IO) {
                    part.delete()
                    info.delete()
                }
                // The file isn't the one the part is from: that wasn't a try yet.
                if (e.code == "changed" && resumed) continue
                if ((e.code == "changed" || e.code == CHECKSUM) && ++wrong < 2) continue
                throw e
            }
        }
    }

    private suspend fun once(song: SyncSong, part: File, info: File, connection: Int, received: (Long) -> Unit, resumed: (Boolean) -> Unit): FetchedFile {
        val incoming = withContext(Dispatchers.IO) { prepare(song, part, info, received) }
        resumed(incoming.at > 0)
        open = incoming
        try {
            val fields = JSONObject().put("e", song.e).put("at", incoming.at)
            if (incoming.at > 0) fields.put("ver", incoming.version)
            link.whileConnected(connection) {
                link.ask("file.get", fields, incoming::begin)
                while (true) {
                    val before = incoming.length
                    val problem = withTimeoutOrNull(timing.stallMs) { incoming.result.await() }
                    if (problem == OK) break
                    if (problem != null) throw SyncException(problem)
                    if (incoming.length == before && !incoming.result.isCompleted) throw SyncException(SyncException.LOST)
                }
            }
            incoming.close()
            return FetchedFile(part, incoming.name)
        } catch (e: Throwable) {
            // Refused, given up or stopped: the sender needn't go on.
            if (incoming.n > 0 && !incoming.ended) link.tellIfPossible("file.cancel", JSONObject().put("n", incoming.n))
            throw e
        } finally {
            open = null
            withContext(NonCancellable) { incoming.close() }
        }
    }

    /** Goes on with a part from before, if there is one that can be used. */
    private fun prepare(song: SyncSong, part: File, info: File, received: (Long) -> Unit): Incoming {
        val digest = MessageDigest.getInstance("SHA-256")
        val at = part.length()
        val version = if (at > 0 && part.lastModified() > System.currentTimeMillis() - KEEP_MS) try {
            JSONObject(info.readText()).text("ver")
        } catch (e: IOException) {
            ""
        } catch (e: JSONException) {
            ""
        } else ""
        if (version.isEmpty()) {
            part.delete()
            info.delete()
            return Incoming(song, part, info, 0, "", digest, received)
        }
        part.inputStream().use { input ->
            val buffer = ByteArray(64 * 1024)
            while (true) {
                val count = input.read(buffer)
                if (count < 0) break
                digest.update(buffer, 0, count)
            }
        }
        return Incoming(song, part, info, at, version, digest, received)
    }

    private inner class Incoming(
        private val song: SyncSong,
        private val part: File,
        private val info: File,
        val at: Long,
        @Volatile var version: String,
        private val digest: MessageDigest,
        private val received: (Long) -> Unit,
    ) {
        /** Its transfer number, once the sender has begun. */
        @Volatile var n = -1
        @Volatile var request = -1
        @Volatile var name = ""
        @Volatile var length = at
        /** The sender is through with it. */
        @Volatile var ended = false
        /** [OK], or why not. */
        val result = CompletableDeferred<String>()
        private var size = 0L
        private var out: FileOutputStream? = null
        private var closed = false
        private val lock = Mutex()

        /** Called before any of the file's bytes are read, so it must not wait for anything. */
        fun begin(answer: JSONObject) {
            size = answer.optLong("size", -1)
            name = answer.text("name")
            val sent = answer.text("ver")
            request = answer.optInt("re", -1)
            val free = freeBytes()
            val problem = when {
                size <= 0 || size > MAX_FILE || sent.isEmpty() || sent.length > 200 -> "bad"
                song.size > 0 && size > song.size + song.size / 10 -> "bad"
                answer.text("ext") != song.ext -> "bad"
                at > 0 && (sent != version || at > size) -> "changed"
                // Twice the file for a moment: it is copied from here into the music library.
                free - (size - at) < KEEP_FREE || free - (size - at) - size < KEEP_FREE / 10 -> "space"
                else -> null
            }
            version = sent
            if (problem != null) result.complete(problem)
            n = answer.optInt("n", -1)
            if (n < 0) result.complete("bad")
            received(length)
        }

        suspend fun write(data: ByteArray) = lock.withLock {
            if (closed || result.isCompleted) return@withLock
            if (length + data.size > size) {
                result.complete("bad")
                return@withLock
            }
            try {
                withContext(Dispatchers.IO) {
                    val output = out ?: run {
                        part.parentFile?.mkdirs()
                        info.writeText(JSONObject().put("ver", version).toString())
                        FileOutputStream(part, at > 0).also { out = it }
                    }
                    output.write(data)
                    digest.update(data)
                }
                length += data.size
                received(length)
            } catch (e: IOException) {
                result.complete(if (freeBytes() < KEEP_FREE / 10) "space" else "disk")
            }
        }

        suspend fun end(checksum: String) = lock.withLock {
            if (closed || result.isCompleted) return@withLock
            ended = true
            result.complete(if (length == size && digest.digest().toHex() == checksum) OK else CHECKSUM)
        }

        suspend fun close() = lock.withLock {
            closed = true
            withContext(Dispatchers.IO) {
                try {
                    out?.close()
                } catch (e: IOException) {
                    // The size is checked again before the song is added.
                }
            }
            out = null
        }
    }

    companion object {
        const val NO_TRANSFER = "no_transfer"
        private const val CHECKSUM = "checksum"
        private const val OK = "ok"
        private const val MAX_FILE = 2L * 1024 * 1024 * 1024
        /** What must stay free on this device. */
        const val KEEP_FREE = 500L * 1024 * 1024
        private const val KEEP_MS = 7 * 24 * 60 * 60_000L
    }
}
