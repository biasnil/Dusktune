package com.biasnil.audioforge.playback

import androidx.annotation.OptIn
import androidx.media3.common.C
import androidx.media3.common.MediaItem
import androidx.media3.common.MediaMetadata
import androidx.media3.common.Metadata
import androidx.media3.common.MimeTypes
import androidx.media3.common.Tracks
import androidx.media3.common.util.UnstableApi
import androidx.media3.extractor.metadata.id3.InternalFrame
import androidx.media3.extractor.metadata.id3.TextInformationFrame
import androidx.media3.extractor.metadata.vorbis.VorbisComment
import com.biasnil.audioforge.audio.parseReplayGainDb
import com.biasnil.audioforge.data.Track

/**
 * The track's ReplayGain from its tags, as ExoPlayer read them: ID3 TXXX
 * (MP3), Vorbis comments (FLAC, OGG, Opus) or iTunes freeform atoms (M4A).
 */
@OptIn(UnstableApi::class)
internal fun readReplayGainDb(tracks: Tracks): Float? {
    for (group in tracks.groups) {
        if (group.type != C.TRACK_TYPE_AUDIO) continue
        for (i in 0 until group.length) {
            val metadata: Metadata = group.getTrackFormat(i).metadata ?: continue
            for (j in 0 until metadata.length()) {
                val value = when (val entry = metadata.get(j)) {
                    is TextInformationFrame ->
                        if (entry.id == "TXXX" && entry.description.equals(REPLAYGAIN_TRACK_GAIN, ignoreCase = true)) {
                            entry.values.firstOrNull()
                        } else null
                    is VorbisComment ->
                        if (entry.key.equals(REPLAYGAIN_TRACK_GAIN, ignoreCase = true)) entry.value else null
                    is InternalFrame ->
                        if (entry.description.equals(REPLAYGAIN_TRACK_GAIN, ignoreCase = true)) entry.text else null
                    else -> null
                }
                parseReplayGainDb(value)?.let { return it }
            }
        }
    }
    return null
}

private const val REPLAYGAIN_TRACK_GAIN = "REPLAYGAIN_TRACK_GAIN"

/**
 * Title/artist/album from the library; ExoPlayer adds the file's embedded
 * artwork itself, which the notification and lock screen pick up.
 */
internal fun Track.toMediaItem(): MediaItem =
    MediaItem.Builder()
        .setMediaId(uri)
        .setUri(uri)
        .apply { if (station?.hls == true) setMimeType(MimeTypes.APPLICATION_M3U8) }
        .setMediaMetadata(
            MediaMetadata.Builder()
                .setTitle(title)
                .setArtist(artist.ifEmpty { null })
                .setAlbumTitle(album.ifEmpty { null })
                .build()
        )
        .build()
