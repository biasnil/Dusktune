#pragma once

#include <QString>
#include <QStringList>
#include <QByteArray>

class QFileInfo;

namespace dusktune {

// Downloaded songs often hold a whole date, such as 20261222, in the year tag.
inline unsigned int YearOnly(unsigned int value)
{
    while (value > 9999)
    {
        value /= 10;
    }
    return value;
}

// Plain data about one track, filled by TrackMetadata::read(). No TagLib or widgets here, so non-UI code can use it.
struct TrackInfo
{
    QString path;
    QString title;
    QString artist;
    QString album;
    QString genre;
    unsigned int year = 0;
    float replayGainDb = 0.0f; // 0 = no ReplayGain tag found
    int bitrateKbps = 0;
    int sampleRateHz = 0;
    int channels = 0;
    double durationSeconds = 0.0; // 0 = unknown
    qint64 modifiedMs = 0;        // the file's last-modified time when read; library scans skip unchanged files
    qint64 sizeBytes = 0;         // its size then; 0 = unknown (saved by an older version)
    qint64 addedMs = 0;           // when the file arrived on this PC, for "Recently Added" in smart playlists
    QByteArray coverArt; // JPEG/PNG bytes; empty if none or not loaded: library scans
                         // skip it to save memory, see ReadCoverArt()
};

struct PlaylistData
{
    QString name;
    QStringList trackPaths;
};

// "MP3  •  320 kb/s  •  44.1 kHz  •  Stereo", or empty without audio properties.
QString FormatAudioInfo(const TrackInfo& t);

// "4:03", or "1:12:15" from an hour on.
QString FormatDuration(int seconds);

// When the file was created on this PC (copying or downloading sets that), else its last-modified time.
qint64 FileAddedMs(const QFileInfo& file);

}
