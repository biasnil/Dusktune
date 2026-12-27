#include "dusktune/edit_preview.hpp"

#include <algorithm>
#include <cstring>

namespace dusktune {

EditPreview::EditPreview(std::shared_ptr<EditSource> source) : m_source(std::move(source)) {}

EditPreview::~EditPreview()
{
    if (m_deviceReady)
    {
        ma_device_uninit(&m_device);
    }
}

void EditPreview::OnData(ma_device* device, void* output, const void*, ma_uint32 frameCount)
{
    static_cast<EditPreview*>(device->pUserData)->fill(static_cast<qint16*>(output), frameCount);
}

void EditPreview::fill(qint16* out, qint64 frames)
{
    const int channels = m_source->channels();
    const float gain = m_gain.load(std::memory_order_relaxed);
    const float volume = m_volume.load(std::memory_order_relaxed);
    qint64 position = m_cursor.load(std::memory_order_relaxed);
    qint64 at = 0;
    for (const EditSpan& span : m_edit.spans)
    {
        const qint64 spanEnd = at + span.length();
        if (position < spanEnd && frames > 0)
        {
            const qint64 count = std::min(frames, spanEnd - position);
            const qint16* in = m_source->samples() + (span.start + (position - at)) * channels;
            for (qint64 i = 0; i < count * channels; ++i)
            {
                // Clip where the saved file would, then apply the listener's volume.
                out[i] = static_cast<qint16>(std::clamp(in[i] * gain, -32768.0f, 32767.0f) * volume);
            }
            out += count * channels;
            frames -= count;
            position += count;
        }
        at = spanEnd;
    }
    if (frames > 0)
    {
        std::memset(out, 0, static_cast<size_t>(frames * channels) * sizeof(qint16));
        m_ended.store(true, std::memory_order_release);
    }
    m_cursor.store(position, std::memory_order_relaxed);
}

bool EditPreview::play(const AudioEdit& edit, qint64 from)
{
    stop();
    if (edit.length() <= 0)
    {
        return true;
    }
    if (!m_deviceReady)
    {
        ma_device_config config = ma_device_config_init(ma_device_type_playback);
        config.playback.format = ma_format_s16;
        config.playback.channels = static_cast<ma_uint32>(m_source->channels());
        config.sampleRate = static_cast<ma_uint32>(m_source->sampleRate());
        config.dataCallback = &EditPreview::OnData;
        config.pUserData = this;
        if (ma_device_init(nullptr, &config, &m_device) != MA_SUCCESS)
        {
            return false;
        }
        m_deviceReady = true;
        const double buffered = static_cast<double>(m_device.playback.internalPeriodSizeInFrames) * m_device.playback.internalPeriods;
        m_latency = static_cast<qint64>(buffered * m_source->sampleRate() / std::max<ma_uint32>(1, m_device.playback.internalSampleRate));
    }
    m_edit = edit;
    setGainDb(edit.gainDb);
    m_startedAt = qBound<qint64>(0, from, edit.length() - 1);
    m_cursor.store(m_startedAt);
    m_ended.store(false);
    m_playing = ma_device_start(&m_device) == MA_SUCCESS;
    return m_playing;
}

void EditPreview::stop()
{
    if (!m_playing)
    {
        return;
    }
    const qint64 heard = position();
    ma_device_stop(&m_device);
    m_playing = false;
    m_cursor.store(heard);
}

void EditPreview::seek(qint64 position)
{
    if (isPlaying())
    {
        const AudioEdit edit = m_edit;
        const float gain = m_gain.load(); // may have been changed since
        play(edit, position);
        m_gain.store(gain);
        return;
    }
    m_cursor.store(qMax<qint64>(0, position));
}

bool EditPreview::isPlaying()
{
    if (m_playing && m_ended.load(std::memory_order_acquire))
    {
        ma_device_stop(&m_device);
        m_playing = false;
    }
    return m_playing;
}

qint64 EditPreview::position() const
{
    const qint64 cursor = m_cursor.load(std::memory_order_relaxed);
    return m_playing && !m_ended.load() ? qMax(m_startedAt, cursor - m_latency) : cursor;
}

void EditPreview::setGainDb(float db)
{
    m_gain.store(GainFactor(db), std::memory_order_relaxed);
}

void EditPreview::setVolume(float linear)
{
    m_volume.store(linear, std::memory_order_relaxed);
}

}
