#include "dusktune/audio_formats.hpp"

#include <QFileInfo>

namespace dusktune {

namespace {

QString Suffix(const QString& path)
{
    return QFileInfo(path).suffix().toLower();
}

}

bool IsMusicFile(const QString& path)
{
    static const QStringList kTypes = {"mp3", "m4a", "aac", "flac", "ogg", "opus", "wav"};
    return kTypes.contains(Suffix(path));
}

bool IsPodcastFile(const QString& path)
{
    static const QStringList kTypes = {"mp3", "m4a", "m4b", "aac"};
    return kTypes.contains(Suffix(path));
}

bool IsPlayableFile(const QString& path)
{
    return IsMusicFile(path) || IsPodcastFile(path);
}

QStringList PlayableNameFilters()
{
    return {"*.mp3", "*.m4a", "*.m4b", "*.aac", "*.flac", "*.ogg", "*.opus", "*.wav"};
}

}
