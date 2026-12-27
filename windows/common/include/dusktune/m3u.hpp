#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

#include "dusktune/track_info.hpp"

namespace dusktune {

// .m3u / .m3u8 playlists, read and matched like the Android app's parseM3u, matchM3u and writeM3u.

// One entry: the path line, and the #EXTINF "Artist - Title" label if there was one.
struct M3uEntry
{
    QString path;
    QString label;
};

// UTF-8 with or without a BOM, else the Windows codepage that older players write.
QString DecodeM3u(const QByteArray& bytes);

QVector<M3uEntry> ParseM3u(const QString& text);

// The library's songs, each once, in file order. Tries the path itself (relative to `baseDir`), then the longest
// matching path ending ("Rock/a.mp3"), then the file name, then "Artist - Title".
QStringList MatchM3u(const QVector<M3uEntry>& entries, const QVector<TrackInfo>& library, const QString& baseDir);

// An .m3u8 playlist: #EXTINF lines and each song's full path.
QString WriteM3u(const QVector<TrackInfo>& tracks);

}
