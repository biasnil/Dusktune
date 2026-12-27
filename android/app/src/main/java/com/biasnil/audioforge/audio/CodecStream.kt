package com.biasnil.audioforge.audio

import android.media.AudioFormat
import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import java.nio.ByteBuffer
import java.nio.ByteOrder

internal fun MediaExtractor.selectAudioTrack(): MediaFormat? {
    val track = (0 until trackCount).firstOrNull {
        getTrackFormat(it).getString(MediaFormat.KEY_MIME)?.startsWith("audio/") == true
    } ?: return null
    selectTrack(track)
    return getTrackFormat(track)
}

internal val MediaFormat.durationUs: Long
    get() = if (containsKey(MediaFormat.KEY_DURATION)) getLong(MediaFormat.KEY_DURATION) else 0L

internal class CodecStream(
    private val extractor: MediaExtractor,
    private val codec: MediaCodec,
    inputFormat: MediaFormat,
) {
    var sampleRate = inputFormat.getInteger(MediaFormat.KEY_SAMPLE_RATE)
        private set
    var channels = inputFormat.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
        private set
    var floatPcm = false
        private set
    var finished = false
        private set

    private val info = MediaCodec.BufferInfo()
    private var inputDone = false

    fun step(onPcm: (ByteBuffer, Long) -> Unit) {
        if (!inputDone) queueInput()
        val index = codec.dequeueOutputBuffer(info, TIMEOUT_US)
        when {
            index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> readOutputFormat()
            index >= 0 -> {
                if (info.size > 0) onPcm(outputBuffer(index), info.presentationTimeUs)
                codec.releaseOutputBuffer(index, false)
                if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) finished = true
            }
        }
    }

    private fun queueInput() {
        val index = codec.dequeueInputBuffer(TIMEOUT_US)
        if (index < 0) return
        val read = extractor.readSampleData(codec.getInputBuffer(index)!!, 0)
        if (read < 0) {
            codec.queueInputBuffer(index, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
            inputDone = true
        } else {
            codec.queueInputBuffer(index, 0, read, extractor.sampleTime, 0)
            extractor.advance()
        }
    }

    private fun readOutputFormat() {
        val format = codec.outputFormat
        sampleRate = format.getInteger(MediaFormat.KEY_SAMPLE_RATE)
        channels = format.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
        floatPcm = format.containsKey(MediaFormat.KEY_PCM_ENCODING) &&
            format.getInteger(MediaFormat.KEY_PCM_ENCODING) == AudioFormat.ENCODING_PCM_FLOAT
    }

    private fun outputBuffer(index: Int): ByteBuffer {
        val buffer = codec.getOutputBuffer(index)!!.order(ByteOrder.nativeOrder())
        buffer.position(info.offset)
        buffer.limit(info.offset + info.size)
        return buffer
    }

    private companion object {
        const val TIMEOUT_US = 10_000L
    }
}
