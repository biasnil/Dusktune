package com.biasnil.audioforge.tags

import android.content.ContentValues
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.Uri
import android.provider.MediaStore
import android.util.Log
import com.biasnil.audioforge.data.Track
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.withContext
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileOutputStream
import java.io.IOException

/**
 * Edits a track's tags in place. Android hands out content:// URIs, not
 * file paths, so the song is copied to a temp file, edited there with
 * [TagFileEditor], then written back over the original.
 *
 * The caller must already hold write access (MediaStore write request, or
 * a folder's persisted write permission); without it the write-back throws
 * SecurityException.
 */
class TagEditor(private val context: Context) {

    /** Renames a phone-library song's file to [newName] (with its extension); it keeps its place in playlists and stats. */
    suspend fun renameFile(track: Track, newName: String) = withContext(Dispatchers.IO) {
        val values = ContentValues().apply { put(MediaStore.MediaColumns.DISPLAY_NAME, newName) }
        check(context.contentResolver.update(Uri.parse(track.uri), values, null, null) > 0) { "Couldn't rename ${track.fileName}" }
    }

    private val resolver = context.contentResolver
    // Not in the cache: Android may empty that while a copy is still needed to repair its song.
    private val folder = File(context.noBackupFilesDir, "tag-edit")
    private val journal = WriteJournal(folder)
    /** Notes and copies from before this belong to a run of the app that's over. */
    private val startedAt = System.currentTimeMillis()
    private val writeLock = Mutex()

    private val _needRepair = MutableStateFlow<List<String>>(emptyList())
    /** Songs (URIs) whose last write was cut off and that Android has to allow again before [finishInterrupted] can repair them. */
    val needRepair: StateFlow<List<String>> = _needRepair.asStateFlow()

    suspend fun read(track: Track): TagFileEditor.Fields = withContext(Dispatchers.IO) {
        val temp = copyToTemp(track)
        try {
            TagFileEditor.read(temp)
        } finally {
            temp.delete()
        }
    }

    /** Throws [TagEditException], [SecurityException] or [IOException]; on any of them the original file is untouched, or put right by [finishInterrupted]. */
    suspend fun write(track: Track, original: Map<String, String>, edited: Map<String, String>) =
        editCopy(track) { TagFileEditor.write(it, original, edited) }

    /** Embeds [image] as [track]'s front cover (see [prepareCoverImage]). Same guarantees as [write]. */
    suspend fun writeCover(track: Track, image: CoverImage) =
        editCopy(track) { TagFileEditor.writeCover(it, image.bytes, image.mimeType) }

    private suspend fun editCopy(track: Track, edit: (File) -> Unit) = withContext(Dispatchers.IO) {
        writeLock.withLock {
            val temp = copyToTemp(track)
            try {
                edit(temp) // fails before the original is touched
                writeBack(Uri.parse(track.uri), temp)
            } finally {
                // Broken off while writing the song: the copy is what repairs it.
                if (!journal.isNoted(temp)) temp.delete()
            }
        }
    }

    /**
     * Completes writes that were cut off when the app was last closed (killed,
     * phone switched off), and clears old copies. A song Android doesn't let the
     * app change any more keeps its copy and is listed in [needRepair]; editing
     * that song again starts from the copy, which repairs it too. True if a song
     * was repaired.
     */
    suspend fun finishInterrupted(): Boolean = withContext(Dispatchers.IO) {
        File(context.cacheDir, "tag-edit").deleteRecursively() // where the copies were before
        var repaired = false
        val refused = ArrayList<String>()
        for (write in journal.pending().filter { it.startedMs < startedAt }) {
            writeLock.withLock {
                if (!journal.isNoted(write.copy)) return@withLock // edited again meanwhile
                try {
                    if (isHalfWritten(write)) {
                        writeBack(Uri.parse(write.uri), write.copy)
                        repaired = true
                    } else {
                        journal.finish(write.uri)
                    }
                } catch (e: SecurityException) {
                    // The only whole copy of the song: kept until the user lets it be repaired.
                    Log.w(TAG, "Not allowed to finish writing ${write.uri}", e)
                    refused += write.uri
                } catch (e: Exception) {
                    Log.w(TAG, "Couldn't finish writing ${write.uri}", e)
                    if (startedAt - write.startedMs > KEEP_MS) journal.finish(write.uri)
                }
            }
        }
        journal.clearLeftovers(startedAt)
        _needRepair.value = refused.distinct()
        repaired
    }

    private fun isHalfWritten(write: PendingWrite): Boolean =
        write.couldLeave(resolver.openFileDescriptor(Uri.parse(write.uri), "r")?.use { it.statSize } ?: -1)

    private fun headOf(track: Track): ByteArray =
        resolver.openInputStream(Uri.parse(track.uri))?.use { it.readNBytesCompat(DEFAULT_BUFFER_SIZE) } ?: ByteArray(0)

    /** Image bytes ready to embed. */
    class CoverImage(val bytes: ByteArray, val mimeType: String)

    /**
     * Reads a picked image. JPEG/PNG up to [MAX_COVER_PX] are embedded as-is
     * (like the desktop); anything bigger, or another format (HEIC, WebP...),
     * is scaled down and re-encoded as JPEG -- a phone photo can be 10 MB,
     * which would otherwise be copied into every song it's used for.
     */
    suspend fun prepareCoverImage(imageUri: Uri): CoverImage = withContext(Dispatchers.IO) {
        val bytes = resolver.openInputStream(imageUri)?.use { it.readBytes() }
            ?: throw IOException("Couldn't open $imageUri")
        prepareCoverBytes(bytes)
    }

    /** The same for image bytes already in hand (a cover found online). */
    suspend fun prepareCoverBytes(bytes: ByteArray): CoverImage = withContext(Dispatchers.IO) {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) throw IOException("Not an image")
        val mime = bounds.outMimeType
        val largest = maxOf(bounds.outWidth, bounds.outHeight)
        if ((mime == "image/jpeg" || mime == "image/png") && largest <= MAX_COVER_PX) {
            return@withContext CoverImage(bytes, mime)
        }
        var sample = 1
        while (largest / (sample * 2) >= MAX_COVER_PX) sample *= 2
        val decoded = BitmapFactory.decodeByteArray(bytes, 0, bytes.size, BitmapFactory.Options().apply { inSampleSize = sample })
            ?: throw IOException("Couldn't decode image")
        val scale = MAX_COVER_PX.toFloat() / maxOf(decoded.width, decoded.height)
        val scaled = if (scale < 1f) {
            Bitmap.createScaledBitmap(decoded, (decoded.width * scale).toInt(), (decoded.height * scale).toInt(), true)
        } else {
            decoded
        }
        val out = ByteArrayOutputStream()
        scaled.compress(Bitmap.CompressFormat.JPEG, 90, out)
        CoverImage(out.toByteArray(), "image/jpeg")
    }

    private fun copyToTemp(track: Track): File {
        // jaudiotagger picks the format by extension.
        val extension = track.fileName.substringAfterLast('.', "").ifEmpty { "mp3" }
        folder.mkdirs()
        val temp = File.createTempFile("edit", ".$extension", folder)
        try {
            // A song whose last write was cut off is only whole in that write's copy.
            val whole = journal.pending().firstOrNull { it.uri == track.uri }
                ?.takeIf { runCatching { isHalfWritten(it) && it.beginsLike(headOf(track)) }.getOrDefault(false) }?.copy
            val input = whole?.inputStream() ?: resolver.openInputStream(Uri.parse(track.uri))
                ?: throw IOException("Couldn't open ${track.fileName}")
            input.use { source -> temp.outputStream().use { source.copyTo(it) } }
        } catch (e: Exception) {
            temp.delete()
            throw e
        }
        return temp
    }

    /**
     * Overwrites [uri] with [source] and trims it to the new length -- a
     * shorter tag block mustn't leave the old file's tail behind (not every
     * provider honors the "truncate" open mode, so it's done explicitly).
     * Noted in the [journal] meanwhile, so a write that's cut off is finished
     * by [finishInterrupted].
     */
    private fun writeBack(uri: Uri, source: File) {
        val descriptor = resolver.openFileDescriptor(uri, "rw") ?: throw IOException("Couldn't open $uri for writing")
        descriptor.use {
            journal.begin(uri.toString(), source, it.statSize)
            // Not closed separately: closing the descriptor (use) closes it.
            val output = FileOutputStream(it.fileDescriptor)
            val channel = output.channel
            channel.position(0)
            source.inputStream().use { input -> input.copyTo(output) }
            output.flush()
            channel.truncate(source.length())
            // On the disk before the note goes; not every provider's file can be synced.
            runCatching { it.fileDescriptor.sync() }
        }
        journal.finish(uri.toString())
    }

    private companion object {
        const val TAG = "TagEditor"
        const val MAX_COVER_PX = 1200
        /** How long the copy of a song that can't be read any more (deleted, card removed) is kept. */
        const val KEEP_MS = 30L * 24 * 60 * 60 * 1000
    }
}
