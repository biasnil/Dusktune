package com.biasnil.audioforge.data

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.net.ConnectivityManager
import android.net.Network
import android.os.SystemClock
import android.util.LruCache
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withContext
import java.io.IOException
import java.util.concurrent.ConcurrentHashMap

/**
 * Show artwork from the web (podcast search and feeds, charts, playlist
 * thumbnails), scaled down and kept in memory. The app has no image
 * library; this is all it needs. A few load at a time, so scrolling fast
 * through a long list doesn't start hundreds of downloads: a row scrolled
 * away cancels its load (the caller's coroutine) before it even starts.
 */
object RemoteImages {
    private val cache = object : LruCache<String, Bitmap>(CACHE_KB) {
        override fun sizeOf(key: String, value: Bitmap): Int = value.byteCount / 1024
    }
    /** URLs that failed, and when to try them again, so a list doesn't retry them on every scroll (for a while). */
    private val failed = ConcurrentHashMap<String, Long>()
    private val downloads = Semaphore(MAX_PARALLEL)

    private val _retries = MutableStateFlow(0)
    /** Goes up when failed pictures may be tried again; the ones on screen then load themselves. */
    val retries: StateFlow<Int> = _retries.asStateFlow()

    /** The connection is back, or the user asked again: failed pictures needn't wait. */
    fun retryFailed() {
        if (failed.isEmpty()) return
        failed.clear()
        _retries.update { it + 1 }
    }

    /** Tries failed pictures again whenever the phone gets a connection. Call once, at startup. */
    fun watchConnection(context: Context) {
        context.getSystemService(ConnectivityManager::class.java)
            .registerDefaultNetworkCallback(object : ConnectivityManager.NetworkCallback() {
                override fun onAvailable(network: Network) = retryFailed()
            })
    }

    fun cached(url: String, sizePx: Int): Bitmap? = cache.get("$url@$sizePx")

    suspend fun load(url: String, sizePx: Int): Bitmap? {
        val key = "$url@$sizePx"
        cache.get(key)?.let { return it }
        failed[url]?.let { retryAt ->
            if (SystemClock.elapsedRealtime() < retryAt) return null
            failed.remove(url)
        }
        val result = downloads.withPermit {
            cache.get(key)?.let { return@withPermit Result.success(it) } // loaded by another row meanwhile
            withContext(Dispatchers.IO) {
                runCatching {
                    val bytes = PodcastRepository.get(url, timeoutMs = TIMEOUT_MS) { it.readBytes() }
                    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                    BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
                    var sample = 1
                    while (bounds.outWidth / (sample * 2) >= sizePx && bounds.outHeight / (sample * 2) >= sizePx) sample *= 2
                    BitmapFactory.decodeByteArray(bytes, 0, bytes.size, BitmapFactory.Options().apply { inSampleSize = sample })
                }
            }
        }
        val bitmap = result.getOrNull()
        if (bitmap != null) cache.put(key, bitmap)
        else failed[url] = SystemClock.elapsedRealtime() + retryImageAfterMs(result.exceptionOrNull())
        return bitmap
    }

    private const val CACHE_KB = 16 * 1024
    private const val MAX_PARALLEL = 4
    private const val TIMEOUT_MS = 10_000
}

/** How long a picture that failed with [error] (null = it isn't a picture) is left alone: briefly if there was no connection. */
fun retryImageAfterMs(error: Throwable?): Long {
    val answered = error !is IOException || error.message.orEmpty().startsWith("HTTP ")
    return if (answered) 10 * 60_000L else 5_000L
}
