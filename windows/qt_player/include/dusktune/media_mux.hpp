#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

// Joins downloaded parts into one .m4a / .m4b without re-encoding, with chapters, tags and a cover.
// It uses the FFmpeg libraries playback already needs, so there's no ffmpeg.exe.
namespace dusktune {

struct ChapterMark
{
    double startSeconds = 0.0;
    QString title;
};

struct JoinRequest
{
    QStringList inputs;            // played one after another, all the same codec (MP3 or AAC, usually)
    QStringList partTitles;        // one chapter per input, when there's one title per input
    QVector<ChapterMark> chapters; // for a single input that has its own chapters
    QString output;                // .m4a or .m4b
    bool sameSound = false;        // refuse to join inputs whose sample rate or channels differ (players keep the first one's)

    // Any of these can be empty.
    QString title;
    QString artist;
    QString album;
    QString genre;
    QString comment;
    int year = 0;
    int track = 0;
    QByteArray coverJpeg;
};

// Blocking, minutes for a long book: not on the UI thread. `progress(0..1)` returns false to cancel.
// Empty on success, else what went wrong; nothing is left at `output` then.
QString JoinAudioToMp4(const JoinRequest& request, const std::function<bool(double)>& progress = {});

// Empty if it has none or isn't an MP4 / M4B file.
QVector<ChapterMark> ReadChapters(const QString& path);

// Cropped to a centered square, at most `maxSize` across: video thumbnails are 16:9.
QByteArray SquareJpeg(const QByteArray& image, int maxSize = 1000);

// "AC/DC: Back in Black?" -> "AC-DC - Back in Black": safe as a Windows file name.
QString SafeFileName(const QString& name);

}
