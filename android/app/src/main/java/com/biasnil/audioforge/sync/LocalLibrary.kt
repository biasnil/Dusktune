package com.biasnil.audioforge.sync

import kotlinx.coroutines.flow.Flow
import java.io.Closeable
import java.io.File
import java.io.InputStream

/** A song of this device: what is sent about it, and what stays here. */
data class LocalSong(
    val song: SyncSong,
    /** Never sent. */
    val uri: String,
    /** The own file name without its ending. */
    val fileBase: String,
)

data class LocalPlaylist(val id: String, val name: String, val uris: List<String>)

/** A song's file, opened for sending. */
interface LocalFile : Closeable {
    val size: Long
    /** Changes when the file does (size and date), as it was when the file was opened. */
    val version: String
    /** The same, as it is now. */
    fun currentVersion(): String
    /** From the first byte: the checksum needs all of it, also when only the rest is sent. */
    val stream: InputStream
}

/** This device's songs, files and playlists, as Sync uses them. [AndroidLibrary], or one in memory for tests. */
interface LocalLibrary {
    /** Says that [songs] may give something else now. */
    val changes: Flow<Any?>

    /**
     * All music, the parts that aren't shown marked [SyncSong.hidden]. Waits
     * for the first scan, and throws when the music can't be read: an empty
     * list would have everything copied a second time.
     */
    suspend fun songs(): List<LocalSong>
    fun entryId(uri: String): String
    suspend fun open(uri: String): LocalFile
    fun freeBytes(): Long

    /** Adds a finished file as a new song and returns its URI. [name] is safe already; never replaces a file. */
    suspend fun save(part: File, name: String, ext: String): String
    /** Looks for new files; the saved songs are in [songs] when it returns. */
    suspend fun rescan()
    /**
     * Throws when [songs] lacks some that are only out of reach (a card that
     * is out, a scan that failed): comparing would have them copied again.
     */
    suspend fun checkComplete()

    suspend fun playlists(): List<LocalPlaylist>
    /** Returns the new playlist's id. */
    suspend fun createPlaylist(name: String, uris: List<String>): String
    /** Adds at the end what isn't in it. */
    suspend fun addToPlaylist(id: String, uris: List<String>)
    suspend fun love(uris: List<String>)

    companion object {
        /** An added folder can't be read. Only for this device's own page: never sent. */
        const val FOLDER = "folder"
    }
}

/** Keeps the app running while a Sync does; Android stops it otherwise. */
interface SyncKeepAlive {
    /** False when Android doesn't allow it now (app in the background). */
    fun start(): Boolean
    fun stop()
}

/** How long things wait; shorter in tests. */
class SyncTiming(
    /** A Sync without a connection ends after this. */
    val lostMs: Long = 10 * 60_000L,
    /** Between two "lib.changed". */
    val changedMs: Long = 5_000,
    val progressMs: Long = 500,
    /** A file of which nothing more comes. */
    val stallMs: Long = 60_000,
    val retryMs: Long = 2_000,
)

/** "Name.mp3", or "Name (2).mp3" and so on when that is [taken]. */
fun freeFileName(name: String, ext: String, taken: (String) -> Boolean): String {
    var file = "$name.$ext"
    var number = 2
    while (taken(file)) file = "$name (${number++}).$ext"
    return file
}

private val ENTRY = Regex("[0-9a-f]{32}")

internal fun isEntryId(text: String): Boolean = ENTRY.matches(text)

/** At most [length] characters, never half an emoji. */
internal fun String.cut(length: Int): String = if (this.length <= length) this else take(length).let { if (it.last().isHighSurrogate()) it.dropLast(1) else it }

/** Text from the other device as it may be shown. */
internal fun shownText(text: String): String = text.filterNot { it.isISOControl() || it.category == CharCategory.FORMAT }.trim().cut(300)
