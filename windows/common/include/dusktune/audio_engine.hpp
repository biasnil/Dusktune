#pragma once

#include <QString>
#include <functional>
#include <optional>
#include "miniaudio.h"
#include "dusktune/audio_effects.hpp"
#include "dusktune/visualizer_tap.hpp"

#include <atomic>
#include <functional>

namespace dusktune {

// Wrapper over miniaudio with two sound slots, so a crossfade can play the outgoing and incoming track at once.
// Everything else acts on the active slot. No Qt widgets here.
class AudioEngine
{
public:
    AudioEngine() = default;
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // False if there is no usable audio device: report it, or playback silently does nothing.
    bool init();

    // Hard cut from whatever was playing. False if the file couldn't be opened. For an http(s) stream, open it first
    // with OpenFfmpegAudio() off the UI thread and pass it as `preopened`; the engine then owns it, even on failure.
    bool loadAndPlay(const QString& path, bool start = true, ma_data_source* preopened = nullptr);

    // Both act on both slots during a crossfade, so pausing doesn't leave the incoming track playing.
    void play();
    void pause();
    void stop(); // also aborts a crossfade and seeks to 0

    // Aborts any crossfade and closes the active file, so its tags can be rewritten.
    void unload();

    bool isLoaded() const;
    bool isAtEnd() const;
    bool isPlaying() const; // false if loaded but paused, or nothing loaded
    bool isLive() const;    // an internet radio stream: no length, no seeking
    QString streamTitle() const; // a live stream's current song ("Artist - Title"), if it sends one
    float cursorSeconds() const;
    float lengthSeconds() const;

    void setVolume(float linear); // 0..1 is the normal range; above 1 is a boost
    void seekToSeconds(float seconds);

    // Crossfade. The caller decides when to start one and computes both volumes each tick,
    // so ReplayGain and user volume stay out of this class.

    bool isCrossfading() const { return m_crossfading; }

    // Starts `nextPath` in the inactive slot, `delaySeconds` from now, sample-accurately (gapless and beat-matched
    // hand-offs rely on it). `pitch` is the speed and shifts the pitch too. False if the file couldn't be opened.
    bool startCrossfadeTo(const QString& nextPath, float startSeconds = 0.0f, float delaySeconds = 0.0f,
                          float pitch = 1.0f, float initialVolume = 0.0f);

    // False until a delayed start has been reached.
    bool isIncomingAudible() const;

    // Stops the active sound `delaySeconds` from now, sample-accurately, for trimmed endings and gapless hand-offs.
    void scheduleActiveStop(float delaySeconds);
    void clearActiveStop();

    // Speed of the active sound (1 = normal). The incoming sound keeps its speed when it becomes active.
    float activePitch() const;
    void setActivePitch(float pitch);

    void updateCrossfadeVolumes(float activeVolume, float nextVolume);

    // Makes the incoming sound the active one. Call it once the fade is complete.
    void finalizeCrossfade();

    // Discards the incoming sound and leaves the active one alone. No-op when not crossfading.
    void abortCrossfade();

    // Equalizer: 10 peaking bands an octave apart, 31 Hz to 16 kHz. Both slots go through it, so crossfades keep the EQ.
    // Disable its controls when isEqualizerAvailable() is false: nothing else here works then.
    static constexpr int kEqBandCount = 10;

    bool isEqualizerAvailable() const { return m_eqBandsInitialized; }
    bool isEqualizerEnabled() const { return m_eqEnabled; }
    void setEqualizerEnabled(bool enabled);

    static float equalizerBandFrequency(int bandIndex);
    float equalizerBandGain(int bandIndex) const;
    void setEqualizerBandGain(int bandIndex, float gainDb); // heard at once

    // Skip silence in speech. Files `isSpeech` accepts always play through a PauseSkipper,
    // so switching it acts on what's playing.
    void setSpeechCheck(std::function<bool(const QString& path)> isSpeech) { m_isSpeech = std::move(isSpeech); }
    void setPauseSkipping(bool on);
    bool isSkippingPauses() const; // the active sound is speech and its pauses are being skipped
    // The sound left with pauses skipped, which can be less than length - cursor.
    // Empty when not skipping, or until about a second before the end.
    std::optional<float> secondsToEnd() const;

    // What the engine outputs, after EQ, crossfade and volume. Off until a visualizer is on screen.
    VisualizerTap& visualizer() { return m_visualizer; }

    // Applied to the mixed output just before the sound card.
    EffectsChain& effects() { return m_effects; }

    // Called on a Windows thread after the output moved to another default device, before that one plays.
    // Set it before init().
    std::function<void()> outputRerouted;

    // While on, a new device stays silent until releaseOutput(), half a second at most,
    // so its own EQ is in place before anything is heard.
    void setHoldAfterReroute(bool hold) { m_holdAfterReroute.store(hold); }
    void releaseOutput() { m_holdFrames.store(0); }

    // Restarts the output on the default device if routing left it stopped, as when a stream fails before
    // Windows says its device is gone. False if that didn't work yet.
    bool ensureOutputRunning();

private:
    static void OnProcess(void* userData, float* framesOut, ma_uint64 frameCount); // audio thread
    static void OnDeviceNotification(const ma_device_notification* notification);
    void healEqualizer(const float* frames, int frameCount); // audio thread
    void applyHold(float* frames, int frameCount); // audio thread
    ma_sound& ActiveSound() { return m_soundSlots[m_activeSlot]; }
    const ma_sound& ActiveSound() const { return m_soundSlots[m_activeSlot]; }
    int InactiveSlot() const { return 1 - m_activeSlot; }

    // Loads through FFmpeg what miniaudio can't decode; uninitSlot releases the sound and that source.
    ma_result initSlot(int slot, const QString& path, ma_data_source* preopened = nullptr);
    void uninitSlot(int slot);

    void initEqualizerChain();
    void routeSoundThroughEqualizer(ma_sound& sound); // to the EQ chain or straight to the endpoint, per m_eqEnabled
    ma_uint64 engineFramesFromNow(float seconds) const; // absolute engine time

    ma_engine m_engine{};
    ma_sound m_soundSlots[2]{};
    bool m_slotLoaded[2] = {false, false};
    ma_data_source* m_slotSource[2] = {nullptr, nullptr}; // an FFmpeg source the slot's sound plays, if any
    ma_data_source* m_slotPauses[2] = {nullptr, nullptr}; // the slot's PauseSkipper, if it plays speech
    std::function<bool(const QString&)> m_isSpeech;
    bool m_pauseSkipping = false;
    int m_activeSlot = 0;
    bool m_crossfading = false;
    float m_incomingStartSeconds = 0.0f;
    bool m_engineInitialized = false;

    ma_peak_node m_eqBands[kEqBandCount]{};
    bool m_eqBandsInitialized = false;
    bool m_eqEnabled = false;
    float m_eqBandGainsDb[kEqBandCount] = {0.0f};

    VisualizerTap m_visualizer;
    EffectsChain m_effects;
    std::atomic<bool> m_effectsReady{false};
    ma_uint32 m_channels = 2;

    std::atomic<bool> m_holdAfterReroute{false};
    std::atomic<int> m_holdFrames{0}; // silence still to play
    bool m_fadeInAfterHold = false;   // audio thread only
};

}