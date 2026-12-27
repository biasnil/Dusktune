#include "dusktune/cover_art_writer.hpp"

#include <taglib/attachedpictureframe.h>
#include <taglib/fileref.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>
#include <taglib/id3v2tag.h>
#include <taglib/mp4coverart.h>
#include <taglib/mp4file.h>
#include <taglib/mp4tag.h>
#include <taglib/mpegfile.h>
#include <taglib/wavfile.h>
#include <taglib/xiphcomment.h>

namespace dusktune {

namespace {

#ifdef _WIN32
#define AF_TAGLIB_PATH(path) (path).toStdWString().c_str()
#else
#define AF_TAGLIB_PATH(path) (path).toUtf8().constData()
#endif

TagLib::ByteVector Bytes(const QByteArray& data)
{
    return TagLib::ByteVector(data.constData(), static_cast<unsigned int>(data.size()));
}

// The "covr" atom.
bool WriteMp4Cover(TagLib::MP4::File& file, const QByteArray& imageData, const QString& mimeType)
{
    if (!file.isValid() || !file.tag())
    {
        return false;
    }
    TagLib::MP4::CoverArtList covers;
    covers.append(TagLib::MP4::CoverArt(mimeType.contains(QLatin1String("png")) ? TagLib::MP4::CoverArt::PNG : TagLib::MP4::CoverArt::JPEG,
                                        Bytes(imageData)));
    file.tag()->setItem("covr", TagLib::MP4::Item(covers));
    return file.save();
}

TagLib::FLAC::Picture* FrontCover(const QByteArray& imageData, const QString& mimeType)
{
    auto* picture = new TagLib::FLAC::Picture();
    picture->setType(TagLib::FLAC::Picture::FrontCover);
    picture->setMimeType(TagLib::String(mimeType.toStdString()));
    picture->setData(Bytes(imageData));
    return picture;
}

// A front-cover picture block.
bool WriteFlacCover(TagLib::FLAC::File& file, const QByteArray& imageData, const QString& mimeType)
{
    if (!file.isValid())
    {
        return false;
    }
    file.removePictures();
    file.addPicture(FrontCover(imageData, mimeType)); // the file takes ownership
    return file.save();
}

// MP3, raw AAC and WAV: an APIC frame.
bool SetId3Cover(TagLib::ID3v2::Tag* id3v2, const QByteArray& imageData, const QString& mimeType)
{
    if (!id3v2)
    {
        return false;
    }
    id3v2->removeFrames("APIC"); // a full replace, not an add

    auto* picFrame = new TagLib::ID3v2::AttachedPictureFrame();
    picFrame->setMimeType(TagLib::String(mimeType.toStdString()));
    picFrame->setType(TagLib::ID3v2::AttachedPictureFrame::FrontCover);
    picFrame->setPicture(Bytes(imageData));
    id3v2->addFrame(picFrame); // the tag takes ownership
    return true;
}

}

bool WriteCoverArt(const QString& path, const QByteArray& imageData, const QString& mimeType)
{
    // By what the file is, not its extension: an .aac can be raw AAC or MP4,
    // and an ID3 tag in front of a WAV file would break it.
    TagLib::FileRef ref(AF_TAGLIB_PATH(path));
    if (ref.isNull() || !ref.file()->isValid())
    {
        return false;
    }
    if (auto* mp4 = dynamic_cast<TagLib::MP4::File*>(ref.file()))
    {
        return WriteMp4Cover(*mp4, imageData, mimeType);
    }
    if (auto* flac = dynamic_cast<TagLib::FLAC::File*>(ref.file()))
    {
        return WriteFlacCover(*flac, imageData, mimeType);
    }
    if (auto* wav = dynamic_cast<TagLib::RIFF::WAV::File*>(ref.file()))
    {
        return SetId3Cover(wav->ID3v2Tag(), imageData, mimeType) && wav->save();
    }
    if (auto* mpeg = dynamic_cast<TagLib::MPEG::File*>(ref.file()))
    {
        return SetId3Cover(mpeg->ID3v2Tag(true), imageData, mimeType) && mpeg->save(); // true = create the tag if there's none yet
    }
    if (auto* xiph = dynamic_cast<TagLib::Ogg::XiphComment*>(ref.tag())) // OGG and Opus
    {
        xiph->removeAllPictures();
        xiph->addPicture(FrontCover(imageData, mimeType)); // the comment takes ownership
        return ref.save();
    }
    return false;
}

}
