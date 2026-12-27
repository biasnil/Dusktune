#include "dusktune/song_edges.hpp"
#include "dusktune/ffmpeg_audio.hpp"

#include <QDateTime>
#include <QFileInfo>
#include <QMetaObject>

#include <algorithm>
#include <cmath>
#include <vector>

namespace dusktune {

namespace {

constexpr float kAudible = 0.003f;       // about -50 dBFS, so a soft fade-out isn't taken for silence
constexpr double kEndSeconds = 10.0;     // read first at the end; more if that's all silent
constexpr double kSeekStepSeconds = 300; // miniaudio decodes an MP3 up to where it seeks, so check `cancel` in between
constexpr qint64 kRecheckMs = 5000;

std::optional<ma_uint64> AudibleFrame(ma_data_source* source, ma_uint32 channels, ma_uint64 from, ma_uint64 to,
                                      bool last, const std::atomic<bool>& cancel)
{
    std::vector<float> chunk(static_cast<size_t>(4096) * channels);
    std::optional<ma_uint64> found;
    while (from < to && !cancel.load())
    {
        ma_uint64 count = 0;
        ma_data_source_read_pcm_frames(source, chunk.data(), std::min<ma_uint64>(4096, to - from), &count);
        if (count == 0)
        {
            break;
        }
        for (ma_uint64 i = 0; i < count * channels; ++i)
        {
            if (std::abs(chunk[static_cast<size_t>(i)]) > kAudible)
            {
                found = from + i / channels;
                if (!last)
                {
                    return found;
                }
            }
        }
        from += count;
    }
    return found;
}

std::optional<SongEdges> FindEdges(ma_data_source* source, const std::atomic<bool>& cancel)
{
    ma_uint32 channels = 0;
    ma_uint32 sampleRate = 0;
    if (ma_data_source_get_data_format(source, nullptr, &channels, &sampleRate, nullptr, 0) != MA_SUCCESS || channels == 0
        || sampleRate == 0)
    {
        return std::nullopt;
    }
    ma_uint64 length = 0;
    if (ma_data_source_get_length_in_pcm_frames(source, &length) != MA_SUCCESS)
    {
        length = 0;
    }
    const std::optional<ma_uint64> first = AudibleFrame(source, channels, 0, length > 0 ? length : ~ma_uint64(0), false, cancel);
    if (!first)
    {
        return std::nullopt;
    }
    SongEdges edges;
    edges.begin = static_cast<double>(*first) / sampleRate;

    ma_uint64 to = length;
    auto window = static_cast<ma_uint64>(kEndSeconds * sampleRate);
    const auto step = static_cast<ma_uint64>(kSeekStepSeconds * sampleRate);
    while (to > *first && !cancel.load())
    {
        const ma_uint64 from = to - std::min(window, to - *first);
        for (ma_uint64 at = *first + step; at < from && !cancel.load(); at += step)
        {
            ma_data_source_seek_to_pcm_frame(source, at);
        }
        if (cancel.load() || ma_data_source_seek_to_pcm_frame(source, from) != MA_SUCCESS)
        {
            break;
        }
        if (const std::optional<ma_uint64> last = AudibleFrame(source, channels, from, to, true, cancel))
        {
            edges.end = static_cast<double>(*last + 1) / sampleRate;
            break;
        }
        to = from;
        window *= 4;
    }
    return cancel.load() ? std::nullopt : std::optional<SongEdges>(edges);
}

}

std::optional<SongEdges> FindSongEdges(const QString& path, const std::atomic<bool>& cancel)
{
    if (IsFfmpegAudioFile(path))
    {
        ma_data_source* source = OpenFfmpegAudio(path);
        if (!source)
        {
            return std::nullopt;
        }
        const std::optional<SongEdges> edges = FindEdges(source, cancel);
        CloseFfmpegAudio(source);
        return edges;
    }
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder decoder;
#ifdef _WIN32
    const std::wstring pathW = path.toStdWString();
    if (ma_decoder_init_file_w(pathW.c_str(), &config, &decoder) != MA_SUCCESS)
#else
    if (ma_decoder_init_file(path.toUtf8().constData(), &config, &decoder) != MA_SUCCESS)
#endif
    {
        return std::nullopt;
    }
    const std::optional<SongEdges> edges = FindEdges(&decoder, cancel);
    ma_decoder_uninit(&decoder);
    return edges;
}

SongEdgeFinder::SongEdgeFinder(std::function<void()> onFound) : m_onFound(std::move(onFound))
{
}

SongEdgeFinder::~SongEdgeFinder()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stop.store(true);
    }
    m_wake.notify_all();
    if (m_thread.joinable())
    {
        m_thread.join();
    }
}

void SongEdgeFinder::request(const QString& path)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const auto known = m_entries.find(path);
    if (known != m_entries.end() && now - known->checkedMs < kRecheckMs)
    {
        return;
    }
    const QFileInfo file(path);
    const qint64 modified = file.lastModified().toMSecsSinceEpoch();
    if (known != m_entries.end() && known->size == file.size() && known->modifiedMs == modified)
    {
        known->checkedMs = now;
        return;
    }
    m_entries.insert(path, Entry{file.size(), modified, now, std::nullopt});
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_waiting.push_back(path);
    }
    m_wake.notify_one();
    if (!m_thread.joinable())
    {
        m_thread = std::thread(&SongEdgeFinder::work, this);
    }
}

std::optional<SongEdges> SongEdgeFinder::edges(const QString& path) const
{
    const auto known = m_entries.constFind(path);
    return known == m_entries.constEnd() ? std::nullopt : known->edges;
}

void SongEdgeFinder::work()
{
    while (true)
    {
        QString path;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait(lock, [this]() { return m_stop.load() || !m_waiting.empty(); });
            if (m_stop.load())
            {
                return;
            }
            path = m_waiting.back(); // the newest first: it's playing now
            m_waiting.pop_back();
        }
        const std::optional<SongEdges> edges = FindSongEdges(path, m_stop);
        if (!edges)
        {
            continue;
        }
        QMetaObject::invokeMethod(&m_context, [this, path, edges]() {
            if (const auto entry = m_entries.find(path); entry != m_entries.end())
            {
                entry->edges = edges;
                m_onFound();
            }
        }, Qt::QueuedConnection);
    }
}

}
