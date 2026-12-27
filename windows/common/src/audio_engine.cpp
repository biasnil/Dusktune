#define MINIAUDIO_IMPLEMENTATION
#include "dusktune/audio_engine.hpp"
#include "dusktune/ffmpeg_audio.hpp"
#include "dusktune/karaoke.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include "dusktune/pause_skipper.hpp"

namespace dusktune {

static const double kEqBandFrequencies[AudioEngine::kEqBandCount] =
{
    31.0, 62.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0
};

#ifdef MA_HAS_WASAPI
// miniaudio restarts a device after a move even if the new one couldn't be opened, and then uses a null audio client.
static ma_result StartOpenedDevice(ma_device* device)
{
    return device->wasapi.pAudioClientPlayback ? ma_device_start__wasapi(device) : MA_DEVICE_NOT_INITIALIZED;
}

// miniaudio moves its device inside these two notifications, partly without a lock. Held around them
// so ensureOutputRunning() can't reopen the device meanwhile.
static std::mutex s_moveMutex;

static HRESULT STDMETHODCALLTYPE OnDeviceStateChangedLocked(ma_IMMNotificationClient* client, const WCHAR* id, DWORD state)
{
    const std::lock_guard<std::mutex> lock(s_moveMutex);
    return ma_IMMNotificationClient_OnDeviceStateChanged(client, id, state);
}

static HRESULT STDMETHODCALLTYPE OnDefaultDeviceChangedLocked(ma_IMMNotificationClient* client, ma_EDataFlow flow, ma_ERole role, const WCHAR* id)
{
    const std::lock_guard<std::mutex> lock(s_moveMutex);
    return ma_IMMNotificationClient_OnDefaultDeviceChanged(client, flow, role, id);
}
#endif

AudioEngine::~AudioEngine()
{
    for (int i = 0; i < 2; ++i)
    {
        if (m_slotLoaded[i])
        {
            uninitSlot(i);
        }
    }
    if (m_eqBandsInitialized)
    {
        for (int i = 0; i < kEqBandCount; ++i)
        {
            ma_peak_node_uninit(&m_eqBands[i], NULL);
        }
    }
    if (m_engineInitialized)
    {
        ma_engine_uninit(&m_engine);
    }
}

bool AudioEngine::init()
{
    ma_engine_config config = ma_engine_config_init();
    config.onProcess = &AudioEngine::OnProcess;
    config.pProcessUserData = this;
    config.notificationCallback = &AudioEngine::OnDeviceNotification;
#ifdef MA_HAS_WASAPI
    g_maNotificationCientVtbl.OnDeviceStateChanged = &OnDeviceStateChangedLocked;
    g_maNotificationCientVtbl.OnDefaultDeviceChanged = &OnDefaultDeviceChangedLocked;
#endif
    m_engineInitialized = (ma_engine_init(&config, &m_engine) == MA_SUCCESS);
    if (m_engineInitialized)
    {
        m_channels = ma_engine_get_channels(&m_engine);
        m_visualizer.setSampleRate(static_cast<int>(ma_engine_get_sample_rate(&m_engine)));
        initEqualizerChain();
        m_effects.configure(static_cast<int>(ma_engine_get_sample_rate(&m_engine)), static_cast<int>(m_channels));
        m_effectsReady.store(true, std::memory_order_release);
#ifdef MA_HAS_WASAPI
        if (ma_device* device = ma_engine_get_device(&m_engine); device->pContext->backend == ma_backend_wasapi)
        {
            device->pContext->callbacks.onDeviceStart = &StartOpenedDevice;
        }
#endif
    }
    return m_engineInitialized;
}

ma_result AudioEngine::initSlot(int slot, const QString& path, ma_data_source* preopened)
{
    if (!preopened && !IsStreamUrl(path) && m_isSpeech && m_isSpeech(path))
    {
        ma_data_source* inner = IsFfmpegAudioFile(path) ? OpenFfmpegAudio(path) : nullptr;
        if (!inner && IsFfmpegAudioFile(path))
        {
            return MA_INVALID_FILE;
        }
        ma_data_source* source = OpenPauseSkipper(path, inner, m_pauseSkipping);
        const ma_result result = source ? ma_sound_init_from_data_source(&m_engine, source, 0, NULL, &m_soundSlots[slot])
                                        : MA_INVALID_FILE;
        if (result != MA_SUCCESS)
        {
            ClosePauseSkipper(source);
            CloseFfmpegAudio(inner);
            return result;
        }
        m_slotPauses[slot] = source;
        m_slotSource[slot] = inner;
        return MA_SUCCESS;
    }
    if (preopened || IsFfmpegAudioFile(path) || IsStreamUrl(path))
    {
        // miniaudio can't decode AAC, OGG, Opus or internet radio.
        ma_data_source* source = preopened ? preopened : OpenFfmpegAudio(path);
        if (!source)
        {
            return MA_INVALID_FILE;
        }
        const ma_result result = ma_sound_init_from_data_source(&m_engine, source, 0, NULL, &m_soundSlots[slot]);
        if (result != MA_SUCCESS)
        {
            CloseFfmpegAudio(source);
            return result;
        }
        m_slotSource[slot] = source;
        return MA_SUCCESS;
    }
    // The wide-char API: the char* one goes through the legacy codepage and breaks non-ASCII file names.
    const std::wstring pathW = path.toStdWString();
    return ma_sound_init_from_file_w(&m_engine, pathW.c_str(), MA_SOUND_FLAG_STREAM, NULL, NULL, &m_soundSlots[slot]);
}

void AudioEngine::uninitSlot(int slot)
{
    ma_sound_uninit(&m_soundSlots[slot]); // stops reading from the source first
    ClosePauseSkipper(m_slotPauses[slot]);
    m_slotPauses[slot] = nullptr;
    CloseFfmpegAudio(m_slotSource[slot]);
    m_slotSource[slot] = nullptr;
    m_slotLoaded[slot] = false;
}

void AudioEngine::OnProcess(void* userData, float* framesOut, ma_uint64 frameCount)
{
    auto* self = static_cast<AudioEngine*>(userData);
    if (!self->m_effectsReady.load(std::memory_order_acquire))
    {
        return; // the device starts inside ma_engine_init, before configure()
    }
    self->healEqualizer(framesOut, static_cast<int>(frameCount));
    self->m_effects.process(framesOut, static_cast<int>(frameCount), static_cast<int>(self->m_channels));
    self->applyHold(framesOut, static_cast<int>(frameCount));
    self->m_visualizer.push(framesOut, frameCount, self->m_channels); // a no-op while it's off
}

// A NaN or infinity from a float file would stay in the bands' filters for good and silence every later song.
void AudioEngine::healEqualizer(const float* frames, int frameCount)
{
    const int channels = static_cast<int>(m_channels);
    bool finite = true;
    for (int i = qMax(0, frameCount - 1) * channels; i < frameCount * channels; ++i)
    {
        finite = finite && std::isfinite(frames[i]);
    }
    if (finite || !m_eqBandsInitialized)
    {
        return;
    }
    for (ma_peak_node& band : m_eqBands)
    {
        // ma_biquad_clear_cache() only clears the first channel.
        std::fill_n(band.peak.bq.pR1, channels, ma_biquad_coefficient{});
        std::fill_n(band.peak.bq.pR2, channels, ma_biquad_coefficient{});
    }
}

void AudioEngine::OnDeviceNotification(const ma_device_notification* notification)
{
    if (notification->type != ma_device_notification_type_rerouted)
    {
        return;
    }
    auto* engine = static_cast<ma_engine*>(notification->pDevice->pUserData);
    auto* self = static_cast<AudioEngine*>(engine->pProcessUserData);
    if (!self->outputRerouted)
    {
        return;
    }
    if (self->m_holdAfterReroute.load())
    {
        self->m_holdFrames.store(static_cast<int>(notification->pDevice->sampleRate / 2));
    }
    self->outputRerouted();
}

void AudioEngine::applyHold(float* frames, int frameCount)
{
    const int channels = static_cast<int>(m_channels);
    int hold = m_holdFrames.load();
    if (hold > 0)
    {
        std::fill(frames, frames + frameCount * channels, 0.0f);
        m_holdFrames.compare_exchange_strong(hold, qMax(0, hold - frameCount)); // unless it was just released
        m_fadeInAfterHold = true;
    }
    else if (m_fadeInAfterHold)
    {
        m_fadeInAfterHold = false;
        const int fade = qMin(frameCount, 256); // avoids a click
        for (int i = 0; i < fade; ++i)
        {
            for (int channel = 0; channel < channels; ++channel)
            {
                frames[i * channels + channel] *= static_cast<float>(i) / fade;
            }
        }
    }
}

bool AudioEngine::ensureOutputRunning()
{
#ifdef MA_HAS_WASAPI
    ma_device* device = m_engineInitialized ? ma_engine_get_device(&m_engine) : nullptr;
    if (!device || device->pContext->backend != ma_backend_wasapi || ma_device_is_started(device))
    {
        return true;
    }
    const std::unique_lock<std::mutex> lock(s_moveMutex, std::try_to_lock);
    if (!lock.owns_lock())
    {
        return false; // being moved right now
    }
    ma_mutex_lock(&device->startStopLock);
    const bool stopped = ma_device_get_state(device) == ma_device_state_stopped;
    if (stopped)
    {
        // A stream that failed by itself leaves this signalled; the next stop then wouldn't wait for the audio thread.
        ResetEvent(static_cast<HANDLE>(device->stopEvent));
    }
    ma_mutex_unlock(&device->startStopLock);
    if (!stopped)
    {
        return ma_device_is_started(device); // a move finished meanwhile, or it is just stopping
    }
    ma_mutex_lock(&device->wasapi.rerouteLock);
    const ma_result opened = ma_device_reroute__wasapi(device, ma_device_type_playback);
    if (opened == MA_SUCCESS)
    {
        device->wasapi.isDetachedPlayback = MA_FALSE; // or the old device's return would reopen it while it plays
    }
    ma_mutex_unlock(&device->wasapi.rerouteLock);
    return opened == MA_SUCCESS && ma_device_start(device) == MA_SUCCESS;
#else
    return true;
#endif
}

void AudioEngine::initEqualizerChain()
{
    ma_node_graph* graph = ma_engine_get_node_graph(&m_engine);
    ma_uint32 channels = ma_engine_get_channels(&m_engine);
    ma_uint32 sampleRate = ma_engine_get_sample_rate(&m_engine);

    for (int i = 0; i < kEqBandCount; ++i)
    {
        ma_peak_node_config config = ma_peak_node_config_init(channels, sampleRate, 0.0, 1.0, kEqBandFrequencies[i]);
        if (ma_peak_node_init(graph, &config, NULL, &m_eqBands[i]) != MA_SUCCESS)
        {
            // Not marked as initialized, so isEqualizerAvailable() reports it instead of using a half-built chain.
            for (int j = 0; j < i; ++j)
            {
                ma_peak_node_uninit(&m_eqBands[j], NULL);
            }
            return;
        }
    }

    // In series, and on to the engine's output. Sounds attached to the first band mix there as they would at the
    // endpoint, so crossfades work the same.
    for (int i = 0; i < kEqBandCount - 1; ++i)
    {
        ma_node_attach_output_bus(&m_eqBands[i], 0, &m_eqBands[i + 1], 0);
    }
    ma_node_attach_output_bus(&m_eqBands[kEqBandCount - 1], 0, ma_node_graph_get_endpoint(graph), 0);

    m_eqBandsInitialized = true;
}

bool AudioEngine::loadAndPlay(const QString& path, bool start, ma_data_source* preopened)
{
    if (!m_engineInitialized)
    {
        CloseFfmpegAudio(preopened);
        return false; // no audio device; init() already reported it
    }
    if (m_slotLoaded[m_activeSlot])
    {
        uninitSlot(m_activeSlot);
    }

    ma_result result = initSlot(m_activeSlot, path, preopened);
    m_effects.requestReset();

    if (result != MA_SUCCESS)
    {
        return false;
    }

    routeSoundThroughEqualizer(ActiveSound());

    m_slotLoaded[m_activeSlot] = true;
    if (start)
    {
        ma_sound_start(&ActiveSound());
    }
    return true;
}

bool AudioEngine::isLive() const
{
    return isLoaded() && IsFfmpegLive(m_slotSource[m_activeSlot]);
}

QString AudioEngine::streamTitle() const
{
    return isLoaded() ? FfmpegStreamTitle(m_slotSource[m_activeSlot]) : QString();
}

void AudioEngine::play()
{
    if (isLoaded())
    {
        ma_sound_start(&ActiveSound());
    }
    if (m_crossfading && m_slotLoaded[InactiveSlot()])
    {
        ma_sound_start(&m_soundSlots[InactiveSlot()]);
    }
}

void AudioEngine::pause()
{
    if (isLoaded())
    {
        ma_sound_stop(&ActiveSound());
    }
    // The incoming track is audible mid-fade too, and would go on alone with the fade frozen.
    if (m_crossfading && m_slotLoaded[InactiveSlot()])
    {
        ma_sound_stop(&m_soundSlots[InactiveSlot()]);
    }
}

void AudioEngine::stop()
{
    abortCrossfade();
    if (isLoaded())
    {
        ma_sound_stop(&ActiveSound());
        ma_sound_seek_to_pcm_frame(&ActiveSound(), 0);
    }
}

void AudioEngine::unload()
{
    abortCrossfade();
    if (m_slotLoaded[m_activeSlot])
    {
        uninitSlot(m_activeSlot);
    }
}

bool AudioEngine::isLoaded() const
{
    return m_slotLoaded[m_activeSlot];
}

bool AudioEngine::isAtEnd() const
{
    return isLoaded() && ma_sound_at_end(&ActiveSound());
}

bool AudioEngine::isPlaying() const
{
    return isLoaded() && ma_sound_is_playing(&ActiveSound());
}

float AudioEngine::cursorSeconds() const
{
    float cursor = 0.0f;
    if (isLoaded())
    {
        ma_sound_get_cursor_in_seconds(&ActiveSound(), &cursor);
    }
    return cursor;
}

float AudioEngine::lengthSeconds() const
{
    float length = 0.0f;
    if (isLoaded())
    {
        ma_sound_get_length_in_seconds(&ActiveSound(), &length);
    }
    return length;
}

void AudioEngine::setVolume(float linear)
{
    if (isLoaded())
    {
        ma_sound_set_volume(&ActiveSound(), linear);
    }
}

void AudioEngine::seekToSeconds(float seconds)
{
    if (isLoaded())
    {
        ma_sound_seek_to_second(&ActiveSound(), seconds);
        m_effects.requestReset();
    }
}

bool AudioEngine::startCrossfadeTo(const QString& nextPath, float startSeconds, float delaySeconds,
                                  float pitch, float initialVolume)
{
    if (!m_engineInitialized)
    {
        return false;
    }
    int inactive = InactiveSlot();
    if (m_slotLoaded[inactive])
    {
        uninitSlot(inactive);
    }

    if (initSlot(inactive, nextPath) != MA_SUCCESS)
    {
        return false;
    }

    ma_sound& sound = m_soundSlots[inactive];
    routeSoundThroughEqualizer(sound);

    m_slotLoaded[inactive] = true;
    if (startSeconds > 0.0f)
    {
        if (ma_data_source* pauses = m_slotPauses[inactive])
        {
            // Now, not when it starts: the skipper needs a moment to decode ahead.
            ma_uint32 sampleRate = 0;
            ma_data_source_get_data_format(pauses, NULL, NULL, &sampleRate, NULL, 0);
            ma_data_source_seek_to_pcm_frame(pauses, static_cast<ma_uint64>(startSeconds * sampleRate));
        }
        else
        {
            ma_sound_seek_to_second(&sound, startSeconds);
        }
    }
    m_incomingStartSeconds = startSeconds;
    ma_sound_set_pitch(&sound, pitch);
    ma_sound_set_volume(&sound, initialVolume);
    if (delaySeconds > 0.0f)
    {
        ma_sound_set_start_time_in_pcm_frames(&sound, engineFramesFromNow(delaySeconds));
    }
    ma_sound_start(&sound);
    m_crossfading = true;
    return true;
}

bool AudioEngine::isIncomingAudible() const
{
    int inactive = InactiveSlot();
    if (!m_crossfading || !m_slotLoaded[inactive])
    {
        return false;
    }
    float cursor = 0.0f;
    ma_sound_get_cursor_in_seconds(&m_soundSlots[inactive], &cursor);
    return cursor > m_incomingStartSeconds + 0.001f;
}

void AudioEngine::scheduleActiveStop(float delaySeconds)
{
    if (isLoaded())
    {
        ma_sound_set_stop_time_in_pcm_frames(&ActiveSound(), engineFramesFromNow(qMax(0.0f, delaySeconds)));
    }
}

void AudioEngine::clearActiveStop()
{
    if (isLoaded())
    {
        ma_sound_set_stop_time_in_pcm_frames(&ActiveSound(), ~static_cast<ma_uint64>(0));
    }
}

float AudioEngine::activePitch() const
{
    return isLoaded() ? ma_sound_get_pitch(&ActiveSound()) : 1.0f;
}

void AudioEngine::setActivePitch(float pitch)
{
    if (isLoaded())
    {
        ma_sound_set_pitch(&ActiveSound(), pitch);
    }
}

ma_uint64 AudioEngine::engineFramesFromNow(float seconds) const
{
    const ma_uint64 now = ma_engine_get_time_in_pcm_frames(&m_engine);
    return now + static_cast<ma_uint64>(seconds * ma_engine_get_sample_rate(&m_engine));
}

void AudioEngine::updateCrossfadeVolumes(float activeVolume, float nextVolume)
{
    if (!m_crossfading)
    {
        return;
    }
    ma_sound_set_volume(&ActiveSound(), activeVolume);
    ma_sound_set_volume(&m_soundSlots[InactiveSlot()], nextVolume);
}

void AudioEngine::finalizeCrossfade()
{
    uninitSlot(m_activeSlot);
    m_activeSlot = InactiveSlot();
    m_crossfading = false;
    m_effects.karaoke().songChanged();
}

void AudioEngine::abortCrossfade()
{
    if (!m_crossfading)
    {
        return;
    }
    int inactive = InactiveSlot();
    if (m_slotLoaded[inactive])
    {
        uninitSlot(inactive);
    }
    m_crossfading = false;
    // A gapless hand-off had scheduled the active sound to stop early; without it, it must play to its end.
    clearActiveStop();
}

void AudioEngine::routeSoundThroughEqualizer(ma_sound& sound)
{
    if (m_eqBandsInitialized && m_eqEnabled)
    {
        ma_node_attach_output_bus(&sound, 0, &m_eqBands[0], 0);
    }
    else
    {
        // Bypasses the EQ. New sounds are attached here by default, so this matters for one that was in the EQ chain.
        ma_node_attach_output_bus(&sound, 0, ma_node_graph_get_endpoint(ma_engine_get_node_graph(&m_engine)), 0);
    }
}

void AudioEngine::setPauseSkipping(bool on)
{
    m_pauseSkipping = on;
    for (ma_data_source* pauses : m_slotPauses)
    {
        SetPauseSkipping(pauses, on);
    }
}

bool AudioEngine::isSkippingPauses() const
{
    return isLoaded() && IsPauseSkipping(m_slotPauses[m_activeSlot]);
}

std::optional<float> AudioEngine::secondsToEnd() const
{
    // After a seek the audio thread hasn't made yet, what's known is still about the old position.
    if (!isSkippingPauses() || ma_atomic_load_64(const_cast<ma_uint64*>(&m_soundSlots[m_activeSlot].seekTarget)) != MA_SEEK_TARGET_NONE)
    {
        return std::nullopt;
    }
    const std::optional<double> left = PauseSkipperSecondsLeft(m_slotPauses[m_activeSlot]);
    return left ? std::optional<float>(static_cast<float>(*left)) : std::nullopt;
}

void AudioEngine::setEqualizerEnabled(bool enabled)
{
    if (!m_eqBandsInitialized || m_eqEnabled == enabled)
    {
        return;
    }
    m_eqEnabled = enabled;

    // Re-route loaded sounds now, so the switch acts on the track that's playing.
    for (int i = 0; i < 2; ++i)
    {
        if (m_slotLoaded[i])
        {
            routeSoundThroughEqualizer(m_soundSlots[i]);
        }
    }
}

float AudioEngine::equalizerBandFrequency(int bandIndex)
{
    if (bandIndex < 0 || bandIndex >= kEqBandCount)
    {
        return 0.0f;
    }
    return static_cast<float>(kEqBandFrequencies[bandIndex]);
}

float AudioEngine::equalizerBandGain(int bandIndex) const
{
    if (bandIndex < 0 || bandIndex >= kEqBandCount)
    {
        return 0.0f;
    }
    return m_eqBandGainsDb[bandIndex];
}

void AudioEngine::setEqualizerBandGain(int bandIndex, float gainDb)
{
    if (!m_eqBandsInitialized || bandIndex < 0 || bandIndex >= kEqBandCount)
    {
        return;
    }
    m_eqBandGainsDb[bandIndex] = gainDb;

    ma_uint32 channels = ma_engine_get_channels(&m_engine);
    ma_uint32 sampleRate = ma_engine_get_sample_rate(&m_engine);

    // ma_peak_node_reinit() takes the filter's config, not the ma_peak_node_config that ma_peak_node_init() takes.
    ma_peak_config filterConfig = ma_peak2_config_init(ma_format_f32, channels, sampleRate, gainDb, 1.0, kEqBandFrequencies[bandIndex]);
    ma_peak_node_reinit(&filterConfig, &m_eqBands[bandIndex]);
}

}