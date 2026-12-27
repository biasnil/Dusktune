#include "dusktune/audio_edit.hpp"
#include "dusktune/translations.hpp"
#include "dusktune/warnings.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStorageInfo>

#include <taglib/attachedpictureframe.h>
#include <taglib/chapterframe.h>
#include <taglib/commentsframe.h>
#include <taglib/fileref.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>
#include <taglib/id3v2header.h>
#include <taglib/id3v2tag.h>
#include <taglib/mp4file.h>
#include <taglib/mp4tag.h>
#include <taglib/mpegfile.h>
#include <taglib/tableofcontentsframe.h>
#include <taglib/textidentificationframe.h>
#include <taglib/tpropertymap.h>
#include <taglib/wavfile.h>
#include <taglib/xiphcomment.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cmath>
#include <vector>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

namespace dusktune {

// The edit itself

qint64 AudioEdit::length() const
{
    qint64 total = 0;
    for (const EditSpan& span : spans)
    {
        total += span.length();
    }
    return total;
}

AudioEdit AudioEdit::cut(qint64 from, qint64 to) const
{
    const qint64 whole = length();
    const qint64 a = qBound<qint64>(0, from, whole);
    const qint64 b = qBound<qint64>(0, to, whole);
    if (b <= a)
    {
        return *this;
    }
    AudioEdit result;
    result.gainDb = gainDb;
    qint64 at = 0;
    for (const EditSpan& span : spans)
    {
        const qint64 spanStart = at;
        const qint64 spanEnd = at + span.length();
        at = spanEnd;
        if (a > spanStart)
        {
            result.spans << EditSpan{span.start, span.start + (qMin(a, spanEnd) - spanStart)};
        }
        if (b < spanEnd)
        {
            result.spans << EditSpan{span.start + (qMax(b, spanStart) - spanStart), span.end};
        }
    }
    return result;
}

AudioEdit AudioEdit::keepOnly(qint64 from, qint64 to) const
{
    const qint64 whole = length();
    const qint64 a = qBound<qint64>(0, from, whole);
    const qint64 b = qBound<qint64>(0, to, whole);
    return b <= a ? *this : cut(b, whole).cut(0, a);
}

qint64 AudioEdit::toSource(qint64 position) const
{
    qint64 at = 0;
    for (const EditSpan& span : spans)
    {
        if (position < at + span.length())
        {
            return span.start + qMax<qint64>(0, position - at);
        }
        at += span.length();
    }
    return spans.isEmpty() ? 0 : spans.last().end;
}

qint64 AudioEdit::fromSource(qint64 sourcePosition) const
{
    qint64 at = 0;
    for (const EditSpan& span : spans)
    {
        if (sourcePosition < span.end)
        {
            return at + qMax<qint64>(0, sourcePosition - span.start);
        }
        at += span.length();
    }
    return at;
}

QVector<EditGap> AudioEdit::gaps(qint64 sourceFrames) const
{
    QVector<EditGap> result;
    qint64 at = 0;
    qint64 previousEnd = 0;
    for (const EditSpan& span : spans)
    {
        if (span.start > previousEnd)
        {
            result << EditGap{at, {previousEnd, span.start}};
        }
        at += span.length();
        previousEnd = span.end;
    }
    if (previousEnd < sourceFrames)
    {
        result << EditGap{at, {previousEnd, sourceFrames}};
    }
    return result;
}

AudioEdit AudioEdit::restore(const EditGap& gap) const
{
    QVector<EditSpan> all = spans;
    all << gap.source;
    std::sort(all.begin(), all.end(), [](const EditSpan& a, const EditSpan& b) { return a.start < b.start; });
    AudioEdit result;
    result.gainDb = gainDb;
    for (const EditSpan& span : all)
    {
        if (!result.spans.isEmpty() && result.spans.last().end >= span.start)
        {
            result.spans.last().end = qMax(result.spans.last().end, span.end);
        }
        else
        {
            result.spans << span;
        }
    }
    return result;
}

WaveView WaveView::at(qint64 newStart) const
{
    WaveView view = *this;
    view.start = qBound<qint64>(0, newStart, qMax<qint64>(0, total - frames));
    return view;
}

WaveView WaveView::zoomed(double factor, qint64 focus) const
{
    if (factor <= 0.0)
    {
        return *this;
    }
    WaveView view = *this;
    view.frames = qBound(qMax<qint64>(1, qMin(minFrames, total)), static_cast<qint64>(frames / factor), qMax<qint64>(1, total));
    const double focusShare = static_cast<double>(focus - start) / frames;
    return view.at(static_cast<qint64>(focus - focusShare * view.frames));
}

WaveView WaveView::showing(qint64 position) const
{
    const qint64 margin = frames / 10;
    if (position < start + margin)
    {
        return at(position - margin);
    }
    return position > end() - margin ? at(position - frames + margin) : *this;
}

WaveView WaveView::around(qint64 from, qint64 to) const
{
    WaveView view = *this;
    view.frames = qBound(qMax<qint64>(1, qMin(minFrames, total)), static_cast<qint64>((to - from) * 1.2), qMax<qint64>(1, total));
    return view.at(from - (view.frames - (to - from)) / 2);
}

WaveView WaveView::forTotal(qint64 newTotal) const
{
    WaveView view = *this;
    // If all of it was on screen, all of it still is.
    view.frames = frames >= total ? qMax<qint64>(1, newTotal)
                                  : qBound(qMax<qint64>(1, qMin(minFrames, newTotal)), frames, qMax<qint64>(1, newTotal));
    view.total = newTotal;
    return view.at(start);
}

float GainFactor(float db)
{
    return static_cast<float>(std::pow(10.0, db / 20.0));
}

float NormalizeGainDb(float peak)
{
    constexpr double kTarget = 0.891; // -1 dBFS
    if (peak <= 0.0f)
    {
        return 0.0f;
    }
    const float db = static_cast<float>(20.0 * std::log10(kTarget / peak));
    return qBound(-AudioEdit::kMaxGainDb, std::round(db * 10.0f) / 10.0f, AudioEdit::kMaxGainDb);
}

namespace {

// Reading a song with FFmpeg

// Decodes a file block by block into interleaved doubles, which hold every sample format exactly,
// at its own rate and channels.
class SongReader
{
public:
    ~SongReader()
    {
        swr_free(&m_convert);
        av_channel_layout_uninit(&m_layout);
        av_channel_layout_uninit(&m_inLayout);
        av_frame_free(&m_frame);
        av_packet_free(&m_packet);
        avcodec_free_context(&m_codec);
        avformat_close_input(&m_format);
    }

    bool open(const QString& path)
    {
        if (avformat_open_input(&m_format, path.toUtf8().constData(), nullptr, nullptr) < 0
            || avformat_find_stream_info(m_format, nullptr) < 0)
        {
            return false;
        }
        const AVCodec* decoder = nullptr;
        m_stream = av_find_best_stream(m_format, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
        if (m_stream < 0 || !decoder)
        {
            return false;
        }
        for (unsigned int i = 0; i < m_format->nb_streams; ++i)
        {
            const AVStream* s = m_format->streams[i];
            m_hasVideo |= s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && !(s->disposition & AV_DISPOSITION_ATTACHED_PIC);
            m_format->streams[i]->discard = static_cast<int>(i) == m_stream ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
        }
        m_codec = avcodec_alloc_context3(decoder);
        m_packet = av_packet_alloc();
        m_frame = av_frame_alloc();
        if (!m_codec || !m_packet || !m_frame || avcodec_parameters_to_context(m_codec, stream()->codecpar) < 0)
        {
            return false;
        }
        m_codec->pkt_timebase = stream()->time_base; // so the encoder's padding at the ends is dropped
        if (avcodec_open2(m_codec, decoder, nullptr) < 0 || !decodeFrame())
        {
            return false;
        }
        // The first frame says what comes out (for HE-AAC the header doesn't).
        m_rate = m_frame->sample_rate;
        m_channels = m_frame->ch_layout.nb_channels;
        if (m_rate <= 0 || m_channels <= 0)
        {
            return false;
        }
        if (m_frame->ch_layout.order == AV_CHANNEL_ORDER_NATIVE)
        {
            av_channel_layout_copy(&m_layout, &m_frame->ch_layout);
        }
        else
        {
            av_channel_layout_default(&m_layout, m_channels);
        }
        m_haveFrame = true;

        // MP4 files know their exact length: what's decoded past it is the encoder's padding.
        if (QByteArray(m_format->iformat->name).contains("mp4") && stream()->duration > 0)
        {
            m_limit = av_rescale_q(stream()->duration, stream()->time_base, AVRational{1, m_rate});
        }
        return true;
    }

    // The next block; 0 at the end of the song.
    int next(std::vector<double>& out)
    {
        while (m_haveFrame || decodeFrame())
        {
            m_haveFrame = false;
            int count = convert(out);
            if (m_limit > 0 && m_position + count > m_limit && m_position + count - m_limit < 4096)
            {
                count = static_cast<int>(qMax<qint64>(0, m_limit - m_position));
            }
            av_frame_unref(m_frame);
            if (count > 0)
            {
                m_position += count;
                return count;
            }
        }
        return 0;
    }

    int rate() const { return m_rate; }
    int channels() const { return m_channels; }
    const AVChannelLayout& layout() const { return m_layout; }
    bool hasVideo() const { return m_hasVideo; }
    AVFormatContext* format() const { return m_format; }
    const AVCodecContext* codec() const { return m_codec; }
    AVStream* stream() const { return m_format->streams[m_stream]; }
    // The song seemed to end because its drive stopped answering, not because it was over.
    bool readFailed() const { return m_format->pb && m_format->pb->error < 0; }

    double seconds() const // roughly, for progress and free space
    {
        if (stream()->duration > 0)
        {
            return stream()->duration * av_q2d(stream()->time_base);
        }
        return m_format->duration > 0 ? m_format->duration / static_cast<double>(AV_TIME_BASE) : 0.0;
    }

private:
    bool decodeFrame()
    {
        while (true)
        {
            const int received = avcodec_receive_frame(m_codec, m_frame);
            if (received == 0)
            {
                return true;
            }
            if (received == AVERROR_EOF || (m_ended && received == AVERROR(EAGAIN)))
            {
                return false;
            }
            if (received != AVERROR(EAGAIN))
            {
                continue; // a damaged frame: the player skips those too
            }
            if (av_read_frame(m_format, m_packet) < 0)
            {
                avcodec_send_packet(m_codec, nullptr);
                m_ended = true;
                continue;
            }
            if (m_packet->stream_index == m_stream)
            {
                avcodec_send_packet(m_codec, m_packet);
            }
            av_packet_unref(m_packet);
        }
    }

    int convert(std::vector<double>& out)
    {
        // A song can change format on the way (joined MP3s): everything becomes what it started as.
        if (!m_convert || m_inFormat != m_frame->format || m_inRate != m_frame->sample_rate
            || av_channel_layout_compare(&m_inLayout, &m_frame->ch_layout) != 0)
        {
            swr_free(&m_convert);
            m_inFormat = m_frame->format;
            m_inRate = m_frame->sample_rate;
            av_channel_layout_uninit(&m_inLayout);
            av_channel_layout_copy(&m_inLayout, &m_frame->ch_layout);
            const bool sameChannels = m_frame->ch_layout.nb_channels == m_channels;
            if (swr_alloc_set_opts2(&m_convert, &m_layout, AV_SAMPLE_FMT_DBL, m_rate,
                                    sameChannels ? &m_layout : &m_inLayout, static_cast<AVSampleFormat>(m_inFormat), m_inRate, 0,
                                    nullptr) < 0
                || swr_init(m_convert) < 0)
            {
                swr_free(&m_convert);
                return 0;
            }
        }
        const int room = swr_get_out_samples(m_convert, m_frame->nb_samples);
        out.resize(static_cast<size_t>(qMax(1, room)) * m_channels);
        uint8_t* planes[] = {reinterpret_cast<uint8_t*>(out.data())};
        return qMax(0, swr_convert(m_convert, planes, room, const_cast<const uint8_t**>(m_frame->extended_data), m_frame->nb_samples));
    }

    AVFormatContext* m_format = nullptr;
    AVCodecContext* m_codec = nullptr;
    AVPacket* m_packet = nullptr;
    AVFrame* m_frame = nullptr;
    SwrContext* m_convert = nullptr;
    AVChannelLayout m_layout{};
    AVChannelLayout m_inLayout{};
    int m_inFormat = -1;
    int m_inRate = 0;
    int m_stream = -1;
    int m_rate = 0;
    int m_channels = 0;
    bool m_hasVideo = false;
    bool m_haveFrame = false;
    bool m_ended = false;
    qint64 m_position = 0;
    qint64 m_limit = 0;
};

// What it's saved as

int LosslessBits(const SongReader& reader)
{
    const int raw = reader.codec()->bits_per_raw_sample;
    if (raw > 0)
    {
        return raw;
    }
    return av_get_bytes_per_sample(reader.codec()->sample_fmt) * 8;
}

// The MP3 bitrate at or just above the song's own, for the same sound and size. 320 when unknown.
int Mp3Bitrate(int originalKbps, int sampleRate)
{
    static const QVector<int> kMpeg1 = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    static const QVector<int> kMpeg2 = {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}; // 24 kHz and lower
    const QVector<int>& rates = sampleRate >= 32000 ? kMpeg1 : kMpeg2;
    if (originalKbps > 0)
    {
        for (int rate : rates)
        {
            if (rate * 1.02 >= originalKbps) // an average is a hair off the nominal rate
            {
                return rate;
            }
        }
    }
    return rates.last();
}

// 256 kbps, and no less than the song's own. A low-bitrate one (speech) needs less, plus some headroom
// because it's compressed a second time.
int AacBitrate(qint64 originalBitsPerSecond, int channels)
{
    const int original = static_cast<int>(originalBitsPerSecond / 1000);
    if (original > 0 && original * 2 < 256)
    {
        return qMax(original * 2, 64 * channels);
    }
    return qBound(256, original, 512);
}

EditFormat FormatFor(const QString& path, const SongReader& reader)
{
    EditFormat f;
    const QString suffix = QFileInfo(path).suffix().toLower();
    const QByteArray container = reader.format()->iformat->name;
    const AVCodecID codec = reader.stream()->codecpar->codec_id;
    const qint64 bitrate = reader.stream()->codecpar->bit_rate > 0 ? reader.stream()->codecpar->bit_rate : reader.format()->bit_rate;
    f.suffix = suffix;

    if (suffix == QLatin1String("mp3") && codec == AV_CODEC_ID_MP3)
    {
        // TagLib knows a variable-bitrate file's average.
#ifdef _WIN32
        TagLib::MPEG::File file(path.toStdWString().c_str());
#else
        TagLib::MPEG::File file(path.toUtf8().constData());
#endif
        const int kbps = file.isValid() && file.audioProperties() ? file.audioProperties()->bitrate() : static_cast<int>(bitrate / 1000);
        f.kind = EditFormat::Kind::Mp3;
        f.codecId = AV_CODEC_ID_MP3;
        f.bitrateKbps = Mp3Bitrate(kbps, reader.rate());
        f.canReplace = true;
        return f;
    }
    if (suffix == QLatin1String("flac") && container == "flac")
    {
        f.kind = EditFormat::Kind::Flac;
        f.codecId = AV_CODEC_ID_FLAC;
        f.bits = LosslessBits(reader);
        f.canReplace = true;
        return f;
    }
    if (suffix == QLatin1String("wav") && container == "wav")
    {
        f.kind = EditFormat::Kind::Wav;
        f.bits = LosslessBits(reader);
        const bool plain = codec == AV_CODEC_ID_PCM_U8 || codec == AV_CODEC_ID_PCM_S16LE || codec == AV_CODEC_ID_PCM_S24LE
            || codec == AV_CODEC_ID_PCM_S32LE || codec == AV_CODEC_ID_PCM_F32LE || codec == AV_CODEC_ID_PCM_F64LE;
        f.codecId = plain ? codec : AV_CODEC_ID_PCM_S16LE; // a WAV can hold compressed audio: that becomes plain
        f.bits = codec == AV_CODEC_ID_PCM_U8 ? 8 : codec == AV_CODEC_ID_PCM_S24LE ? 24 : codec == AV_CODEC_ID_PCM_S32LE ? 32 : 16;
        f.canReplace = true;
        return f;
    }
    if (suffix == QLatin1String("aac") && container == "aac")
    {
        f.kind = EditFormat::Kind::Aac;
        f.codecId = AV_CODEC_ID_AAC;
        f.bitrateKbps = AacBitrate(bitrate, reader.channels());
        f.canReplace = true;
        return f;
    }
    f.kind = EditFormat::Kind::M4a;
    if (container.contains("mp4") && !reader.hasVideo() // saving over a video would lose the picture
        && (suffix == QLatin1String("m4a") || suffix == QLatin1String("m4b") || suffix == QLatin1String("mp4")))
    {
        const bool lossless = codec == AV_CODEC_ID_ALAC && LosslessBits(reader) <= 24;
        f.canReplace = codec == AV_CODEC_ID_AAC || lossless;
        f.codecId = lossless ? AV_CODEC_ID_ALAC : AV_CODEC_ID_AAC;
        f.bits = lossless ? LosslessBits(reader) : 16;
    }
    else
    {
        f.codecId = AV_CODEC_ID_AAC;
    }
    if (!f.canReplace)
    {
        f.suffix = QStringLiteral("m4a");
    }
    f.bitrateKbps = AacBitrate(bitrate, reader.channels());
    return f;
}

// Writing

QString WriteError(int code)
{
    return code == AVERROR(ENOSPC) ? Tr("The disk is full.") : Tr("The file couldn't be written.");
}

class SongWriter
{
public:
    ~SongWriter()
    {
        swr_free(&m_resample);
        av_channel_layout_uninit(&m_inLayout);
        av_frame_free(&m_frame);
        av_packet_free(&m_packet);
        avcodec_free_context(&m_codec);
        if (m_format)
        {
            avio_closep(&m_format->pb);
            avformat_free_context(m_format);
        }
    }

    // `chapters` (ms on the edited timeline) go into MP4 files; `prefix` is written before the audio (an MP3's tag).
    QString open(const QString& path, const EditFormat& f, int rate, const AVChannelLayout& layout,
                 const QVector<QPair<qint64, QByteArray>>& chapters, qint64 lengthMs, const QByteArray& prefix)
    {
        const char* muxer = f.kind == EditFormat::Kind::Mp3 ? "mp3" : f.kind == EditFormat::Kind::Flac ? "flac"
            : f.kind == EditFormat::Kind::Wav ? "wav" : f.kind == EditFormat::Kind::Aac ? "adts"
            : f.suffix == QLatin1String("mp4") ? "mp4" : "ipod";
        const AVCodec* encoder = f.kind == EditFormat::Kind::Mp3 ? avcodec_find_encoder_by_name("libmp3lame")
                                                                 : avcodec_find_encoder(static_cast<AVCodecID>(f.codecId));
        const QByteArray name = path.toUtf8();
        if (!encoder || avformat_alloc_output_context2(&m_format, nullptr, muxer, name.constData()) < 0 || !m_format)
        {
            return Tr("This song's format can't be written.");
        }
        m_format->flags |= AVFMT_FLAG_BITEXACT; // no "encoded by" tags of FFmpeg's own

        m_bits = f.bits;
        m_inRate = rate;
        m_channels = layout.nb_channels;
        av_channel_layout_copy(&m_inLayout, &layout);
        m_codec = avcodec_alloc_context3(encoder);
        m_codec->sample_rate = rate;
        if (f.codecId == AV_CODEC_ID_AAC)
        {
            static const int kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
            if (std::find(std::begin(kRates), std::end(kRates), rate) == std::end(kRates))
            {
                m_codec->sample_rate = rate % 11025 == 0 ? 44100 : 48000;
            }
        }
        av_channel_layout_copy(&m_codec->ch_layout, &layout);
        m_codec->sample_fmt = sampleFormat(f);
        m_codec->time_base = AVRational{1, m_codec->sample_rate};
        if (f.bitrateKbps > 0 && f.codecId != AV_CODEC_ID_ALAC)
        {
            m_codec->bit_rate = f.bitrateKbps * 1000LL;
        }
        if (f.kind == EditFormat::Kind::Mp3)
        {
            m_codec->compression_level = 2; // LAME's near-best
        }
        else if (f.kind == EditFormat::Kind::Flac || f.codecId == AV_CODEC_ID_ALAC)
        {
            m_codec->bits_per_raw_sample = m_bits > 24 ? 32 : m_bits > 16 ? 24 : 16;
            m_codec->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL; // needed for 32-bit FLAC
        }
        if (m_format->oformat->flags & AVFMT_GLOBALHEADER)
        {
            m_codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        AVStream* stream = avformat_new_stream(m_format, nullptr);
        if (!stream || avcodec_open2(m_codec, encoder, nullptr) < 0 || avcodec_parameters_from_context(stream->codecpar, m_codec) < 0)
        {
            return Tr("This song's format can't be written.");
        }
        stream->time_base = m_codec->time_base;
        if (m_codec->sample_rate != rate
            && (swr_alloc_set_opts2(&m_resample, &m_inLayout, AV_SAMPLE_FMT_DBL, m_codec->sample_rate, &m_inLayout, AV_SAMPLE_FMT_DBL,
                                    rate, 0, nullptr) < 0
                || swr_init(m_resample) < 0))
        {
            return Tr("This song's format can't be written.");
        }

        for (int i = 0; i < chapters.size(); ++i)
        {
            auto* chapter = static_cast<AVChapter*>(av_mallocz(sizeof(AVChapter)));
            chapter->id = i;
            chapter->time_base = AVRational{1, 1000};
            chapter->start = chapters[i].first;
            chapter->end = i + 1 < chapters.size() ? chapters[i + 1].first : lengthMs;
            av_dict_set(&chapter->metadata, "title", chapters[i].second.constData(), 0);
            av_dynarray_add(&m_format->chapters, reinterpret_cast<int*>(&m_format->nb_chapters), chapter);
        }

        const int opened = avio_open(&m_format->pb, name.constData(), AVIO_FLAG_WRITE);
        if (opened < 0)
        {
            return WriteError(opened);
        }
        avio_write(m_format->pb, reinterpret_cast<const unsigned char*>(prefix.constData()), static_cast<int>(prefix.size()));
        AVDictionary* options = nullptr;
        av_dict_set(&options, "id3v2_version", "0", 0);       // MP3: the original's own tag is copied instead
        av_dict_set(&options, "rf64", "auto", 0);             // WAV: over 4 GB
        av_dict_set(&options, "movflags", "+faststart", 0);   // M4A: players can seek at once
        const int header = avformat_write_header(m_format, &options);
        av_dict_free(&options);
        if (header < 0)
        {
            return WriteError(header);
        }
        m_frame = av_frame_alloc();
        m_packet = av_packet_alloc();
        return QString();
    }

    QString write(const double* samples, int frames)
    {
        if (m_resample)
        {
            return resampleAndQueue(samples, frames);
        }
        m_waiting.insert(m_waiting.end(), samples, samples + static_cast<size_t>(frames) * m_channels);
        return encodeWaiting(false);
    }

    QString finish(const QByteArray& suffix)
    {
        if (m_resample)
        {
            const QString error = resampleAndQueue(nullptr, 0);
            if (!error.isEmpty())
            {
                return error;
            }
        }
        QString error = encodeWaiting(true);
        if (error.isEmpty())
        {
            error = encode(nullptr);
        }
        if (!error.isEmpty())
        {
            return error;
        }
        const int trailer = av_write_trailer(m_format);
        if (trailer < 0)
        {
            return WriteError(trailer);
        }
        avio_write(m_format->pb, reinterpret_cast<const unsigned char*>(suffix.constData()), static_cast<int>(suffix.size()));
        avio_flush(m_format->pb);
        const int state = m_format->pb->error;
        const int closed = avio_closep(&m_format->pb);
        return state < 0 ? WriteError(state) : closed < 0 ? WriteError(closed) : QString();
    }

    int rate() const { return m_codec->sample_rate; }

private:
    static AVSampleFormat sampleFormat(const EditFormat& f)
    {
        switch (f.codecId)
        {
            case AV_CODEC_ID_FLAC:      return f.bits > 16 ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_S16;
            case AV_CODEC_ID_ALAC:      return f.bits > 16 ? AV_SAMPLE_FMT_S32P : AV_SAMPLE_FMT_S16P;
            case AV_CODEC_ID_PCM_U8:    return AV_SAMPLE_FMT_U8;
            case AV_CODEC_ID_PCM_S16LE: return AV_SAMPLE_FMT_S16;
            case AV_CODEC_ID_PCM_S24LE:
            case AV_CODEC_ID_PCM_S32LE: return AV_SAMPLE_FMT_S32;
            case AV_CODEC_ID_PCM_F32LE: return AV_SAMPLE_FMT_FLT;
            case AV_CODEC_ID_PCM_F64LE: return AV_SAMPLE_FMT_DBL;
            default:                    return AV_SAMPLE_FMT_FLTP; // MP3 and AAC
        }
    }

    QString resampleAndQueue(const double* samples, int frames)
    {
        const int room = swr_get_out_samples(m_resample, frames) + 64;
        std::vector<double> out(static_cast<size_t>(room) * m_channels);
        uint8_t* planes[] = {reinterpret_cast<uint8_t*>(out.data())};
        const uint8_t* in[] = {reinterpret_cast<const uint8_t*>(samples)};
        const int made = swr_convert(m_resample, planes, room, samples ? in : nullptr, frames);
        if (made > 0)
        {
            m_waiting.insert(m_waiting.end(), out.begin(), out.begin() + static_cast<std::ptrdiff_t>(made) * m_channels);
        }
        return encodeWaiting(false);
    }

    // Encoders take fixed-size blocks; only the last one may be shorter.
    QString encodeWaiting(bool all)
    {
        const int block = m_codec->frame_size > 0 ? m_codec->frame_size : 4096;
        size_t used = 0;
        const size_t total = m_waiting.size() / m_channels;
        while (total - used >= static_cast<size_t>(block) || (all && used < total))
        {
            const int count = static_cast<int>(qMin<size_t>(block, total - used));
            m_frame->nb_samples = count;
            m_frame->format = m_codec->sample_fmt;
            m_frame->sample_rate = m_codec->sample_rate;
            av_channel_layout_copy(&m_frame->ch_layout, &m_codec->ch_layout);
            if (av_frame_get_buffer(m_frame, 0) < 0)
            {
                return Tr("There isn't enough memory.");
            }
            fill(m_waiting.data() + used * m_channels, count);
            m_frame->pts = m_written;
            m_written += count;
            used += count;
            const QString error = encode(m_frame);
            av_frame_unref(m_frame);
            if (!error.isEmpty())
            {
                return error;
            }
        }
        m_waiting.erase(m_waiting.begin(), m_waiting.begin() + static_cast<std::ptrdiff_t>(used * m_channels));
        return QString();
    }

    // Loud samples are clipped, never wrapped (a float WAV has room above full scale).
    void fill(const double* samples, int count)
    {
        const bool planar = av_sample_fmt_is_planar(m_codec->sample_fmt);
        const int bits = m_codec->sample_fmt == AV_SAMPLE_FMT_U8 ? 8 : m_codec->sample_fmt == AV_SAMPLE_FMT_S16
                || m_codec->sample_fmt == AV_SAMPLE_FMT_S16P ? 16 : m_bits > 24 ? 32 : 24;
        const double scale = std::ldexp(1.0, bits - 1);
        for (int c = 0; c < m_channels; ++c)
        {
            uint8_t* plane = m_frame->extended_data[planar ? c : 0];
            const int step = planar ? 1 : m_channels;
            const int first = planar ? 0 : c;
            for (int i = 0; i < count; ++i)
            {
                const double s = samples[static_cast<size_t>(i) * m_channels + c];
                const int at = i * step + first;
                switch (m_codec->sample_fmt)
                {
                    case AV_SAMPLE_FMT_FLTP: reinterpret_cast<float*>(plane)[at] = static_cast<float>(qBound(-1.0, s, 1.0)); break;
                    case AV_SAMPLE_FMT_FLT:  reinterpret_cast<float*>(plane)[at] = static_cast<float>(s); break;
                    case AV_SAMPLE_FMT_DBL:  reinterpret_cast<double*>(plane)[at] = s; break;
                    default:
                    {
                        const qint64 v = qBound(-static_cast<qint64>(scale), static_cast<qint64>(std::llrint(s * scale)),
                                                static_cast<qint64>(scale) - 1);
                        if (bits == 8)
                        {
                            plane[at] = static_cast<uint8_t>(v + 128);
                        }
                        else if (bits == 16)
                        {
                            reinterpret_cast<int16_t*>(plane)[at] = static_cast<int16_t>(v);
                        }
                        else
                        {
                            reinterpret_cast<int32_t*>(plane)[at] = static_cast<int32_t>(v * (qint64(1) << (32 - bits)));
                        }
                    }
                }
            }
        }
    }

    QString encode(AVFrame* frame) // null: whatever the encoder still holds
    {
        if (avcodec_send_frame(m_codec, frame) < 0)
        {
            return Tr("The song couldn't be encoded.");
        }
        while (true)
        {
            const int got = avcodec_receive_packet(m_codec, m_packet);
            if (got == AVERROR(EAGAIN) || got == AVERROR_EOF)
            {
                return QString();
            }
            if (got < 0)
            {
                return Tr("The song couldn't be encoded.");
            }
            m_packet->stream_index = 0;
            av_packet_rescale_ts(m_packet, m_codec->time_base, m_format->streams[0]->time_base);
            const int wrote = av_interleaved_write_frame(m_format, m_packet);
            if (wrote < 0 || m_format->pb->error < 0)
            {
                return WriteError(wrote < 0 ? wrote : m_format->pb->error);
            }
        }
    }

    AVFormatContext* m_format = nullptr;
    AVCodecContext* m_codec = nullptr;
    SwrContext* m_resample = nullptr;
    AVFrame* m_frame = nullptr;
    AVPacket* m_packet = nullptr;
    AVChannelLayout m_inLayout{};
    int m_inRate = 0;
    int m_channels = 0;
    int m_bits = 16;
    qint64 m_written = 0;
    std::vector<double> m_waiting;
};

// Tags

#ifdef _WIN32
std::wstring TagPath(const QString& path) { return path.toStdWString(); }
#else
std::string TagPath(const QString& path) { return path.toStdString(); }
#endif

// The ID3v2 tag(s) an MP3 starts with, byte for byte: every frame survives, whatever it is.
QByteArray LeadingId3(QFile& file)
{
    qint64 size = 0;
    while (file.seek(size))
    {
        const QByteArray head = file.read(10);
        if (head.size() < 10 || !head.startsWith("ID3"))
        {
            break;
        }
        const auto b = [&head](int i) { return static_cast<qint64>(head[i] & 0x7F); };
        const qint64 next = size + 10 + (b(6) << 21 | b(7) << 14 | b(8) << 7 | b(9)) + ((head[5] & 0x10) ? 10 : 0);
        if (next > file.size())
        {
            break;
        }
        size = next;
    }
    file.seek(0);
    return file.read(size);
}

// The APE and ID3v1 tags at an MP3's end.
QByteArray TrailingTags(QFile& file)
{
    qint64 start = file.size();
    if (start >= 128 && file.seek(start - 128) && file.read(3) == "TAG")
    {
        start -= 128;
    }
    if (start >= 32 && file.seek(start - 32))
    {
        const QByteArray footer = file.read(32);
        if (footer.startsWith("APETAGEX"))
        {
            const auto number = [&footer](int at) {
                quint32 v = 0;
                for (int i = 3; i >= 0; --i)
                {
                    v = v << 8 | static_cast<quint8>(footer[at + i]);
                }
                return v;
            };
            const qint64 size = static_cast<qint64>(number(12)) + ((number(20) & 0x80000000u) ? 32 : 0);
            if (size <= start)
            {
                start -= size;
            }
        }
    }
    file.seek(start);
    return file.readAll();
}

// Updates what an ID3 tag says about the audio's length and chapter times.
bool UpdateId3Timing(const QString& path, const EditSource& source, const AudioEdit& edit)
{
    using namespace TagLib;
    MPEG::File file(TagPath(path).c_str());
    if (!file.isValid() || !file.hasID3v2Tag())
    {
        return true;
    }
    ID3v2::Tag* tag = file.ID3v2Tag();
    bool changed = false;
    const auto moved = [&](unsigned int ms) { return static_cast<unsigned int>(source.toMs(edit.fromSource(source.fromMs(ms)))); };
    const ID3v2::FrameList frames = tag->frameList(); // a copy: frames are removed on the way
    for (ID3v2::Frame* frame : frames)
    {
        if (frame->frameID() == "TLEN")
        {
            frame->setText(String::number(static_cast<int>(source.toMs(edit.length()))));
            changed = true;
        }
        else if (auto* chapter = dynamic_cast<ID3v2::ChapterFrame*>(frame))
        {
            const unsigned int start = moved(chapter->startTime());
            const unsigned int end = moved(chapter->endTime());
            changed = true;
            if (end > start)
            {
                chapter->setStartTime(start);
                chapter->setEndTime(end);
                chapter->setStartOffset(0xFFFFFFFFu); // "use the times"
                chapter->setEndOffset(0xFFFFFFFFu);
                continue;
            }
            const ByteVector id = chapter->elementID();
            for (ID3v2::Frame* contents : tag->frameList("CTOC"))
            {
                if (auto* table = dynamic_cast<ID3v2::TableOfContentsFrame*>(contents))
                {
                    table->removeChildElement(id);
                }
            }
            tag->removeFrame(frame);
        }
        else if (auto* comment = dynamic_cast<ID3v2::CommentsFrame*>(frame); comment && comment->description() == "iTunSMPB")
        {
            tag->removeFrame(frame); // iTunes' count of the old file's samples
            changed = true;
        }
    }
    return !changed
        || file.save(MPEG::File::ID3v2, File::StripNone, tag->header()->majorVersion() == 3 ? ID3v2::v3 : ID3v2::v4, File::DoNotDuplicate);
}

// A WAV's other chunks (its ID3 and INFO tags, broadcast info...), copied as they are.
class WavFile : public TagLib::RIFF::WAV::File
{
public:
    explicit WavFile(const QString& path) : TagLib::RIFF::WAV::File(TagPath(path).c_str()) {}

    int copyChunksFrom(WavFile& other)
    {
        int copied = 0;
        for (unsigned int i = 0; i < other.chunkCount(); ++i)
        {
            const TagLib::ByteVector name = other.chunkName(i);
            // Skips the audio itself and what points at places in it.
            static const char* const kSkipped[] = {"fmt ", "data", "fact", "PEAK", "ds64", "JUNK", "junk", "PAD ", "cue ", "smpl", "plst", "FLLR"};
            if (std::any_of(std::begin(kSkipped), std::end(kSkipped), [&name](const char* s) { return name == s; }))
            {
                continue;
            }
            const TagLib::ByteVector data = other.chunkData(i);
            if (name == "LIST" && !data.startsWith("INFO"))
            {
                continue;
            }
            setChunkData(name, data, true);
            ++copied;
        }
        return copied;
    }
};

bool IsTimingKey(const TagLib::String& key)
{
    return key == "LENGTH" || key.upper().find("ITUNSMPB") >= 0;
}

// Copies the original's tags and cover (MP3 and AAC got theirs while writing), then checks they're there.
bool CopyTags(const QString& original, const QString& rendered, const EditSource& source, const AudioEdit& edit)
{
    using namespace TagLib;
    const auto from = TagPath(original);
    const auto to = TagPath(rendered);
    const EditFormat& format = source.format();
    const bool sameFormat = format.canReplace;
    unsigned int movedPictures = 0; // covers kept in an unusual place, now where a FLAC's belong

    if (sameFormat && (format.kind == EditFormat::Kind::Mp3 || format.kind == EditFormat::Kind::Aac))
    {
        if (!UpdateId3Timing(rendered, source, edit))
        {
            return false;
        }
    }
    else if (sameFormat && format.kind == EditFormat::Kind::Flac)
    {
        FLAC::File in(from.c_str());
        FLAC::File out(to.c_str());
        if (!in.isValid() || !out.isValid())
        {
            return false;
        }
        if (in.hasXiphComment() && !in.xiphComment()->isEmpty())
        {
            const Ogg::FieldListMap fields = in.xiphComment()->fieldListMap();
            for (const auto& [key, values] : fields)
            {
                out.xiphComment(true)->removeFields(key); // FFmpeg writes the channel layout itself for surround
                for (const String& value : values)
                {
                    out.xiphComment(true)->addField(key, value, false);
                }
            }
        }
        else
        {
            out.setProperties(in.properties()); // tagged with ID3 only
        }
        // The player also reads what only an ID3 tag has, and pictures inside either tag.
        if (in.hasID3v2Tag())
        {
            for (const auto& [key, values] : in.ID3v2Tag()->properties())
            {
                if (IsTimingKey(key) || out.xiphComment(true)->contains(key))
                {
                    continue;
                }
                for (const String& value : values)
                {
                    out.xiphComment(true)->addField(key, value, false);
                }
            }
        }
        for (FLAC::Picture* picture : in.pictureList())
        {
            out.addPicture(new FLAC::Picture(picture->render()));
        }
        if (in.hasXiphComment())
        {
            for (FLAC::Picture* picture : in.xiphComment()->pictureList())
            {
                out.addPicture(new FLAC::Picture(picture->render()));
                ++movedPictures;
            }
        }
        if (out.pictureList().isEmpty() && in.hasID3v2Tag())
        {
            for (ID3v2::Frame* frame : in.ID3v2Tag()->frameList("APIC"))
            {
                if (const auto* old = dynamic_cast<ID3v2::AttachedPictureFrame*>(frame))
                {
                    auto* picture = new FLAC::Picture();
                    picture->setData(old->picture());
                    picture->setMimeType(old->mimeType());
                    picture->setDescription(old->description());
                    picture->setType(static_cast<FLAC::Picture::Type>(old->type())); // the same numbers in both
                    out.addPicture(picture);
                    ++movedPictures;
                }
            }
        }
        if (!out.save())
        {
            return false;
        }
    }
    else if (sameFormat && format.kind == EditFormat::Kind::M4a)
    {
        MP4::File in(from.c_str());
        MP4::File out(to.c_str());
        if (!in.isValid() || !out.isValid() || !in.tag() || !out.tag())
        {
            return false;
        }
        for (const auto& [key, item] : in.tag()->itemMap())
        {
            if (key.upper().find("ITUNSMPB") < 0) // iTunes' count of the old file's samples: players would trim by it
            {
                out.tag()->setItem(key, item);
            }
        }
        if (!out.save())
        {
            return false;
        }
    }
    else if (sameFormat)
    {
        WavFile in(original);
        WavFile out(rendered);
        if (!in.isValid() || !out.isValid())
        {
            return false;
        }
        out.copyChunksFrom(in);
    }
    else
    {
        // Another format: only what both have a place for.
        FileRef in(from.c_str());
        MP4::File out(to.c_str());
        if (!out.isValid() || !out.tag())
        {
            return false;
        }
        if (in.isNull() || !in.tag())
        {
            return true; // no tags TagLib can read
        }
        out.setProperties(in.file()->properties());
        const List<VariantMap> pictures = in.file()->complexProperties("PICTURE");
        if (!pictures.isEmpty())
        {
            out.setComplexProperties("PICTURE", pictures);
        }
        return out.save() && out.tag()->title() == in.tag()->title() && out.tag()->artist() == in.tag()->artist();
    }

    const auto open = [&format](const auto& path) -> std::unique_ptr<File> {
        switch (format.kind)
        {
            case EditFormat::Kind::Flac: return std::make_unique<FLAC::File>(path.c_str());
            case EditFormat::Kind::Wav:  return std::make_unique<RIFF::WAV::File>(path.c_str());
            case EditFormat::Kind::M4a:  return std::make_unique<MP4::File>(path.c_str());
            default:                     return std::make_unique<MPEG::File>(path.c_str());
        }
    };
    const std::unique_ptr<File> before = open(from);
    const std::unique_ptr<File> after = open(to);
    if (!after->isValid())
    {
        return false;
    }
    const PropertyMap old = before->properties();
    const PropertyMap now = after->properties();
    for (const auto& [key, values] : old)
    {
        if (!IsTimingKey(key) && now.value(key) != values)
        {
            return false;
        }
    }
    const List<VariantMap> oldPictures = before->complexProperties("PICTURE");
    const List<VariantMap> newPictures = after->complexProperties("PICTURE");
    if (oldPictures.size() + movedPictures != newPictures.size())
    {
        return false;
    }
    return oldPictures.isEmpty() || oldPictures.front().value("data") == newPictures.front().value("data");
}

// Flushes the file from Windows' cache to the disk before it replaces anything.
void FlushToDisk(const QString& path)
{
    QFile file(path);
    if (file.open(QIODevice::ReadWrite))
    {
#ifdef _WIN32
        FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(file.handle())));
#endif
    }
}

// "<song>.1a2b3c4d.afedit": a name a library scan won't pick up and a later save can clean up after a crash.
QString NewWorkFile(const QString& folder, const QString& original)
{
    // Left by a crash during an earlier save of this song. A newer one may still be in use.
    const QDateTime yesterday = QDateTime::currentDateTime().addDays(-1);
    const QString name = QFileInfo(original).fileName().left(120);
    static const QRegularExpression ending(QStringLiteral(R"(^\.[0-9a-f]{8}\.afedit$)"));
    for (const QFileInfo& old : QDir(folder).entryInfoList({QStringLiteral("*.afedit")}, QDir::Files))
    {
        if (old.fileName().startsWith(name) && ending.match(old.fileName().mid(name.size())).hasMatch() && old.lastModified() < yesterday)
        {
            QFile::remove(old.filePath());
        }
    }
    for (int attempt = 0; attempt < 8; ++attempt)
    {
        const QString path = QDir(folder).filePath(QStringLiteral("%1.%2.afedit").arg(name,
                                   QStringLiteral("%1").arg(QRandomGenerator::global()->generate(), 8, 16, QLatin1Char('0'))));
        QFile file(path);
        if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        {
            return path;
        }
    }
    return QString();
}

}

// EditSource

void EditSource::addPeaks(const double* samples, int frames, int channels)
{
    for (int i = 0; i < frames; ++i)
    {
        for (int c = 0; c < channels; ++c)
        {
            m_peakSoFar = qMax(m_peakSoFar, static_cast<float>(std::abs(*samples++)));
        }
        if (++m_framesInPeak == kPeakFrames)
        {
            m_peaks << m_peakSoFar;
            m_peakSoFar = 0.0f;
            m_framesInPeak = 0;
        }
    }
}

static constexpr int kCoarse = 64;

void EditSource::finishPeaks()
{
    if (m_framesInPeak > 0)
    {
        m_peaks << m_peakSoFar;
    }
    for (int i = 0; i < m_peaks.size(); i += kCoarse)
    {
        m_coarsePeaks << *std::max_element(m_peaks.begin() + i, m_peaks.begin() + qMin<qsizetype>(i + kCoarse, m_peaks.size()));
    }
}

std::shared_ptr<EditSource> EditSource::open(const QString& path, const std::function<void(double)>& progress,
                                             const std::atomic<bool>& cancelled, QString* error)
{
    error->clear();
    // Left behind by a crash. Copies of songs being edited right now are in use, so they can't be deleted.
    QDir temp(QDir::tempPath());
    for (const QString& name : temp.entryList({QStringLiteral("Dusktune-edit-*.pcm"), QStringLiteral("AudioForge-edit-*.pcm")}, QDir::Files))
    {
        temp.remove(name);
    }

    SongReader reader;
    if (!reader.open(path))
    {
        *error = Tr("Couldn't open this song for editing.");
        return nullptr;
    }
    std::shared_ptr<EditSource> source(new EditSource());
    const QFileInfo file(path);
    source->m_path = path;
    source->m_fileSize = file.size();
    source->m_fileModifiedMs = file.lastModified().toMSecsSinceEpoch();
    source->m_format = FormatFor(path, reader);
    source->m_sampleRate = reader.rate();
    source->m_fileChannels = reader.channels();
    source->m_channels = qMin(2, reader.channels());

    const QString noSpace = Tr("There isn't enough free space on this PC's system drive to open this song for editing.");
    const double seconds = reader.seconds();
    const qint64 expected = static_cast<qint64>(seconds * source->m_sampleRate) * source->m_channels * 2;
    const qint64 available = QStorageInfo(temp.absolutePath()).bytesAvailable();
    if (available >= 0 && expected > available)
    {
        *error = noSpace;
        return nullptr;
    }
    source->m_pcm.setFileTemplate(temp.filePath(QStringLiteral("Dusktune-edit-XXXXXX.pcm")));
    if (!source->m_pcm.open())
    {
        *error = noSpace;
        return nullptr;
    }

    // More than two channels are mixed down to listen to.
    SwrContext* mix = nullptr;
    if (reader.channels() > 2)
    {
        AVChannelLayout stereo;
        av_channel_layout_default(&stereo, 2);
        if (swr_alloc_set_opts2(&mix, &stereo, AV_SAMPLE_FMT_DBL, reader.rate(), &reader.layout(), AV_SAMPLE_FMT_DBL, reader.rate(), 0,
                                nullptr) < 0
            || swr_init(mix) < 0)
        {
            swr_free(&mix);
            *error = Tr("Couldn't open this song for editing.");
            return nullptr;
        }
    }

    std::vector<double> block;
    std::vector<double> mixed;
    std::vector<qint16> pcm;
    int blocks = 0;
    while (const int count = reader.next(block))
    {
        if (cancelled.load())
        {
            swr_free(&mix);
            return nullptr;
        }
        source->addPeaks(block.data(), count, reader.channels());
        const double* listen = block.data();
        if (mix)
        {
            mixed.resize(static_cast<size_t>(count) * 2);
            uint8_t* out[] = {reinterpret_cast<uint8_t*>(mixed.data())};
            const uint8_t* in[] = {reinterpret_cast<const uint8_t*>(block.data())};
            swr_convert(mix, out, count, in, count);
            listen = mixed.data();
        }
        pcm.resize(static_cast<size_t>(count) * source->m_channels);
        for (size_t i = 0; i < pcm.size(); ++i)
        {
            pcm[i] = static_cast<qint16>(qBound(-32768L, std::lrint(listen[i] * 32768.0), 32767L));
        }
        const qint64 bytes = static_cast<qint64>(pcm.size() * sizeof(qint16));
        if (source->m_pcm.write(reinterpret_cast<const char*>(pcm.data()), bytes) != bytes)
        {
            swr_free(&mix);
            *error = noSpace;
            return nullptr;
        }
        source->m_frames += count;
        if (progress && ++blocks % 64 == 0 && seconds > 0)
        {
            progress(qMin(1.0, source->m_frames / (seconds * source->m_sampleRate)));
        }
    }
    swr_free(&mix);
    source->finishPeaks();
    if (source->m_frames == 0 || reader.readFailed()) // half a song must never be saved over the whole one
    {
        *error = Tr("Couldn't open this song for editing.");
        return nullptr;
    }
    if (!source->m_pcm.flush())
    {
        *error = noSpace;
        return nullptr;
    }
    source->m_samples = reinterpret_cast<const qint16*>(source->m_pcm.map(0, source->m_frames * source->m_channels * 2));
    if (!source->m_samples)
    {
        *error = Tr("Couldn't open this song for editing.");
        return nullptr;
    }
    return source;
}

float EditSource::peakBetween(qint64 from, qint64 to) const
{
    qsizetype first = from / kPeakFrames;
    const qsizetype last = qMin<qsizetype>((to - 1) / kPeakFrames, m_peaks.size() - 1);
    float peak = 0.0f;
    while (first <= last)
    {
        if (first % kCoarse == 0 && first + kCoarse - 1 <= last)
        {
            peak = qMax(peak, m_coarsePeaks[first / kCoarse]);
            first += kCoarse;
        }
        else
        {
            peak = qMax(peak, m_peaks[first++]);
        }
    }
    return peak;
}

float EditSource::peakOf(const AudioEdit& edit) const
{
    float peak = 0.0f;
    for (const EditSpan& span : edit.spans)
    {
        peak = qMax(peak, peakBetween(span.start, span.end));
    }
    return peak;
}

QVector<float> EditSource::levels(const AudioEdit& edit, qint64 from, qint64 to, int count) const
{
    QVector<float> result(qMax(0, count), 0.0f);
    if (count <= 0 || to <= from)
    {
        return result;
    }
    const double perBar = static_cast<double>(to - from) / count;
    const bool close = perBar < kPeakFrames * 2; // closer in than the peaks go, so read the samples
    int spanIndex = 0;
    qint64 spanAt = 0; // where that part starts on the edited timeline
    for (int i = 0; i < count; ++i)
    {
        qint64 at = from + static_cast<qint64>(i * perBar);
        const qint64 end = qMax(at + 1, from + static_cast<qint64>((i + 1) * perBar));
        float level = 0.0f;
        while (at < end && spanIndex < edit.spans.size())
        {
            const EditSpan& span = edit.spans[spanIndex];
            const qint64 spanEnd = spanAt + span.length();
            if (at >= spanEnd)
            {
                spanAt = spanEnd;
                ++spanIndex;
                continue;
            }
            const qint64 stop = qMin(end, spanEnd);
            const qint64 first = span.start + (at - spanAt);
            const qint64 last = span.start + (stop - spanAt);
            if (close)
            {
                int loudest = 0;
                for (qint64 s = first * m_channels; s < last * m_channels; ++s)
                {
                    loudest = qMax(loudest, std::abs(static_cast<int>(m_samples[s])));
                }
                level = qMax(level, loudest / 32768.0f);
            }
            else
            {
                level = qMax(level, peakBetween(first, last));
            }
            at = stop;
        }
        result[i] = level;
    }
    return result;
}

bool EditSource::fileUnchanged() const
{
    const QFileInfo file(m_path);
    return file.exists() && file.size() == m_fileSize && file.lastModified().toMSecsSinceEpoch() == m_fileModifiedMs;
}

// Saving

namespace {

// What writing a song returns when cancelled; empty = done, anything else = what went wrong.
const QString kCancelled = QStringLiteral("-");

QString Render(const EditSource& source, const AudioEdit& edit, const QString& out, const std::function<void(double)>& progress,
               const std::atomic<bool>& cancelled)
{
    constexpr double kWriteShare = 0.8; // of the progress bar; the rest is reading it back
    const EditFormat& format = source.format();
    SongReader reader;
    if (!reader.open(source.path()) || reader.rate() != source.sampleRate() || reader.channels() != source.fileChannels())
    {
        return Tr("The song's file can't be read any more.");
    }

    // An MP3's tags are at its ends and go into the new file as they are.
    QByteArray leading;
    QByteArray trailing;
    if (format.kind == EditFormat::Kind::Mp3 || format.kind == EditFormat::Kind::Aac)
    {
        QFile original(source.path());
        if (!original.open(QIODevice::ReadOnly))
        {
            return Tr("The song's file can't be read any more.");
        }
        leading = LeadingId3(original);
        trailing = TrailingTags(original);
    }

    // Chapters move with the audio; one inside a cut is gone.
    QVector<QPair<qint64, QByteArray>> chapters;
    const qint64 length = edit.length();
    if (format.kind == EditFormat::Kind::M4a)
    {
        for (unsigned int i = 0; i < reader.format()->nb_chapters; ++i)
        {
            const AVChapter* chapter = reader.format()->chapters[i];
            const AVRational perFrame{1, source.sampleRate()};
            const qint64 start = edit.fromSource(av_rescale_q(chapter->start, chapter->time_base, perFrame));
            const qint64 end = edit.fromSource(av_rescale_q(chapter->end, chapter->time_base, perFrame));
            if (end > start && start < length)
            {
                const AVDictionaryEntry* title = av_dict_get(chapter->metadata, "title", nullptr, 0);
                chapters << qMakePair(source.toMs(start), QByteArray(title ? title->value : ""));
            }
        }
    }

    int writtenRate = 0;
    {
        SongWriter writer;
        QString error = writer.open(out, format, reader.rate(), reader.layout(), chapters, source.toMs(length), leading);
        if (!error.isEmpty())
        {
            return error;
        }
        writtenRate = writer.rate();
        const double gain = std::pow(10.0, edit.gainDb / 20.0);
        const int channels = reader.channels();
        const qint64 sourceEnd = edit.spans.last().end;
        std::vector<double> block;
        qint64 position = 0; // in the original
        int spanIndex = 0;
        int blocks = 0;
        while (position < sourceEnd)
        {
            if (cancelled.load())
            {
                return kCancelled;
            }
            const int count = reader.next(block);
            if (count == 0)
            {
                return Tr("The song's file can't be read any more."); // it ended sooner than when it was opened
            }
            if (edit.gainDb != 0.0f)
            {
                for (size_t i = 0; i < static_cast<size_t>(count) * channels; ++i)
                {
                    block[i] *= gain;
                }
            }
            const qint64 blockEnd = position + count;
            while (spanIndex < edit.spans.size())
            {
                const EditSpan& span = edit.spans[spanIndex];
                const qint64 from = qMax(position, span.start);
                const qint64 to = qMin(blockEnd, span.end);
                if (to > from)
                {
                    error = writer.write(block.data() + (from - position) * channels, static_cast<int>(to - from));
                    if (!error.isEmpty())
                    {
                        return error;
                    }
                }
                if (span.end > blockEnd)
                {
                    break; // carries on in the next block
                }
                ++spanIndex;
            }
            position = blockEnd;
            if (progress && ++blocks % 32 == 0)
            {
                progress(kWriteShare * position / sourceEnd);
            }
        }
        error = writer.finish(trailing);
        if (!error.isEmpty())
        {
            return error;
        }
    }

    if (!CopyTags(source.path(), out, source, edit))
    {
        return Tr("The song's tags and cover couldn't be kept.");
    }

    // Only a file that plays from start to end counts as saved.
    SongReader check;
    if (!check.open(out) || check.rate() != writtenRate || check.channels() != source.fileChannels())
    {
        return Tr("The new file couldn't be read back.");
    }
    const qint64 expected = av_rescale(length, writtenRate, source.sampleRate());
    std::vector<double> block;
    qint64 got = 0;
    int blocks = 0;
    while (const int count = check.next(block))
    {
        got += count;
        if (cancelled.load())
        {
            return kCancelled;
        }
        if (progress && ++blocks % 32 == 0)
        {
            progress(kWriteShare + (1.0 - kWriteShare) * qMin(1.0, static_cast<double>(got) / qMax<qint64>(1, expected)));
        }
    }
    const bool lossy = format.kind == EditFormat::Kind::Mp3 || format.codecId == AV_CODEC_ID_AAC;
    if (std::abs(got - expected) > (lossy ? 4608 : 0)) // lossy formats store whole blocks
    {
        return Tr("The new file couldn't be read back.");
    }
    FlushToDisk(out);
    return QString();
}

}

QString RenderEditedSong(const EditSource& source, const AudioEdit& edit, const QString& folder,
                         const std::function<void(double)>& progress, const std::atomic<bool>& cancelled, QString* error)
{
    error->clear();
    if (edit.length() <= 0)
    {
        *error = Tr("There's nothing left to save.");
        return QString();
    }
    if (!source.fileUnchanged())
    {
        *error = Tr("The song's file was changed by something else. Close the editor and open the song again.");
        return QString();
    }
    const QString out = NewWorkFile(folder, source.path());
    if (out.isEmpty())
    {
        *error = Tr("Dusktune can't write in this folder: %1").arg(QDir::toNativeSeparators(folder));
        return QString();
    }
    const QString problem = Render(source, edit, out, progress, cancelled);
    if (problem.isEmpty() && !cancelled.load())
    {
        return out;
    }
    QFile::remove(out);
    if (!problem.isEmpty() && problem != kCancelled)
    {
        *error = problem;
        ErrorReporter::logOnly(QStringLiteral("Saving the edit of %1: %2").arg(source.path(), problem));
    }
    return QString();
}

bool ReplaceWithEditedSong(const QString& rendered, const QString& original, QString* error)
{
    error->clear();
    const QFileInfo info(original);
    const QString target = info.isSymLink() ? info.symLinkTarget() : info.absoluteFilePath();
    const QString backup = rendered.chopped(7) + QStringLiteral(".afbackup"); // next to it, same random name
    const qint64 newSize = QFileInfo(rendered).size();
    const qint64 oldSize = info.size();
    const auto fail = [&](const QString& why) {
        // Whatever happened, first put the song back where it was.
        if (QFile::exists(backup))
        {
            const bool originalInPlace = QFile::exists(target) && QFileInfo(target).size() == oldSize;
            if (!originalInPlace)
            {
                QFile::remove(target);
                if (!QFile::rename(backup, target))
                {
                    *error = Tr("The original song couldn't be put back. It's safe here: %1").arg(QDir::toNativeSeparators(backup));
                    ErrorReporter::logOnly(*error);
                    return false;
                }
            }
        }
        QFile::remove(rendered);
        *error = why;
        ErrorReporter::logOnly(QStringLiteral("Replacing %1: %2").arg(original, why));
        return false;
    };
    if (!info.exists() || newSize <= 0)
    {
        return fail(Tr("The song's file can't be read any more."));
    }

#ifdef _WIN32
    // Swaps in one step and keeps the song's creation date (Recently added) and permissions.
    // A virus scanner or Explorer can hold the file for a moment, so it's tried for two seconds.
    const std::wstring targetW = QDir::toNativeSeparators(target).toStdWString();
    const std::wstring renderedW = QDir::toNativeSeparators(rendered).toStdWString();
    const std::wstring backupW = QDir::toNativeSeparators(backup).toStdWString();
    DWORD code = 0;
    for (int attempt = 0; attempt < 20; ++attempt)
    {
        if (ReplaceFileW(targetW.c_str(), renderedW.c_str(), backupW.c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr))
        {
            code = 0;
            break;
        }
        code = GetLastError();
        if (code != ERROR_SHARING_VIOLATION && code != ERROR_UNABLE_TO_REMOVE_REPLACED && code != ERROR_LOCK_VIOLATION)
        {
            break;
        }
        Sleep(100);
    }
    if (code == ERROR_SHARING_VIOLATION || code == ERROR_UNABLE_TO_REMOVE_REPLACED || code == ERROR_LOCK_VIOLATION)
    {
        return fail(Tr("Another program is using the song's file."));
    }
    if (code == ERROR_ACCESS_DENIED || code == ERROR_WRITE_PROTECT)
    {
        return fail(Tr("The song's file is read-only, or Windows doesn't let Dusktune change it."));
    }
    const bool swapped = code == 0;
    if (!swapped && !QFile::exists(target) && QFile::exists(backup) && !QFile::rename(backup, target))
    {
        return fail(Tr("The file couldn't be written."));
    }
#else
    const bool swapped = false;
#endif
    // Some network drives can't swap in one step: move the original aside, then the new one in.
    if (!swapped && (!QFile::rename(target, backup) || !QFile::rename(rendered, target)))
    {
        return fail(Tr("The file couldn't be written."));
    }

    if (QFileInfo(target).size() != newSize)
    {
        return fail(Tr("The file couldn't be written."));
    }
    QFile::remove(backup);
    return true;
}

QString KeepAsEditedCopy(const QString& rendered, const QString& original, const QString& suffix, QString* error)
{
    error->clear();
    const QDir folder = QFileInfo(rendered).dir();
    const QString base = QFileInfo(original).completeBaseName();
    for (int n = 1; n < 1000; ++n)
    {
        const QString name = n == 1 ? QStringLiteral("%1 (edited).%2").arg(base, suffix)
                                    : QStringLiteral("%1 (edited %2).%3").arg(base, QString::number(n), suffix);
        const QString path = folder.filePath(name);
        if (!QFile::exists(path) && QFile::rename(rendered, path))
        {
            return path;
        }
        if (!QFile::exists(path))
        {
            break; // the name isn't the problem
        }
    }
    QFile::remove(rendered);
    *error = Tr("The file couldn't be written.");
    return QString();
}

}
