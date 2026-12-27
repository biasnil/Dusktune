package com.biasnil.audioforge.audio

import android.content.Context
import android.net.Uri
import android.util.Log
import com.biasnil.audioforge.data.SongAnalysis
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive

/**
 * Finds a song's tempo (BPM and beat grid), key, silence at the start/end
 * and where its ending fades out -- on the phone, no network. Decodes with
 * Android's own codecs, then runs [AnalysisMath] (a port of the iOS app's
 * AudioAnalyzer).
 */
object AudioAnalyzer {
    private const val TAG = "AudioAnalyzer"

    suspend fun analyze(context: Context, uri: Uri): SongAnalysis? {
        val decoded = try {
            // At most AnalysisMath.MAX_ANALYZED_SECONDS from the start, no low-pass (a box filter is enough for beats and notes).
            AudioDecoder.decodeMono(
                context, uri,
                sampleRate = AnalysisMath.SAMPLE_RATE,
                startMs = 0,
                maxMs = AnalysisMath.MAX_ANALYZED_SECONDS * 1000L,
                lowPass = false,
            )
        } catch (e: Exception) {
            if (e is CancellationException) throw e
            Log.w(TAG, "Couldn't decode $uri", e)
            null
        } ?: return null
        currentCoroutineContext().ensureActive()
        return AnalysisMath.analyze(decoded.samples, decoded.durationMs, decoded.complete)
    }
}
