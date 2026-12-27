package com.biasnil.audioforge.playback

import android.content.Context
import android.media.AudioManager
import androidx.annotation.OptIn
import androidx.media3.common.util.UnstableApi
import com.biasnil.audioforge.audio.AudioEffectsProcessor
import com.biasnil.audioforge.audio.ChannelSettings
import com.biasnil.audioforge.audio.CorrectionSettings
import com.biasnil.audioforge.audio.EqualizerSettings
import com.biasnil.audioforge.audio.KaraokeSettings
import com.biasnil.audioforge.audio.SpatialParams
import com.biasnil.audioforge.audio.SpatialSettings
import com.biasnil.audioforge.audio.ToneParams
import com.biasnil.audioforge.audio.ToneSettings
import com.biasnil.audioforge.data.AppSettings

@OptIn(UnstableApi::class)
internal class SharedEffects(context: Context) {
    private val equalizer = EqualizerSettings()
    private val spatial = SpatialSettings()
    private val correction = CorrectionSettings()
    private val tone = ToneSettings()
    private val karaoke = KaraokeSettings()
    private val channels = ChannelSettings()
    private val audioManager = context.getSystemService(AudioManager::class.java)
    /** The phone's media volume (0..1) the loudness was last set for. */
    private var loudnessVolume = -1f

    fun newProcessor() = AudioEffectsProcessor(equalizer, spatial, correction, tone, karaoke, channels)

    fun updateCorrectionAndChannels(settings: AppSettings) {
        correction.update(settings.headphoneCorrection)
        karaoke.update(settings.karaokeVocalRemovalPercent / 100f)
        channels.update(settings.monoAudio, settings.balancePercent / 100f)
    }

    fun updateEqualizerAndSpace(settings: AppSettings) {
        equalizer.update(settings.eqEnabled, settings.eqBandGainsDb)
        spatial.update(
            SpatialParams(
                surround = settings.surroundPreset,
                surroundAmount = settings.surroundAmountPercent / 100f,
                width = settings.stereoWidthPercent / 100f,
                reverb = settings.reverbPreset,
                reverbMix = settings.reverbMixPercent / 100f,
            )
        )
    }

    fun updateTone(settings: AppSettings, force: Boolean = false) {
        val volume = if (settings.loudnessEnabled) mediaVolume() else 1f
        if (!force && volume == loudnessVolume && tone.params.bassBoostDb == settings.bassBoostDb) return
        loudnessVolume = volume
        tone.update(
            ToneParams(
                bassBoostDb = settings.bassBoostDb,
                loudness = if (settings.loudnessEnabled) ToneParams.loudnessAt(volume) else 0f,
            )
        )
    }

    private fun mediaVolume(): Float {
        val max = audioManager.getStreamMaxVolume(AudioManager.STREAM_MUSIC).coerceAtLeast(1)
        return audioManager.getStreamVolume(AudioManager.STREAM_MUSIC).toFloat() / max
    }
}
