package com.biasnil.audioforge.data

import android.content.ContentResolver
import android.content.ContentUris
import android.database.Cursor
import android.net.Uri
import android.provider.MediaStore
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import java.io.IOException

/**
 * The phone's own music index (needs [audioPermission]). Fast: no file is opened.
 * Includes what Android files as podcasts (e.g. anything in a Podcasts folder);
 * those go to the Podcasts tab (Track.systemPodcast) -- and audiobooks, which go
 * to the Audiobooks tab (Track.systemAudiobook).
 */
class MediaStoreSource(private val resolver: ContentResolver) {

    suspend fun queryMusic(): List<Track> {
        val collection = MediaStore.Audio.Media.getContentUri(MediaStore.VOLUME_EXTERNAL)
        val tracks = ArrayList<Track>()
        val found = resolver.query(collection, PROJECTION, SELECTION, null, null) ?: throw IOException("The phone's music can't be read now")
        found.use { cursor ->
            val reader = TrackReader(cursor, collection)
            while (cursor.moveToNext()) {
                currentCoroutineContext().ensureActive()
                tracks += reader.read()
            }
        }
        return tracks
    }

    private companion object {
        val PROJECTION = arrayOf(
            MediaStore.Audio.Media._ID,
            MediaStore.MediaColumns.TITLE,
            MediaStore.Audio.AudioColumns.ARTIST,
            MediaStore.Audio.AudioColumns.ALBUM,
            MediaStore.Audio.AudioColumns.GENRE,
            MediaStore.Audio.AudioColumns.YEAR,
            MediaStore.Audio.AudioColumns.TRACK,
            MediaStore.MediaColumns.DURATION,
            MediaStore.MediaColumns.BITRATE,
            MediaStore.MediaColumns.DISPLAY_NAME,
            MediaStore.MediaColumns.SIZE,
            MediaStore.MediaColumns.RELATIVE_PATH,
            MediaStore.MediaColumns.VOLUME_NAME,
            MediaStore.MediaColumns.DATE_ADDED,
            MediaStore.Audio.AudioColumns.IS_PODCAST,
            MediaStore.Audio.AudioColumns.IS_AUDIOBOOK,
        )
        const val SELECTION = "${MediaStore.Audio.AudioColumns.IS_MUSIC} != 0 OR ${MediaStore.Audio.AudioColumns.IS_PODCAST} != 0" +
            " OR ${MediaStore.Audio.AudioColumns.IS_AUDIOBOOK} != 0"
    }
}

private class TrackReader(private val cursor: Cursor, private val collection: Uri) {
    private val id = cursor.getColumnIndexOrThrow(MediaStore.Audio.Media._ID)
    private val title = cursor.getColumnIndexOrThrow(MediaStore.MediaColumns.TITLE)
    private val artist = cursor.getColumnIndexOrThrow(MediaStore.Audio.AudioColumns.ARTIST)
    private val album = cursor.getColumnIndexOrThrow(MediaStore.Audio.AudioColumns.ALBUM)
    private val genre = cursor.getColumnIndexOrThrow(MediaStore.Audio.AudioColumns.GENRE)
    private val year = cursor.getColumnIndexOrThrow(MediaStore.Audio.AudioColumns.YEAR)
    private val track = cursor.getColumnIndexOrThrow(MediaStore.Audio.AudioColumns.TRACK)
    private val duration = cursor.getColumnIndexOrThrow(MediaStore.MediaColumns.DURATION)
    private val bitrate = cursor.getColumnIndexOrThrow(MediaStore.MediaColumns.BITRATE)
    private val name = cursor.getColumnIndexOrThrow(MediaStore.MediaColumns.DISPLAY_NAME)
    private val size = cursor.getColumnIndexOrThrow(MediaStore.MediaColumns.SIZE)
    private val relativePath = cursor.getColumnIndexOrThrow(MediaStore.MediaColumns.RELATIVE_PATH)
    private val volume = cursor.getColumnIndexOrThrow(MediaStore.MediaColumns.VOLUME_NAME)
    private val dateAdded = cursor.getColumnIndexOrThrow(MediaStore.MediaColumns.DATE_ADDED)
    private val podcast = cursor.getColumnIndexOrThrow(MediaStore.Audio.AudioColumns.IS_PODCAST)
    private val audiobook = cursor.getColumnIndexOrThrow(MediaStore.Audio.AudioColumns.IS_AUDIOBOOK)

    fun read(): Track {
        val fileName = cursor.getString(name).orEmpty()
        return Track(
            uri = ContentUris.withAppendedId(collection, cursor.getLong(id)).toString(),
            title = cursor.getString(title).cleanTag().ifEmpty { fileName.substringBeforeLast('.') },
            artist = cursor.getString(artist).cleanTag(),
            album = cursor.getString(album).cleanTag(),
            genre = cursor.getString(genre).cleanTag(),
            year = cursor.getInt(year),
            trackNumber = cursor.getInt(track),
            durationMs = cursor.getLong(duration),
            bitrateKbps = (cursor.getLong(bitrate) / 1000).toInt(),
            fileName = fileName,
            sizeBytes = cursor.getLong(size),
            folderKey = folderKey(cursor.getString(volume), cursor.getString(relativePath)),
            dateAddedMs = cursor.getLong(dateAdded) * 1000, // MediaStore stores seconds
            systemPodcast = cursor.getInt(podcast) != 0,
            systemAudiobook = cursor.getInt(audiobook) != 0,
        )
    }
}

/** "<volume>|<relative path>/" -- see Track.folderKey. */
private fun folderKey(volume: String?, relativePath: String?): String {
    val path = relativePath?.trim().orEmpty()
    if (path.isEmpty()) return ""
    return volume.orEmpty() + "|" + if (path.endsWith('/')) path else "$path/"
}

/** MediaStore reports missing tags as "<unknown>"; treat that as empty. */
private fun String?.cleanTag(): String =
    this?.trim()?.takeUnless { it == MediaStore.UNKNOWN_STRING }.orEmpty()
