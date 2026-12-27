#include "dusktune/mono_decoder.hpp"
#include "dusktune/ffmpeg_audio.hpp"

#include "miniaudio.h" // implementation is in audio_engine.cpp

#include <algorithm>
#include <vector>

namespace dusktune {

struct MonoDecoder::Impl
{
    int sampleRate = 0;

    // MP3, FLAC, WAV: miniaudio mixes and resamples itself.
    ma_decoder decoder;
    bool decoderReady = false;

    // The AAC family, OGG and Opus: FFmpeg's samples, converted here.
    ma_data_source* source = nullptr;
    ma_data_converter converter;
    bool converterReady = false;
    ma_uint32 sourceChannels = 0;
    ma_uint32 sourceRate = 0;
    std::vector<float> input; // read from the source, not converted yet
    size_t inputStart = 0;    // in frames
    size_t inputEnd = 0;
    bool sourceEnded = false;

    ~Impl()
    {
        if (decoderReady)
        {
            ma_decoder_uninit(&decoder);
        }
        if (converterReady)
        {
            ma_data_converter_uninit(&converter, nullptr);
        }
        CloseFfmpegAudio(source);
    }

    bool open(const QString& path)
    {
        if (IsFfmpegAudioFile(path))
        {
            source = OpenFfmpegAudio(path);
            ma_format format = ma_format_unknown;
            if (!source || ma_data_source_get_data_format(source, &format, &sourceChannels, &sourceRate, nullptr, 0) != MA_SUCCESS)
            {
                return false;
            }
            const ma_data_converter_config config = ma_data_converter_config_init(
                format, ma_format_f32, sourceChannels, 1, sourceRate, static_cast<ma_uint32>(sampleRate));
            converterReady = ma_data_converter_init(&config, nullptr, &converter) == MA_SUCCESS;
            input.resize(static_cast<size_t>(4096) * sourceChannels);
            return converterReady;
        }
        const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 1, static_cast<ma_uint32>(sampleRate));
#ifdef _WIN32
        const std::wstring pathW = path.toStdWString(); // non-ASCII file names need the wide path
        decoderReady = ma_decoder_init_file_w(pathW.c_str(), &config, &decoder) == MA_SUCCESS;
#else
        decoderReady = ma_decoder_init_file(path.toUtf8().constData(), &config, &decoder) == MA_SUCCESS;
#endif
        return decoderReady;
    }
};

MonoDecoder::MonoDecoder(const QString& path, int sampleRate) : m_impl(std::make_unique<Impl>())
{
    m_impl->sampleRate = sampleRate;
    if (!m_impl->open(path))
    {
        m_impl.reset();
    }
}

MonoDecoder::~MonoDecoder() = default;

double MonoDecoder::lengthSeconds() const
{
    if (!m_impl)
    {
        return 0.0;
    }
    ma_uint64 frames = 0;
    if (m_impl->source)
    {
        return ma_data_source_get_length_in_pcm_frames(m_impl->source, &frames) == MA_SUCCESS
            ? static_cast<double>(frames) / m_impl->sourceRate : 0.0;
    }
    return ma_decoder_get_length_in_pcm_frames(&m_impl->decoder, &frames) == MA_SUCCESS
        ? static_cast<double>(frames) / m_impl->sampleRate : 0.0;
}

void MonoDecoder::seek(double seconds)
{
    if (!m_impl)
    {
        return;
    }
    if (m_impl->source)
    {
        ma_data_source_seek_to_pcm_frame(m_impl->source, static_cast<ma_uint64>(seconds * m_impl->sourceRate));
        m_impl->inputStart = m_impl->inputEnd = 0;
        m_impl->sourceEnded = false;
        ma_data_converter_reset(&m_impl->converter);
        return;
    }
    ma_decoder_seek_to_pcm_frame(&m_impl->decoder, static_cast<ma_uint64>(seconds * m_impl->sampleRate));
}

size_t MonoDecoder::read(float* out, size_t frames)
{
    if (!m_impl)
    {
        return 0;
    }
    if (!m_impl->source)
    {
        ma_uint64 read = 0;
        ma_decoder_read_pcm_frames(&m_impl->decoder, out, frames, &read);
        return static_cast<size_t>(read);
    }

    Impl& d = *m_impl;
    size_t done = 0;
    while (done < frames)
    {
        if (d.inputStart == d.inputEnd)
        {
            if (d.sourceEnded)
            {
                break;
            }
            ma_uint64 got = 0;
            const ma_uint64 capacity = d.input.size() / d.sourceChannels;
            const ma_result result = ma_data_source_read_pcm_frames(d.source, d.input.data(), capacity, &got);
            d.inputStart = 0;
            d.inputEnd = static_cast<size_t>(got);
            d.sourceEnded = result != MA_SUCCESS || got == 0;
            if (got == 0)
            {
                break;
            }
        }
        ma_uint64 consumed = d.inputEnd - d.inputStart;
        ma_uint64 made = frames - done;
        if (ma_data_converter_process_pcm_frames(&d.converter, d.input.data() + d.inputStart * d.sourceChannels, &consumed,
                                                 out + done, &made) != MA_SUCCESS
            || (consumed == 0 && made == 0))
        {
            break;
        }
        d.inputStart += static_cast<size_t>(consumed);
        done += static_cast<size_t>(made);
    }
    return done;
}

}
