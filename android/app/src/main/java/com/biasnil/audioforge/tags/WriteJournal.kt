package com.biasnil.audioforge.tags

import java.io.File
import java.io.FileOutputStream
import java.io.InputStream

/**
 * A song that was being overwritten: [copy] is the finished file that goes
 * into [uri], which was [oldBytes] long before (-1 = unknown).
 */
class PendingWrite(val uri: String, val copy: File, val oldBytes: Long, val startedMs: Long) {
    /**
     * Whether a write cut off part-way can leave a file of [bytes]. If not,
     * the song was replaced since, and the copy mustn't go over it.
     */
    fun couldLeave(bytes: Long): Boolean =
        bytes < 0 || oldBytes < 0 || bytes in minOf(oldBytes, copy.length())..maxOf(oldBytes, copy.length())

    /**
     * Whether a file beginning with [head] was begun to be overwritten with
     * [copy]; if not, it's whole, perhaps changed by another app since.
     */
    fun beginsLike(head: ByteArray): Boolean =
        copy.inputStream().use { it.readNBytesCompat(head.size) }.contentEquals(head)
}

/** Up to [count] bytes from the start (InputStream.readNBytes needs Android 13). */
internal fun InputStream.readNBytesCompat(count: Int): ByteArray {
    val bytes = ByteArray(count)
    var length = 0
    while (length < count) {
        val read = read(bytes, length, count - length)
        if (read < 0) break
        length += read
    }
    return bytes.copyOf(length)
}

/**
 * Notes, next to each edited copy in [folder], which song is being
 * overwritten with it. The note is there exactly as long as the song may be
 * half written. Plain Java files, tested on the JVM.
 */
class WriteJournal(private val folder: File) {

    /** Call just before the first byte of [uri] changes. [copy] is complete on the disk from here on. */
    fun begin(uri: String, copy: File, oldBytes: Long) {
        val note = noteFor(copy)
        if (note.exists()) return // finishing an earlier write: its note stays as it was
        FileOutputStream(copy, true).use { it.fd.sync() }
        FileOutputStream(note).use {
            it.write("$oldBytes\n${copy.length()}\n$uri".toByteArray())
            it.fd.sync()
        }
    }

    fun isNoted(copy: File): Boolean = noteFor(copy).exists()

    /** [uri] is whole again: its notes go first, then the copies. */
    fun finish(uri: String) {
        for (write in pending().filter { it.uri == uri }) {
            noteFor(write.copy).delete()
            write.copy.delete()
        }
    }

    /** The writes that never got to [finish], newest first. A note without its whole copy is of no use. */
    fun pending(): List<PendingWrite> =
        folder.listFiles().orEmpty().filter { it.name.endsWith(NOTE) }.mapNotNull { note ->
            val lines = runCatching { note.readText().split('\n', limit = 3) }.getOrDefault(emptyList())
            val copy = File(folder, note.name.removeSuffix(NOTE))
            val oldBytes = lines.getOrNull(0)?.toLongOrNull() ?: return@mapNotNull null
            if (lines.size < 3 || !copy.exists() || copy.length() != lines[1].toLongOrNull()) return@mapNotNull null
            PendingWrite(lines[2], copy, oldBytes, note.lastModified())
        }.sortedByDescending { it.startedMs }

    /** Deletes what's older than [before] and isn't needed for a pending write. */
    fun clearLeftovers(before: Long) {
        val needed = pending().flatMap { listOf(it.copy, noteFor(it.copy)) }.toSet()
        for (file in folder.listFiles().orEmpty()) {
            if (file !in needed && file.lastModified() < before) file.delete()
        }
    }

    private fun noteFor(copy: File) = File(folder, copy.name + NOTE)

    private companion object {
        const val NOTE = ".note"
    }
}
