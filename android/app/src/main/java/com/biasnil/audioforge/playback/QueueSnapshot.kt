package com.biasnil.audioforge.playback

import com.biasnil.audioforge.data.Track

/** The queue as the Up next screen shows it. */
data class QueueSnapshot(
    /** Oldest first, not counting [current]. */
    val played: List<QueueEntry<Track>> = emptyList(),
    val current: QueueEntry<Track>? = null,
    /** In play order. In Random shuffle, only the songs added with Play next / Add to queue. */
    val upcoming: List<QueueEntry<Track>> = emptyList(),
    /** More songs follow [upcoming]: random picks, or Repeat All starting over. */
    val continuesAfter: Boolean = false,
    /** How many of [upcoming], from the start, were added with Play next / Add to queue ("Playing Next"). */
    val queuedCount: Int = 0,
    /** Where playback was started from ("Songs", an album's name...), for "Next From ...". */
    val contextName: String? = null,
)

internal fun PlaybackQueue<Track>.snapshot(contextName: String?) = QueueSnapshot(
    played = played(),
    current = currentEntry,
    upcoming = upcoming(),
    continuesAfter = continuesAfterUpcoming(),
    queuedCount = queuedCount(),
    contextName = contextName,
)
