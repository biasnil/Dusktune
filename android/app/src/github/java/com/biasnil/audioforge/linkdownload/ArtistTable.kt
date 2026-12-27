package com.biasnil.audioforge.linkdownload

import android.content.Context
import android.util.Log
import com.biasnil.audioforge.data.ArtistNames
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.channels.FileChannel
import java.security.MessageDigest
import java.text.Normalizer

/**
 * assets/artists.names: hashes of the artist names in MusicBrainz, with how
 * well known they are and how often they're a title, and of who made which single, EP or album. Built by tools/artist_table.py, which
 * describes the layout; [key] and [hash] must stay the same as there. It
 * stays in the APK and is mapped, so only the pages looked at are read.
 */
class ArtistTable(data: ByteBuffer) : ArtistNames {
    private val data = data.duplicate().order(ByteOrder.LITTLE_ENDIAN)
    private val names: Part
    private val pairs: Part

    init {
        require(this.data.getInt(0) == MAGIC) { "Not an artist table" }
        names = Part(4, values = true)
        pairs = Part(names.end, values = false)
        require(pairs.end == this.data.limit()) { "The artist table is cut off" }
    }

    /** One set of hashes: the first [bits] bits choose a bucket, which holds the next 16, sorted. */
    private inner class Part(at: Int, values: Boolean) {
        private val count = data.getInt(at)
        private val bits = data.getInt(at + 4)
        private val starts = at + 8
        private val rest = starts + 4 * ((1 shl bits) + 1)
        private val values = rest + 2 * count
        val end = this.values + if (values) count else 0

        /** Where [hash] is, or -1. */
        fun find(hash: Long): Int {
            val bucket = (hash ushr (64 - bits)).toInt()
            val wanted = (hash ushr (48 - bits)).toInt() and 0xFFFF
            var low = data.getInt(starts + 4 * bucket)
            var high = data.getInt(starts + 4 * bucket + 4) - 1
            while (low <= high) {
                val middle = (low + high) ushr 1
                val found = data.getShort(rest + 2 * middle).toInt() and 0xFFFF
                if (found == wanted) return middle
                if (found < wanted) low = middle + 1 else high = middle - 1
            }
            return -1
        }

        fun value(index: Int): Int = data.get(values + index).toInt() and 0xFF
    }

    override fun known(name: String): Int = value(name) and 15

    override fun titled(name: String): Int = value(name) shr 4

    private fun value(name: String): Int {
        val key = key(name)
        if (key.isEmpty()) return 0
        val at = names.find(hash(key))
        return if (at < 0) 0 else names.value(at)
    }

    override fun made(artist: String, title: String): Boolean {
        val by = key(artist)
        val called = key(title)
        return by.isNotEmpty() && called.isNotEmpty() && pairs.find(hash("$by\n$called")) >= 0
    }

    companion object {
        private const val MAGIC = 0x314E4641 // "AFN1"
        private const val ASSET = "artists.names"
        private const val TAG = "ArtistTable"
        private val MARKS = Regex("""\p{Mn}+""")

        @Volatile private var opened: ArtistTable? = null

        /** The bundled table; null when it can't be read, and names are then told apart without it. */
        fun open(context: Context): ArtistTable? = opened ?: synchronized(this) {
            opened ?: try {
                context.assets.openFd(ASSET).use { file ->
                    file.createInputStream().channel.use { channel ->
                        ArtistTable(channel.map(FileChannel.MapMode.READ_ONLY, file.startOffset, file.declaredLength))
                    }
                }.also { opened = it }
            } catch (e: Exception) {
                Log.w(TAG, "Couldn't read $ASSET", e)
                null
            }
        }

        /** [name] as it's compared: no case, accents, spacing or punctuation, no "The". */
        fun key(name: String): String {
            val text = Normalizer.normalize(name, Normalizer.Form.NFKD).replace(MARKS, "").lowercase().replace('ς', 'σ').removePrefix("the ")
            val key = StringBuilder(text.length)
            text.codePoints().filter(Character::isLetterOrDigit).forEach(key::appendCodePoint)
            return key.toString()
        }

        private fun hash(key: String): Long =
            ByteBuffer.wrap(MessageDigest.getInstance("MD5").digest(key.toByteArray())).long
    }
}
