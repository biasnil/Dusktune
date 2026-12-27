package com.biasnil.audioforge.playback

import com.biasnil.audioforge.data.SongAnalysis
import kotlin.math.abs
import kotlin.math.ceil

internal class BeatMatch(val rateFactor: Float, val startMs: Long, val waitMs: Long)

/** A beat-matched start is at least this far ahead, so the next song's player is ready. */
private const val BEAT_START_LEAD_MS = 600.0

/**
 * Beat-matched crossfade: [incoming]'s tempo is adjusted to [outgoing]'s (if
 * they're within 8%, counting half/double time) and it starts on its first
 * beat after [incomingBeginMs], on a beat of the outgoing song, which is at
 * [positionMs] and plays at [rate]. null when either song's beat isn't
 * reliable. ExoPlayer can't start on an exact sample the way iOS schedules
 * it, so the start is timed by the caller (within a few ms).
 */
internal fun beatMatch(
    outgoing: SongAnalysis,
    positionMs: Long,
    rate: Float,
    incoming: SongAnalysis,
    incomingBeginMs: Long,
): BeatMatch? {
    if (!outgoing.isBeatReliable || !incoming.isBeatReliable) return null
    val outBpm = outgoing.bpm ?: return null
    val inBpm = incoming.bpm ?: return null
    val outPeriod = outgoing.beatPeriodMs ?: return null
    val inPeriod = incoming.beatPeriodMs ?: return null
    val ratio = listOf(outBpm / inBpm, outBpm * 2 / inBpm, outBpm / (inBpm * 2)).minBy { abs(it - 1) }
    if (abs(ratio - 1) > 0.08) return null

    val now = positionMs.toDouble()
    var beatTime = outgoing.firstBeatMs + ceil((now - outgoing.firstBeatMs) / outPeriod) * outPeriod
    while (beatTime - now < BEAT_START_LEAD_MS) beatTime += outPeriod
    val waitMs = ((beatTime - now) / rate).toLong()
    val skippedBeats = maxOf(0.0, ceil((incomingBeginMs - incoming.firstBeatMs) / inPeriod))
    val startMs = maxOf(0.0, incoming.firstBeatMs + skippedBeats * inPeriod).toLong()
    return BeatMatch(ratio.toFloat(), startMs, waitMs)
}
