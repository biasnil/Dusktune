package com.biasnil.audioforge.sync

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import org.json.JSONArray
import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.security.SecureRandom

/** The device this one is paired with. A new object for every pairing, also with the same device. */
class PairedDevice(val fingerprint: ByteArray, val kind: String, val own: ByteArray) {
    /** How it is called in a "here" answer. */
    val key: String = keyOf(fingerprint)
    val fingerprintHex: String = fingerprint.toHex()

    companion object {
        fun keyOf(fingerprint: ByteArray): String = fingerprint.toHex().take(8)
    }
}

/**
 * The paired device and the secret for the entry ids, in [dir] (inside
 * noBackupFilesDir: on another phone neither would mean anything). Reads and
 * writes files: not for the main thread. No Android.
 */
class SyncStore(private val dir: File) {
    private val pairedFile = File(dir, PAIRED)
    private val secretFile = File(dir, "secret")

    private val _paired = MutableStateFlow<PairedDevice?>(null)
    val paired: StateFlow<PairedDevice?> = _paired
    private val _name = MutableStateFlow<String?>(null)
    /** What the paired device is called. */
    val name: StateFlow<String?> = _name

    /** Where the paired device was, the last one that worked first. */
    @Volatile
    var addresses: List<SyncAddress> = emptyList()
        private set

    @Synchronized
    fun load() {
        if (_paired.value != null) return
        val json = try {
            JSONObject(pairedFile.readText())
        } catch (e: IOException) {
            return
        } catch (e: JSONException) {
            return
        }
        val fingerprint = json.optString("f").hexToBytes(32) ?: return
        val own = json.optString("own").hexToBytes(32) ?: return
        addresses = readAddresses(json.optJSONArray("a"))
        _name.value = cleanName(json.optString("name"))
        _paired.value = PairedDevice(fingerprint, json.optString("kind"), own)
    }

    /** Replaces the paired device. It's on disk when this returns; if that fails, nothing has changed. */
    @Synchronized
    fun pair(device: PairedDevice, name: String, at: List<SyncAddress>) {
        val addresses = at.distinct().take(MAX_ADDRESSES)
        write(device, name, addresses)
        this.addresses = addresses
        _name.value = name
        _paired.value = device
    }

    @Synchronized
    fun forget() {
        _paired.value = null
        _name.value = null
        addresses = emptyList()
        pairedFile.delete()
    }

    /** [device] answered at [address] and calls itself [name]. */
    @Synchronized
    fun reached(device: PairedDevice, address: SyncAddress, name: String) {
        if (_paired.value !== device) return
        val now = (listOf(address) + addresses).distinct().take(MAX_ADDRESSES)
        if (now == addresses && name == _name.value) return
        addresses = now
        _name.value = name
        try {
            write(device, name, now)
        } catch (e: IOException) {
            // Only a shortcut for the next time.
        }
    }

    private val secret: ByteArray by lazy {
        val saved = try { secretFile.readBytes() } catch (e: IOException) { null }
        saved?.takeIf { it.size == 32 } ?: ByteArray(32).also {
            SecureRandom().nextBytes(it)
            try {
                replace(secretFile, it)
            } catch (e: IOException) {
                // Good until the app closes; other ids the next time only cost a look at the titles.
            }
        }
    }

    /** The entry id of the song at [uri]: always the same, and it says nothing about the path. */
    fun entryId(uri: String): String = SyncPairing.hmac(secret, uri.toByteArray(Charsets.UTF_8)).copyOf(16).toHex()

    private fun write(device: PairedDevice, name: String, addresses: List<SyncAddress>) {
        val json = JSONObject()
            .put("f", device.fingerprint.toHex())
            .put("own", device.own.toHex())
            .put("kind", device.kind)
            .put("name", name)
            .put("a", JSONArray(addresses.map { it.host + ":" + it.port }))
        replace(pairedFile, json.toString().toByteArray(Charsets.UTF_8))
    }

    /** All or nothing, also when the power goes. */
    private fun replace(file: File, bytes: ByteArray) {
        dir.mkdirs()
        val part = File(dir, file.name + ".part")
        FileOutputStream(part).use {
            it.write(bytes)
            it.fd.sync()
        }
        if (!part.renameTo(file)) throw IOException("Can't save ${file.name}")
    }

    private fun readAddresses(array: JSONArray?): List<SyncAddress> =
        (0 until (array?.length() ?: 0)).mapNotNull { index ->
            val text = array!!.optString(index)
            val port = text.substringAfterLast(':').toIntOrNull()?.takeIf { it in 1..65535 } ?: return@mapNotNull null
            SyncAddress(text.substringBeforeLast(':'), port).takeIf { isPrivateAddress(it.host) }
        }.take(MAX_ADDRESSES)

    companion object {
        private const val PAIRED = "paired.json"
        private const val MAX_ADDRESSES = 5

        /** Whether a device is paired, without making anything of Sync. */
        fun hasPaired(dir: File): Boolean = File(dir, PAIRED).exists()
    }
}
