#include "dusktune/track_metadata.hpp"
#include "dusktune/ffmpeg_audio.hpp"

#include <QFileInfo>
#include <QDateTime>
#include <QDir>
#include <QFile>

#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/audioproperties.h>
#include <taglib/mpegfile.h>
#include <taglib/id3v2tag.h>
#include <taglib/attachedpictureframe.h>
#include <taglib/mp4file.h>
#include <taglib/mp4tag.h>
#include <taglib/mp4coverart.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>
#include <taglib/xiphcomment.h>
#include <taglib/wavfile.h>
#include <taglib/tpropertymap.h>

namespace dusktune {

// The same names VLC and Explorer look for.
static QByteArray ReadFolderCoverArt(const QString& filePath)
{
    static const QStringList candidateNames = {
        "cover.jpg", "cover.jpeg", "cover.png",
        "folder.jpg", "folder.jpeg", "folder.png",
        "album.jpg", "album.jpeg", "album.png",
        "front.jpg", "front.jpeg", "front.png"
    };

    QDir dir = QFileInfo(filePath).dir();
    QStringList existingFiles = dir.entryList(QDir::Files);

    for (const QString& candidate : candidateNames)
    {
        for (const QString& existingName : existingFiles)
        {
            if (existingName.compare(candidate, Qt::CaseInsensitive) == 0)
            {
                QFile imageFile(dir.filePath(existingName));
                if (imageFile.open(QIODevice::ReadOnly))
                {
                    return imageFile.readAll();
                }
            }
        }
    }

    return QByteArray();
}

namespace {

// "-7.25 dB" -> -7.25
bool ParseGain(const TagLib::StringList& values, float* db)
{
    if (values.isEmpty())
    {
        return false;
    }
    bool ok = false;
    const float value = QString::fromStdWString(values.back().toWString()).remove("dB", Qt::CaseInsensitive).trimmed().toFloat(&ok);
    if (ok)
    {
        *db = value;
    }
    return ok;
}

QByteArray ToByteArray(const TagLib::ByteVector& data)
{
    return QByteArray(data.data(), static_cast<int>(data.size()));
}

// The first embedded picture (APIC): MP3, raw AAC and WAV keep theirs in an ID3v2 tag.
QByteArray Id3Cover(const TagLib::ID3v2::Tag* tag)
{
    if (!tag)
    {
        return QByteArray();
    }
    const TagLib::ID3v2::FrameList frames = tag->frameList("APIC");
    const auto* picture = frames.isEmpty() ? nullptr : dynamic_cast<TagLib::ID3v2::AttachedPictureFrame*>(frames.front());
    return picture ? ToByteArray(picture->picture()) : QByteArray();
}

// The front cover, or the first picture without one: FLAC, OGG and Opus.
const TagLib::FLAC::Picture* BestPicture(const TagLib::List<TagLib::FLAC::Picture*>& pictures)
{
    const TagLib::FLAC::Picture* best = nullptr;
    for (const TagLib::FLAC::Picture* picture : pictures)
    {
        if (!best || (picture->type() == TagLib::FLAC::Picture::FrontCover && best->type() != TagLib::FLAC::Picture::FrontCover))
        {
            best = picture;
        }
    }
    return best;
}

QByteArray EmbeddedCover(TagLib::File* file)
{
    if (auto* mp4 = dynamic_cast<TagLib::MP4::File*>(file))
    {
        const TagLib::MP4::CoverArtList covers = mp4->tag() ? mp4->tag()->item("covr").toCoverArtList() : TagLib::MP4::CoverArtList();
        return covers.isEmpty() ? QByteArray() : ToByteArray(covers.front().data());
    }
    if (auto* flac = dynamic_cast<TagLib::FLAC::File*>(file))
    {
        TagLib::List<TagLib::FLAC::Picture*> pictures = flac->pictureList();
        if (pictures.isEmpty() && flac->xiphComment())
        {
            pictures = flac->xiphComment()->pictureList();
        }
        const TagLib::FLAC::Picture* best = BestPicture(pictures);
        return best ? ToByteArray(best->data()) : Id3Cover(flac->ID3v2Tag());
    }
    if (auto* wav = dynamic_cast<TagLib::RIFF::WAV::File*>(file))
    {
        return Id3Cover(wav->ID3v2Tag());
    }
    if (auto* mpeg = dynamic_cast<TagLib::MPEG::File*>(file))
    {
        return Id3Cover(mpeg->ID3v2Tag());
    }
    if (auto* xiph = dynamic_cast<TagLib::Ogg::XiphComment*>(file->tag())) // OGG and Opus
    {
        const TagLib::FLAC::Picture* best = BestPicture(xiph->pictureList());
        return best ? ToByteArray(best->data()) : QByteArray();
    }
    return QByteArray();
}

// The REPLAYGAIN_TRACK_GAIN tag, whatever the format calls it; 0 without one.
float TrackGain(TagLib::File* file)
{
    float db = 0.0f;
    const TagLib::PropertyMap properties = file->properties();
    const auto it = properties.find("REPLAYGAIN_TRACK_GAIN");
    if (it != properties.end())
    {
        ParseGain(it->second, &db);
    }
    else if (auto* mp4 = dynamic_cast<TagLib::MP4::File*>(file); mp4 && mp4->tag())
    {
        // properties() leaves out custom MP4 items that aren't iTunes' own.
        for (const auto& [key, item] : mp4->tag()->itemMap())
        {
            if (QString::fromStdWString(key.toWString()).endsWith(":replaygain_track_gain", Qt::CaseInsensitive))
            {
                ParseGain(item.toStringList(), &db);
            }
        }
    }
    return db;
}

}

TrackInfo ReadTrackInfo(const QString& path, bool includeCoverArt)
{
    TrackInfo info;
    info.path = path;
    const QFileInfo onDisk(path);
    info.title = onDisk.fileName();
    info.modifiedMs = onDisk.lastModified().toMSecsSinceEpoch();
    info.sizeBytes = onDisk.size();
    info.addedMs = FileAddedMs(onDisk);

    // The char* overload assumes the legacy codepage and breaks on non-ASCII names.
#ifdef _WIN32
    const std::wstring pathW = path.toStdWString();
    TagLib::FileRef file(pathW.c_str());
#else
    TagLib::FileRef file(path.toUtf8().constData());
#endif

    if (file.isNull())
    {
        if (!QFile(path).open(QIODevice::ReadOnly))
        {
            info.modifiedMs = 0; // in use or out of reach right now: the next scan tries again
        }
    }
    else
    {
        if (TagLib::Tag* tag = file.tag())
        {
            QString title = QString::fromStdWString(tag->title().toWString());
            if (!title.isEmpty())
            {
                info.title = title;
            }
            info.artist = QString::fromStdWString(tag->artist().toWString());
            info.album = QString::fromStdWString(tag->album().toWString());
            info.genre = QString::fromStdWString(tag->genre().toWString());
            info.year = YearOnly(tag->year());
        }
        if (TagLib::AudioProperties* props = file.audioProperties())
        {
            info.bitrateKbps = props->bitrate();
            info.sampleRateHz = props->sampleRate();
            info.channels = props->channels();
            info.durationSeconds = props->lengthInMilliseconds() / 1000.0;
            const auto* mpeg = dynamic_cast<TagLib::MPEG::Properties*>(props);
            if (mpeg && mpeg->isADTS())
            {
                // TagLib only guesses a raw .aac file's length from its first frame.
                if (const double seconds = PacketSeconds(path); seconds > 0.0)
                {
                    info.durationSeconds = seconds;
                    info.bitrateKbps = qRound(info.sizeBytes * 8 / seconds / 1000.0);
                }
            }
        }
        info.replayGainDb = TrackGain(file.file());
        if (includeCoverArt)
        {
            info.coverArt = EmbeddedCover(file.file());
        }
    }
    if (info.durationSeconds <= 0.0 && IsFfmpegAudioFile(path))
    {
        info.durationSeconds = PacketSeconds(path); // FLAC or a video's sound in an .ogg file
    }
    if (includeCoverArt && info.coverArt.isEmpty())
    {
        info.coverArt = ReadFolderCoverArt(path);
    }
    return info;
}

QByteArray ReadCoverArt(const QString& path)
{
    QByteArray coverArt;
    {
#ifdef _WIN32
        const std::wstring pathW = path.toStdWString();
        TagLib::FileRef file(pathW.c_str(), /*readAudioProperties=*/false);
#else
        TagLib::FileRef file(path.toUtf8().constData(), /*readAudioProperties=*/false);
#endif
        if (!file.isNull())
        {
            coverArt = EmbeddedCover(file.file());
        }
    }
    if (coverArt.isEmpty())
    {
        coverArt = ReadFolderCoverArt(path);
    }
    return coverArt;
}

bool WriteBasicTags(const QString& path, const QString& title, const QString& artist,
                     const QString& album, unsigned int year)
{
#ifdef _WIN32
    std::wstring pathW = path.toStdWString();
    TagLib::FileRef file(pathW.c_str());
#else
    TagLib::FileRef file(path.toUtf8().constData());
#endif

    if (file.isNull() || !file.tag())
    {
        return false;
    }

    TagLib::Tag* tag = file.tag();
    if (!title.isEmpty())
    {
        tag->setTitle(TagLib::String(title.toStdWString()));
    }
    if (!artist.isEmpty())
    {
        tag->setArtist(TagLib::String(artist.toStdWString()));
    }
    if (!album.isEmpty())
    {
        tag->setAlbum(TagLib::String(album.toStdWString()));
    }
    if (year > 0)
    {
        tag->setYear(year);
    }

    return file.save();
}

}
