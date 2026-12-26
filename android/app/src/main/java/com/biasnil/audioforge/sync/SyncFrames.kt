package com.biasnil.audioforge.sync

import org.json.JSONException
import org.json.JSONObject
import java.io.DataInputStream
import java.io.EOFException
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream

/** What travels on a Sync connection (docs/sync/SYNC_PROTOCOL.md, 5.2). */
sealed interface SyncFrame {
    class Json(val json: JSONObject) : SyncFrame
    /** A piece of file number [n]. */
    class Bytes(val n: Int, val data: ByteArray) : SyncFrame
}

/** Reads and writes frames: 4 bytes length, 1 byte type, then the payload. Blocking, no Android. */
object SyncFrames {
    const val MAX_JSON = 1024 * 1024
    const val MAX_FILE_DATA = 256 * 1024
    /** Before the other device is recognised. */
    const val MAX_STRANGER = 4 * 1024

    private const val JSON = 1
    private const val BYTES = 2

    /** The next frame, or null when the other side closed. Throws [IOException] on anything that isn't a proper frame. */
    fun read(input: InputStream, maxJson: Int = MAX_JSON): SyncFrame? {
        val data = DataInputStream(input)
        val length = try {
            data.readInt()
        } catch (e: EOFException) {
            return null
        }
        // Checked before any memory is reserved for it.
        if (length < 2) throw IOException("Bad frame length $length")
        when (val type = data.readUnsignedByte()) {
            JSON -> {
                if (length - 1 > maxJson) throw IOException("Message too long: $length")
                val payload = ByteArray(length - 1).also(data::readFully)
                return try {
                    SyncFrame.Json(JSONObject(String(payload, Charsets.UTF_8)))
                } catch (e: JSONException) {
                    throw IOException("Not a JSON object", e)
                }
            }
            BYTES -> {
                if (maxJson < MAX_JSON || length < 5 || length - 5 > MAX_FILE_DATA) throw IOException("Bad file frame: $length")
                val n = data.readInt()
                return SyncFrame.Bytes(n, ByteArray(length - 5).also(data::readFully))
            }
            else -> throw IOException("Unknown frame type $type")
        }
    }

    fun encode(json: JSONObject): ByteArray {
        val payload = json.toString().toByteArray(Charsets.UTF_8)
        if (payload.size > MAX_JSON) throw IOException("Message too long: ${payload.size}")
        return header(payload.size + 1, JSON) + payload
    }

    /** Writes [count] bytes of [data] as a piece of file [n]. */
    fun writeBytes(output: OutputStream, n: Int, data: ByteArray, count: Int) {
        require(count <= MAX_FILE_DATA)
        output.write(header(count + 5, BYTES) + int(n))
        output.write(data, 0, count)
    }

    private fun header(length: Int, type: Int) = int(length) + type.toByte()

    private fun int(value: Int) = byteArrayOf((value ushr 24).toByte(), (value ushr 16).toByte(), (value ushr 8).toByte(), value.toByte())
}
