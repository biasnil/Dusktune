#pragma once

#include <QString>
#include <QStringList>

namespace dusktune {

// MP3, FLAC and WAV are decoded by miniaudio; the AAC family, OGG and Opus by FFmpeg.

// What a music folder holds: mp3, m4a, aac, flac, ogg, opus, wav.
bool IsMusicFile(const QString& path);

// What a podcast folder holds: mp3, m4a, m4b, aac.
bool IsPodcastFile(const QString& path);

// Everything that can be opened or dropped on the window: music and .m4b audiobooks.
bool IsPlayableFile(const QString& path);

// "*.mp3", ... for every playable type (QDirIterator, file dialogs).
QStringList PlayableNameFilters();

}
