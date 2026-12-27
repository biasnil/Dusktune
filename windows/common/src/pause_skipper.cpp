#include "dusktune/pause_skipper.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>

namespace dusktune {

namespace {

constexpr float kSilenceLevel = 256.0f / 32768.0f; // about -42 dBFS, the Android app's
constexpr double kEdgeSeconds = 0.05;
constexpr double kMaxPauseSeconds = 2.0;
constexpr double kBlendSeconds = 0.01;
constexpr int kKeepOneIn = 5; // of what's between the edges

constexpr int kBlockFrames = 512;
constexpr double kAheadSeconds = 1.0;
constexpr ma_uint64 kNoSerial = ~static_cast<ma_uint64>(0);

}

PauseShortener::PauseShortener(int sampleRate, int channels)
    : m_channels(channels),
      m_edge(std::max<std::int64_t>(1, std::llround(sampleRate * kEdgeSeconds))),
      m_maxStart(std::llround(sampleRate * kMaxPauseSeconds) - m_edge),
      m_blend(std::clamp<std::int64_t>(std::llround(sampleRate * kBlendSeconds), 1, m_edge)),
      m_start(static_cast<size_t>((m_maxStart + m_blend) * channels)),
      m_end(static_cast<size_t>(m_edge * channels)),
      m_joint(static_cast<size_t>(m_edge * channels))
{
}

std::int64_t PauseShortener::keptStart(std::int64_t pauseFrames) const
{
    if (pauseFrames < 2 * m_edge)
    {
        return std::min(pauseFrames, m_edge);
    }
    return std::min(m_edge + (pauseFrames - 2 * m_edge) / kKeepOneIn, m_maxStart);
}

void PauseShortener::process(const float* frames, int frameCount, std::uint64_t position, const Sink& sink)
{
    int loudFrom = 0; // sound not passed on yet starts here
    for (int i = 0; i < frameCount; ++i)
    {
        const float* frame = frames + static_cast<size_t>(i) * m_channels;
        bool silent = true;
        for (int c = 0; c < m_channels; ++c)
        {
            silent = silent && std::abs(frame[c]) <= kSilenceLevel;
        }
        if (!silent)
        {
            if (m_pause > 0)
            {
                endPause(sink);
                loudFrom = i;
            }
            continue;
        }
        if (m_pause == 0)
        {
            if (i > loudFrom)
            {
                sink(frames + static_cast<size_t>(loudFrom) * m_channels, i - loudFrom, position + loudFrom);
            }
            m_pausePosition = position + i;
            m_emitted = 0;
        }
        if (m_pause < m_maxStart + m_blend)
        {
            std::copy(frame, frame + m_channels, m_start.begin() + m_pause * m_channels);
        }
        std::copy(frame, frame + m_channels, m_end.begin() + (m_pause % m_edge) * m_channels);
        ++m_pause;
    }
    if (m_pause > 0)
    {
        emitStart(sink);
    }
    else if (frameCount > loudFrom)
    {
        sink(frames + static_cast<size_t>(loudFrom) * m_channels, frameCount - loudFrom, position + loudFrom);
    }
}

void PauseShortener::emitStart(const Sink& sink)
{
    const std::int64_t kept = keptStart(m_pause);
    if (kept > m_emitted)
    {
        sink(m_start.data() + m_emitted * m_channels, static_cast<int>(kept - m_emitted), m_pausePosition + m_emitted);
        m_emitted = kept;
    }
}

void PauseShortener::endPause(const Sink& sink)
{
    if (m_pause < 2 * m_edge)
    {
        if (m_pause > m_emitted)
        {
            sink(m_start.data() + m_emitted * m_channels, static_cast<int>(m_pause - m_emitted), m_pausePosition + m_emitted);
        }
    }
    else
    {
        emitStart(sink);
        const std::int64_t from = m_pause - m_edge;
        for (std::int64_t i = 0; i < m_edge; ++i)
        {
            const float mix = i < m_blend ? static_cast<float>(i + 1) / static_cast<float>(m_blend + 1) : 1.0f;
            const std::int64_t endFrame = (from + i) % m_edge;
            for (int c = 0; c < m_channels; ++c)
            {
                const float end = m_end[static_cast<size_t>(endFrame * m_channels + c)];
                const float start = i < m_blend ? m_start[static_cast<size_t>((m_emitted + i) * m_channels + c)] : 0.0f;
                m_joint[static_cast<size_t>(i * m_channels + c)] = start + (end - start) * mix;
            }
        }
        sink(m_joint.data(), static_cast<int>(m_edge), m_pausePosition + from);
    }
    m_pause = 0;
}

void PauseShortener::finish(const Sink& sink)
{
    if (m_pause > 0)
    {
        endPause(sink);
    }
}

void PauseShortener::reset()
{
    m_pause = 0;
}

// The data source

namespace {

// Decoded sound that is in one piece in the file.
struct Block
{
    ma_uint64 serial = 0; // which seek it was decoded for
    ma_uint64 position = 0;
    int count = 0;
};

struct PauseSkipper
{
    ma_data_source_base base; // first: miniaudio treats the struct as a ma_data_source
    ma_data_source* inner = nullptr;
    ma_decoder decoder{};     // `inner`, when miniaudio decodes the file
    bool ownsDecoder = false;
    ma_uint32 channels = 2;
    ma_uint32 sampleRate = 44100;
    ma_uint64 length = 0; // 0 = unknown

    std::atomic<bool> skip{false};
    std::atomic<bool> stop{false};

    // A lock-free ring of blocks: the decoder thread writes, the audio thread reads.
    std::vector<Block> blocks;
    std::vector<float> samples;
    std::atomic<size_t> written{0}; // blocks, counted up for ever
    std::atomic<size_t> read{0};
    std::atomic<ma_uint64> framesWritten{0};
    std::atomic<ma_uint64> framesRead{0};
    int readOffset = 0; // in the block being read (audio thread only)

    // A seek raises the serial; blocks with an older one are dropped.
    std::atomic<ma_uint64> seekTarget{0};
    std::atomic<ma_uint64> serial{0};
    std::atomic<ma_uint64> endedSerial{kNoSerial}; // everything up to the end has been written for this one
    std::atomic<ma_uint64> cursor{0};

    // Decoder thread only.
    std::unique_ptr<PauseShortener> shortener;
    ma_uint64 workSerial = 0;
    int filled = 0; // frames in the block being written
    std::thread thread;

    float* blockSamples(size_t index) { return samples.data() + (index % blocks.size()) * kBlockFrames * channels; }
};

bool Outdated(const PauseSkipper* s)
{
    return s->stop.load() || s->serial.load(std::memory_order_acquire) != s->workSerial;
}

void PublishBlock(PauseSkipper* s)
{
    if (s->filled == 0)
    {
        return;
    }
    const size_t index = s->written.load(std::memory_order_relaxed);
    s->blocks[index % s->blocks.size()].count = s->filled;
    s->framesWritten.fetch_add(static_cast<ma_uint64>(s->filled), std::memory_order_relaxed);
    s->filled = 0;
    s->written.store(index + 1, std::memory_order_release);
}

// Waits while enough is decoded; gives up when a seek makes this sound useless.
void WriteFrames(PauseSkipper* s, const float* frames, int count, ma_uint64 position)
{
    while (count > 0)
    {
        size_t index = s->written.load(std::memory_order_relaxed);
        if (s->filled > 0)
        {
            const Block& block = s->blocks[index % s->blocks.size()];
            if (s->filled == kBlockFrames || block.position + static_cast<ma_uint64>(s->filled) != position)
            {
                PublishBlock(s);
                ++index;
            }
        }
        if (s->filled == 0)
        {
            while (index - s->read.load(std::memory_order_acquire) >= s->blocks.size())
            {
                if (Outdated(s))
                {
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            Block& block = s->blocks[index % s->blocks.size()];
            block.serial = s->workSerial;
            block.position = position;
        }
        const int take = std::min(count, kBlockFrames - s->filled);
        std::memcpy(s->blockSamples(index) + static_cast<size_t>(s->filled) * s->channels, frames,
                    static_cast<size_t>(take) * s->channels * sizeof(float));
        s->filled += take;
        frames += static_cast<size_t>(take) * s->channels;
        position += static_cast<ma_uint64>(take);
        count -= take;
    }
}

void DecodeAhead(PauseSkipper* s)
{
    const PauseShortener::Sink sink = [s](const float* frames, int count, std::uint64_t position) {
        WriteFrames(s, frames, count, position);
    };
    std::vector<float> chunk(static_cast<size_t>(1024) * s->channels);
    ma_uint64 position = 0;
    bool ended = false;
    bool shortening = false;
    while (!s->stop.load())
    {
        if (const ma_uint64 serial = s->serial.load(std::memory_order_acquire); serial != s->workSerial)
        {
            const ma_uint64 target = s->seekTarget.load(std::memory_order_acquire);
            if (s->serial.load(std::memory_order_acquire) != serial)
            {
                continue; // another seek came in between
            }
            s->workSerial = serial;
            s->filled = 0;
            s->shortener->reset();
            ended = false;
            position = target;
            if (ma_data_source_seek_to_pcm_frame(s->inner, target) != MA_SUCCESS)
            {
                ma_data_source_get_cursor_in_pcm_frames(s->inner, &position); // it plays on from where it is
            }
        }
        if (ended)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

        ma_uint64 count = 0;
        ma_data_source_read_pcm_frames(s->inner, chunk.data(), 1024, &count);
        if (count == 0)
        {
            s->shortener->finish(sink);
            if (!Outdated(s))
            {
                PublishBlock(s);
                s->endedSerial.store(s->workSerial, std::memory_order_release);
                ended = true;
            }
            continue;
        }
        const bool skip = s->skip.load(std::memory_order_relaxed);
        if (skip)
        {
            s->shortener->process(chunk.data(), static_cast<int>(count), position, sink);
        }
        else
        {
            if (shortening)
            {
                s->shortener->finish(sink); // switched off in the middle of a pause
            }
            WriteFrames(s, chunk.data(), static_cast<int>(count), position);
        }
        shortening = skip;
        position += count;
    }
}

ma_result OnRead(ma_data_source* source, void* framesOut, ma_uint64 frameCount, ma_uint64* framesRead)
{
    auto* s = reinterpret_cast<PauseSkipper*>(source);
    auto* out = static_cast<float*>(framesOut);
    const ma_uint64 serial = s->serial.load(std::memory_order_acquire);
    const bool ended = s->endedSerial.load(std::memory_order_acquire) == serial; // before looking for blocks
    ma_uint64 done = 0;
    while (done < frameCount)
    {
        const size_t index = s->read.load(std::memory_order_relaxed);
        if (index == s->written.load(std::memory_order_acquire))
        {
            break;
        }
        const Block& block = s->blocks[index % s->blocks.size()];
        int take = block.count - s->readOffset;
        if (block.serial == serial)
        {
            take = static_cast<int>(std::min<ma_uint64>(static_cast<ma_uint64>(take), frameCount - done));
            if (out)
            {
                std::memcpy(out + done * s->channels, s->blockSamples(index) + static_cast<size_t>(s->readOffset) * s->channels,
                            static_cast<size_t>(take) * s->channels * sizeof(float));
            }
            done += static_cast<ma_uint64>(take);
            s->cursor.store(block.position + static_cast<ma_uint64>(s->readOffset + take), std::memory_order_relaxed);
        }
        s->framesRead.fetch_add(static_cast<ma_uint64>(take), std::memory_order_relaxed);
        s->readOffset += take;
        if (s->readOffset == block.count)
        {
            s->readOffset = 0;
            s->read.store(index + 1, std::memory_order_release);
        }
    }
    if (done < frameCount && !ended)
    {
        // Just started or sought: silence until the decoder is there, without moving on.
        if (out)
        {
            std::memset(out + done * s->channels, 0, static_cast<size_t>(frameCount - done) * s->channels * sizeof(float));
        }
        done = frameCount;
    }
    if (framesRead)
    {
        *framesRead = done;
    }
    return done == 0 ? MA_AT_END : MA_SUCCESS;
}

ma_result OnSeek(ma_data_source* source, ma_uint64 frameIndex)
{
    // Atomics only: called from the audio thread, and from ours when a sound starts over.
    auto* s = reinterpret_cast<PauseSkipper*>(source);
    s->seekTarget.store(frameIndex, std::memory_order_release);
    s->cursor.store(frameIndex, std::memory_order_relaxed);
    s->serial.fetch_add(1, std::memory_order_acq_rel);
    return MA_SUCCESS;
}

ma_result OnGetDataFormat(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* sampleRate,
                          ma_channel* channelMap, size_t channelMapCap)
{
    return ma_data_source_get_data_format(reinterpret_cast<PauseSkipper*>(source)->inner, format, channels, sampleRate,
                                          channelMap, channelMapCap);
}

ma_result OnGetCursor(ma_data_source* source, ma_uint64* cursor)
{
    *cursor = reinterpret_cast<PauseSkipper*>(source)->cursor.load(std::memory_order_relaxed);
    return MA_SUCCESS;
}

ma_result OnGetLength(ma_data_source* source, ma_uint64* length)
{
    auto* s = reinterpret_cast<PauseSkipper*>(source);
    *length = s->length;
    return s->length > 0 ? MA_SUCCESS : MA_NOT_IMPLEMENTED;
}

ma_data_source_vtable g_vtable = {OnRead, OnSeek, OnGetDataFormat, OnGetCursor, OnGetLength, nullptr, 0};

}

ma_data_source* OpenPauseSkipper(const QString& path, ma_data_source* inner, bool skip)
{
    auto s = std::make_unique<PauseSkipper>();
    s->inner = inner;
    s->skip.store(skip);
    if (!inner)
    {
        ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
#ifdef _WIN32
        const std::wstring pathW = path.toStdWString();
        const ma_result opened = ma_decoder_init_file_w(pathW.c_str(), &config, &s->decoder);
#else
        const ma_result opened = ma_decoder_init_file(path.toUtf8().constData(), &config, &s->decoder);
#endif
        if (opened != MA_SUCCESS)
        {
            return nullptr;
        }
        s->ownsDecoder = true;
        s->inner = &s->decoder;
    }

    ma_data_source_config config = ma_data_source_config_init();
    config.vtable = &g_vtable;
    ma_format format = ma_format_unknown;
    if (ma_data_source_get_data_format(s->inner, &format, &s->channels, &s->sampleRate, nullptr, 0) != MA_SUCCESS
        || format != ma_format_f32 || s->channels == 0 || s->sampleRate == 0
        || ma_data_source_init(&config, &s->base) != MA_SUCCESS)
    {
        if (s->ownsDecoder)
        {
            ma_decoder_uninit(&s->decoder);
        }
        return nullptr;
    }
    if (ma_data_source_get_length_in_pcm_frames(s->inner, &s->length) != MA_SUCCESS)
    {
        s->length = 0;
    }
    s->blocks.resize(static_cast<size_t>(s->sampleRate * kAheadSeconds / kBlockFrames) + 4);
    s->samples.resize(s->blocks.size() * kBlockFrames * s->channels);
    s->shortener = std::make_unique<PauseShortener>(static_cast<int>(s->sampleRate), static_cast<int>(s->channels));
    s->thread = std::thread(&DecodeAhead, s.get());
    return reinterpret_cast<ma_data_source*>(s.release());
}

void ClosePauseSkipper(ma_data_source* source)
{
    if (!source)
    {
        return;
    }
    std::unique_ptr<PauseSkipper> s(reinterpret_cast<PauseSkipper*>(source));
    s->stop.store(true);
    s->thread.join();
    ma_data_source_uninit(&s->base);
    if (s->ownsDecoder)
    {
        ma_decoder_uninit(&s->decoder);
    }
}

void SetPauseSkipping(ma_data_source* source, bool skip)
{
    if (source)
    {
        reinterpret_cast<PauseSkipper*>(source)->skip.store(skip, std::memory_order_relaxed);
    }
}

bool IsPauseSkipping(const ma_data_source* source)
{
    return source && reinterpret_cast<const PauseSkipper*>(source)->skip.load(std::memory_order_relaxed);
}

std::optional<double> PauseSkipperSecondsLeft(const ma_data_source* source)
{
    const auto* s = reinterpret_cast<const PauseSkipper*>(source);
    if (!s || s->endedSerial.load(std::memory_order_acquire) != s->serial.load(std::memory_order_acquire))
    {
        return std::nullopt;
    }
    const ma_uint64 played = s->framesRead.load(std::memory_order_relaxed); // first: it never passes framesWritten
    return static_cast<double>(s->framesWritten.load(std::memory_order_relaxed) - played) / s->sampleRate;
}

}
