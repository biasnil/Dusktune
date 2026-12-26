package com.biasnil.audioforge.sync

import android.content.ContentValues
import android.content.Context
import android.net.Uri
import android.os.Environment
import android.os.ParcelFileDescriptor
import android.os.StatFs
import android.provider.DocumentsContract
import android.provider.MediaStore
import android.system.Os
import android.system.OsConstants
import android.webkit.MimeTypeMap
import com.biasnil.audioforge.data.AppStore
import com.biasnil.audioforge.data.LibraryRepository
import com.biasnil.audioforge.data.MediaStoreSource
import com.biasnil.audioforge.data.SongDataStore
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.data.mergeSources
import com.biasnil.audioforge.data.scanUri
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.flow
import kotlinx.coroutines.flow.emitAll
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap

/**
 * The phone's music for Sync: the Songs list as it is shown, everything else
 * the app knows of as hidden, and new songs saved to Music/AudioForge.
 */
class AndroidLibrary(
    private val context: Context,
    private val library: LibraryRepository,
    private val songData: SongDataStore,
    private val store: AppStore,
    /** A song's URI -> its entry id. */
    private val makeEntryId: (String) -> String,
) : LocalLibrary {
    private val resolver = context.contentResolver
    private val entryIds = ConcurrentHashMap<String, String>()

    override fun entryId(uri: String): String = entryIds.getOrPut(uri) { makeEntryId(uri) }

    override val changes: Flow<Any?> = flow {
        // The first look at the Loved songs reads their file.
        val loved = withContext(Dispatchers.IO) { songData.stats }.map { stats -> stats.filterValues { it.favorite }.keys }.distinctUntilChanged()
        emitAll(combine(library.tracks, library.scanned, library.hasAudioPermission, loved) { tracks, scanned, _, keys -> Triple(tracks, scanned, keys) })
    }

    override suspend fun songs(): List<LocalSong> {
        library.scanning.first { !it }
        if (library.scanned.value.isEmpty()) scan() // it may have failed; a phone without any music is scanned once more for nothing
        if (library.scanned.value.isEmpty() && library.scanFailed) throw IOException("The scan failed")
        val settings = store.settings.value
        val readsPhone = settings.includePhoneLibrary
        // Without the permission the app sees none of the phone's songs, and would have them all copied again.
        if (readsPhone && !library.hasAudioPermission.value) throw IOException("No access to the music")
        return withContext(Dispatchers.IO) {
            val shown = library.tracks.value
            val shownUris = shown.mapTo(HashSet()) { it.uri }
            // With the phone's own music turned off it is still there, also what Sync has saved.
            val rest = library.scanned.value + if (readsPhone) emptyList() else MediaStoreSource(resolver).queryMusic()
            // One file seen twice (phone library and an added folder) is one song, and the shown one.
            mergeSources(shown, rest.filter { it.uri !in shownUris }).map { it.toLocal(hidden = it.uri !in shownUris) }
        }
    }

    override suspend fun checkComplete() {
        if (library.scanFailed) throw IOException("The scan failed")
        val lost = withContext(Dispatchers.IO) { store.settings.value.folders.any { !canList(Uri.parse(it)) } }
        if (lost) throw SyncException(LocalLibrary.FOLDER)
    }

    private fun canList(tree: Uri): Boolean = try {
        val children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree))
        resolver.query(children, arrayOf(DocumentsContract.Document.COLUMN_DOCUMENT_ID), null, null, null)?.use { true } ?: false
    } catch (e: Exception) {
        false
    }

    private fun Track.toLocal(hidden: Boolean): LocalSong {
        val base = fileName.substringBeforeLast('.')
        return LocalSong(
            song = SyncSong(
                e = entryId(uri),
                title = title.ifEmpty { base },
                artist = artist,
                album = album,
                durMs = durationMs.coerceAtLeast(0),
                size = sizeBytes.coerceAtLeast(0),
                ext = fileName.substringAfterLast('.', "").lowercase(Locale.ROOT),
                year = year,
                track = trackNumber,
                loved = songData.isFavorite(uri),
                hidden = hidden,
            ),
            uri = uri,
            fileBase = base,
        )
    }

    override suspend fun open(uri: String): LocalFile = withContext(Dispatchers.IO) {
        val descriptor = resolver.openFileDescriptor(Uri.parse(uri), "r") ?: throw IOException("Couldn't open the song")
        try {
            OpenFile(descriptor)
        } catch (e: Exception) {
            descriptor.close()
            throw e
        }
    }

    private class OpenFile(private val descriptor: ParcelFileDescriptor) : LocalFile {
        override val size: Long
        override val version: String
        override val stream: InputStream

        init {
            val stat = Os.fstat(descriptor.fileDescriptor)
            // A folder app may hand out a pipe: no size, and it can't be read twice.
            if (!OsConstants.S_ISREG(stat.st_mode)) throw IOException("Not a plain file")
            size = stat.st_size
            version = "${stat.st_size}-${stat.st_mtime}"
            stream = ParcelFileDescriptor.AutoCloseInputStream(descriptor)
        }

        override fun currentVersion(): String = Os.fstat(descriptor.fileDescriptor).let { "${it.st_size}-${it.st_mtime}" }

        override fun close() = stream.close()
    }

    override fun freeBytes(): Long = try {
        StatFs(Environment.getExternalStorageDirectory().path).availableBytes
    } catch (e: IllegalArgumentException) {
        0 // not mounted
    }

    override suspend fun save(part: File, name: String, ext: String): String = withContext(Dispatchers.IO) {
        val size = part.length()
        val collection = MediaStore.Audio.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)
        val values = ContentValues().apply {
            put(MediaStore.MediaColumns.DISPLAY_NAME, freeFileName(name, ext, ::isTaken))
            put(MediaStore.MediaColumns.MIME_TYPE, mimeType(ext))
            put(MediaStore.MediaColumns.RELATIVE_PATH, FOLDER)
            put(MediaStore.MediaColumns.IS_PENDING, 1)
        }
        // A file the app can't see may have this name too: then Android numbers the new one.
        val target = resolver.insert(collection, values) ?: throw IOException("Couldn't make the file")
        try {
            val written = resolver.openOutputStream(target)?.use { output -> part.inputStream().use { it.copyTo(output, 256 * 1024) } }
            if (written != size) throw IOException("Wrote $written of $size")
            val uri = scanUri(target)
            // Before it can be seen, or the length limits could leave it out for a moment.
            withContext(Dispatchers.Main) {
                store.update { it.copy(addedByHand = it.addedByHand + uri, savedBySync = it.savedBySync + uri) }
                store.flush()
            }
            val shown = resolver.update(target, ContentValues().apply { put(MediaStore.MediaColumns.IS_PENDING, 0) }, null, null)
            if (shown == 0) throw IOException("The new file is gone")
            uri
        } catch (e: Exception) {
            runCatching { resolver.delete(target, null, null) } // our own, unfinished
            throw e
        }
    }

    private fun isTaken(fileName: String): Boolean = resolver.query(
        MediaStore.Audio.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY),
        arrayOf(MediaStore.MediaColumns._ID),
        "${MediaStore.MediaColumns.RELATIVE_PATH} = ? AND ${MediaStore.MediaColumns.DISPLAY_NAME} = ? COLLATE NOCASE",
        arrayOf(FOLDER, fileName),
        null,
    )?.use { it.count > 0 } == true

    /** Android's own type for [ext]: with another one it would add a second ending ("Song.m4a.mp3"). */
    private fun mimeType(ext: String): String =
        MimeTypeMap.getSingleton().getMimeTypeFromExtension(ext)?.takeIf { it.startsWith("audio/") } ?: when (ext) {
            "mp3" -> "audio/mpeg"
            "m4a" -> "audio/mp4"
            "ogg", "opus" -> "audio/ogg"
            else -> "audio/$ext"
        }

    override suspend fun rescan() = scan()

    private suspend fun scan() {
        withContext(Dispatchers.Main) { library.refresh() }
        // A newer scan takes over from this one: "scanning" stays on until the last is through.
        withTimeoutOrNull(SCAN_MS) { library.scanning.first { !it } }
    }

    override suspend fun playlists(): List<LocalPlaylist> = store.settings.value.playlists.map { LocalPlaylist(it.id, it.name, it.trackUris) }

    override suspend fun createPlaylist(name: String, uris: List<String>): String = withContext(Dispatchers.Main) {
        library.createPlaylist(name).also { if (uris.isNotEmpty()) library.addToPlaylistUnique(it, uris) }
    }

    override suspend fun addToPlaylist(id: String, uris: List<String>) = withContext(Dispatchers.Main) { library.addToPlaylistUnique(id, uris) }

    override suspend fun love(uris: List<String>) {
        withContext(Dispatchers.IO) { songData.stats } // reads its file the first time
        withContext(Dispatchers.Main) { songData.setFavorite(uris, true) }
    }

    private companion object {
        /** As MediaStore writes it: with the slash. */
        val FOLDER = "${Environment.DIRECTORY_MUSIC}/AudioForge/"
        const val SCAN_MS = 120_000L
    }
}
