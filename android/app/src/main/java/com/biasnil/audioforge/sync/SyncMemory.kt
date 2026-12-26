package com.biasnil.audioforge.sync

import com.biasnil.audioforge.data.writeAtomically
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.util.concurrent.atomic.AtomicBoolean

/**
 * What Sync remembers about a device, by its fingerprint: which song there
 * is a copy of which song here, whatever the tags say, and "Don't ask again".
 */
class SyncMemory(private val file: File, private val scope: CoroutineScope) {
    private class Device(val pairs: LinkedHashSet<Pair<String, String>> = LinkedHashSet(), val never: LinkedHashSet<String> = LinkedHashSet())

    private val lock = Mutex()
    private val writeLock = Mutex()
    private val writeWaits = AtomicBoolean()
    private var devices: HashMap<String, Device>? = null

    /** (own entry, theirs). */
    suspend fun pairs(device: String): Set<Pair<String, String>> = lock.withLock { load()[device]?.pairs?.toSet().orEmpty() }

    suspend fun never(device: String): Set<String> = lock.withLock { load()[device]?.never?.toSet().orEmpty() }

    suspend fun addPairs(device: String, pairs: Collection<Pair<String, String>>) = change(device) { known ->
        // A limit only against a device that never stops sending.
        known.pairs.size < MAX && known.pairs.addAll(pairs)
    }

    suspend fun addNever(device: String, entries: Collection<String>) = change(device) { it.never.size < MAX && it.never.addAll(entries) }

    private suspend fun change(device: String, add: (Device) -> Boolean) {
        val changed = lock.withLock { add(load().getOrPut(device) { Device() }) }
        // Written beside the caller, which may be holding up the connection, and once for a burst of songs.
        if (changed && writeWaits.compareAndSet(false, true)) scope.launch(Dispatchers.IO) {
            delay(WRITE_DELAY_MS)
            writeWaits.set(false)
            writeLock.withLock { write() }
        }
    }

    private suspend fun load(): HashMap<String, Device> = devices ?: withContext(Dispatchers.IO) { read() }.also { devices = it }

    private fun read(): HashMap<String, Device> {
        val result = HashMap<String, Device>()
        if (!file.exists()) return result
        try {
            val root = JSONObject(file.readText())
            for (key in root.keys()) {
                val saved = root.optJSONObject(key) ?: continue
                val device = Device()
                saved.optJSONArray("pairs")?.let { all ->
                    for (i in 0 until all.length()) all.optJSONArray(i)?.let { device.pairs += it.optString(0) to it.optString(1) }
                }
                saved.optJSONArray("never")?.let { all -> for (i in 0 until all.length()) device.never += all.optString(i) }
                result[key] = device
            }
        } catch (e: IOException) {
            // Starts empty: the same files are still found by their size.
        } catch (e: JSONException) {
        }
        return result
    }

    private suspend fun write() {
        val root = lock.withLock {
            JSONObject().also { root ->
                for ((key, device) in load()) root.put(
                    key,
                    JSONObject()
                        .put("pairs", JSONArray().also { all -> device.pairs.forEach { all.put(JSONArray().put(it.first).put(it.second)) } })
                        .put("never", JSONArray(device.never)),
                )
            }
        }
        try {
            file.parentFile?.mkdirs()
            writeAtomically(file, root.toString())
        } catch (e: IOException) {
            // Still remembered until the app closes, and tried again with the next change.
        }
    }

    private companion object {
        const val MAX = 300_000
        const val WRITE_DELAY_MS = 500L
    }
}
