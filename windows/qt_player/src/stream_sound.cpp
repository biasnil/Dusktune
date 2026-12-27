#include "dusktune/stream_sound.hpp"
#include "dusktune/ffmpeg_audio.hpp"

#include <QThread>

namespace dusktune {

StreamSound::~StreamSound()
{
    close();
    for (QThread* thread : findChildren<QThread*>())
    {
        thread->wait(); // was told to give up, so it's quick
    }
}

void StreamSound::open(const QString& address, double startSeconds)
{
    close();
    m_cancelled = std::make_shared<std::atomic<bool>>(false);
    QThread* thread = QThread::create([this, address, startSeconds, cancelled = m_cancelled]() {
        const std::shared_ptr<ma_data_source> source(OpenFfmpegAudio(address, startSeconds, cancelled), &CloseFfmpegAudio);
        QMetaObject::invokeMethod(this, [this, source, cancelled]() {
            if (*cancelled)
            {
                return;
            }
            m_source = source;
            source ? emit ready() : emit failed();
        }, Qt::QueuedConnection);
    });
    thread->setParent(this);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

bool StreamSound::play()
{
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    ma_data_source_get_data_format(m_source.get(), nullptr, &config.playback.channels, &config.sampleRate, nullptr, 0);
    config.dataCallback = &StreamSound::OnData;
    config.pUserData = this;
    m_sampleRate = config.sampleRate;
    if (ma_device_init(nullptr, &config, &m_device) != MA_SUCCESS)
    {
        return false;
    }
    m_deviceReady = true;
    ma_device_set_master_volume(&m_device, m_volume);
    return ma_device_start(&m_device) == MA_SUCCESS;
}

void StreamSound::close()
{
    if (m_cancelled)
    {
        *m_cancelled = true;
    }
    if (m_deviceReady)
    {
        ma_device_uninit(&m_device);
        m_deviceReady = false;
    }
    m_source.reset();
    m_played.store(0);
    m_ended.store(false);
}

void StreamSound::OnData(ma_device* device, void* output, const void*, ma_uint32 frameCount)
{
    auto* self = static_cast<StreamSound*>(device->pUserData);
    ma_uint64 read = 0;
    if (ma_data_source_read_pcm_frames(self->m_source.get(), output, frameCount, &read) != MA_SUCCESS || read == 0)
    {
        self->m_ended.store(true);
        return; // the output is silence already
    }
    ma_uint64 cursor = 0;
    ma_data_source_get_cursor_in_pcm_frames(self->m_source.get(), &cursor);
    self->m_played.store(cursor);
}

double StreamSound::playedSeconds() const
{
    return static_cast<double>(m_played.load()) / m_sampleRate;
}

void StreamSound::setVolume(float linear)
{
    m_volume = linear;
    if (m_deviceReady)
    {
        ma_device_set_master_volume(&m_device, linear);
    }
}

}
