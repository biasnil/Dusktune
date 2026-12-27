package com.biasnil.audioforge.playback

import android.content.Context
import androidx.annotation.OptIn
import androidx.media3.common.AudioAttributes
import androidx.media3.common.C
import androidx.media3.common.audio.AudioProcessor
import androidx.media3.common.audio.SonicAudioProcessor
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.DefaultRenderersFactory
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.audio.AudioSink
import androidx.media3.exoplayer.audio.DefaultAudioSink
import androidx.media3.exoplayer.audio.SilenceSkippingAudioProcessor
import com.biasnil.audioforge.audio.AudioEffectsProcessor
import com.biasnil.audioforge.data.AppSettings
import com.biasnil.audioforge.data.SurroundPreset

/**
 * Music playback, for audio focus and routing. Android's own spatial audio
 * may process it unless it's switched off -- or our 3D Surround is on, so
 * the two never stack.
 */
internal fun audioAttributesFor(settings: AppSettings): AudioAttributes = AudioAttributes.Builder()
    .setUsage(C.USAGE_MEDIA)
    .setContentType(C.AUDIO_CONTENT_TYPE_MUSIC)
    .setSpatializationBehavior(
        if (settings.androidSpatialAudio && settings.surroundPreset == SurroundPreset.Off) {
            C.SPATIALIZATION_BEHAVIOR_AUTO
        } else {
            C.SPATIALIZATION_BEHAVIOR_NEVER
        }
    )
    .build()

/** 16-bit level below which a sample counts as silent for skip silence (about -42 dBFS). */
private const val SILENCE_THRESHOLD_LEVEL: Short = 256

/** An ExoPlayer whose audio goes through [effects] before reaching the speaker. */
@OptIn(UnstableApi::class)
internal fun buildPlayer(context: Context, effects: AudioEffectsProcessor, audioAttributes: AudioAttributes): ExoPlayer {
    val renderersFactory = object : DefaultRenderersFactory(context) {
        override fun buildAudioSink(
            context: Context,
            enableFloatOutput: Boolean,
            enableAudioTrackPlaybackParams: Boolean,
        ): AudioSink =
            DefaultAudioSink.Builder(context)
                .setAudioProcessorChain(
                    DefaultAudioSink.DefaultAudioProcessorChain(
                        arrayOf<AudioProcessor>(effects),
                        // Quieter than the default (-30 dBFS) counts as silence only below
                        // -42 dBFS, so a song's soft fade-out isn't skipped as silence.
                        SilenceSkippingAudioProcessor(
                            SilenceSkippingAudioProcessor.DEFAULT_MINIMUM_SILENCE_DURATION_US,
                            SilenceSkippingAudioProcessor.DEFAULT_SILENCE_RETENTION_RATIO,
                            SilenceSkippingAudioProcessor.DEFAULT_MAX_SILENCE_TO_KEEP_DURATION_US,
                            SilenceSkippingAudioProcessor.DEFAULT_MIN_VOLUME_TO_KEEP_PERCENTAGE,
                            SILENCE_THRESHOLD_LEVEL,
                        ),
                        SonicAudioProcessor(),
                    )
                )
                .build()
    }
    return ExoPlayer.Builder(context, renderersFactory)
        .setAudioAttributes(audioAttributes, /* handleAudioFocus = */ false) // turned on for whichever player is active
        .setHandleAudioBecomingNoisy(true) // pause when headphones are unplugged
        .setWakeMode(C.WAKE_MODE_LOCAL) // keep playing with the screen off
        .build()
}
