package com.biasnil.audioforge.sync

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import java.io.ByteArrayInputStream
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicInteger
import kotlin.random.Random

/** A library in memory. A file's first line holds its tags, the way a real one brings its own along. */
class MemoryLibrary(private val name: String) : LocalLibrary {
    class Song(val fileName: String, val bytes: ByteArray, val hidden: Boolean = false, val loved: Boolean = false, val date: Int = 0)

    private val songs = MutableStateFlow<Map<String, Song>>(LinkedHashMap())
    val lists = MutableStateFlow<List<LocalPlaylist>>(emptyList())
    private val next = AtomicInteger()
    var free = 10L * 1024 * 1024 * 1024
    var scans = 0
    /** Sizes and lengths aren't known: only the tags, or the pairs, say what is what. */
    var bare = false
    var broken = false
    /** A card is out: some songs are only out of reach. */
    var folderGone = false
    /** What reading a file gives, for one that changes or breaks while it's sent. */
    var stream: (Song) -> InputStream = { ByteArrayInputStream(it.bytes) }
    var onSave: () -> Unit = {}
    var onScan: suspend () -> Unit = {}
    /** Opened for sending, by file name. */
    val opened: MutableList<String> = java.util.Collections.synchronizedList(ArrayList())

    val files: Map<String, Song> get() = songs.value
    val names: List<String> get() = songs.value.values.map { it.fileName }

    fun add(fileName: String, bytes: ByteArray, hidden: Boolean = false, loved: Boolean = false): String {
        val uri = "content://$name/${next.incrementAndGet()}"
        songs.update { it + (uri to Song(fileName, bytes, hidden, loved)) }
        return uri
    }

    fun change(uri: String, change: (Song) -> Song) = songs.update { it + (uri to change(it.getValue(uri))) }

    override val changes = songs

    override suspend fun songs(): List<LocalSong> {
        if (broken) throw IOException("no permission")
        return songs.value.map { (uri, song) ->
            val base = song.fileName.substringBeforeLast('.')
            val tags = String(song.bytes, 0, song.bytes.indexOf('\n'.code.toByte()).coerceAtLeast(0)).split('\t')
            LocalSong(
                SyncSong(
                    e = entryId(uri),
                    title = tags[0].ifEmpty { base },
                    artist = tags.getOrElse(1) { "" },
                    durMs = if (bare) 0 else tags.getOrElse(2) { "0" }.toLong(),
                    size = if (bare) 0 else song.bytes.size.toLong(),
                    ext = song.fileName.substringAfterLast('.', ""),
                    loved = song.loved,
                    hidden = song.hidden,
                ),
                uri, base,
            )
        }
    }

    override fun entryId(uri: String): String = MessageDigest.getInstance("SHA-256").digest(uri.toByteArray()).toHex().take(32)

    override suspend fun open(uri: String): LocalFile {
        val song = songs.value[uri] ?: throw IOException("gone")
        opened += song.fileName
        return object : LocalFile {
            override val size = song.bytes.size.toLong()
            override val version = "$size-${song.date}"
            override fun currentVersion() = songs.value[uri]?.let { "${it.bytes.size}-${it.date}" }.orEmpty()
            override val stream = this@MemoryLibrary.stream(song)
            override fun close() = stream.close()
        }
    }

    override fun freeBytes(): Long = free

    override suspend fun save(part: File, name: String, ext: String): String {
        onSave()
        return add(freeFileName(name, ext) { file -> names.any { it.equals(file, ignoreCase = true) } }, part.readBytes())
    }

    override suspend fun rescan() {
        scans++
        onScan()
    }

    override suspend fun checkComplete() {
        if (folderGone) throw SyncException(LocalLibrary.FOLDER)
    }

    override suspend fun playlists(): List<LocalPlaylist> = lists.value

    override suspend fun createPlaylist(name: String, uris: List<String>): String {
        val id = "list${next.incrementAndGet()}"
        lists.update { it + LocalPlaylist(id, name, uris) }
        return id
    }

    override suspend fun addToPlaylist(id: String, uris: List<String>) =
        lists.update { all -> all.map { if (it.id == id) it.copy(uris = it.uris + uris) else it } }

    override suspend fun love(uris: List<String>) = uris.forEach { uri -> change(uri) { Song(it.fileName, it.bytes, it.hidden, loved = true, it.date) } }

    companion object {
        /** Other titles get other sizes: with the same one they would be the same song. */
        fun file(title: String, artist: String = "", durMs: Long = 0, size: Int = 1000 + (title.hashCode() and 0xfff), seed: Int = title.hashCode()): ByteArray {
            val head = (if (title.isEmpty()) "\n" else "$title\t$artist\t$durMs\n").toByteArray()
            return head + Random(seed).nextBytes(size)
        }
    }
}
