#pragma once

#include <QString>
#include <QVector>

#include "dusktune/lyrics_provider.hpp"

namespace dusktune {

// One word of an enhanced .lrc line: "<00:12.50>world".
struct LyricWord
{
    qint64 ms = 0;
    QString text; // with the space after it
};

struct EditLyricLine
{
    qint64 ms = -1; // -1: not timed yet (plain lyrics start that way)
    QString text;
    QVector<LyricWord> words;

    bool isTimed() const { return ms >= 0; }
};

// Synced lyrics have the song's timing offset applied already, so what's saved needs none; plain ones are untimed.
QVector<EditLyricLine> EditLinesFrom(const LyricsResult& lyrics, int offsetMs);

void SetLyricTime(EditLyricLine& line, qint64 ms); // its words move with it
void ShiftLyrics(QVector<EditLyricLine>& lines, qint64 deltaMs); // every timed line
int CurrentLyricLine(const QVector<EditLyricLine>& lines, qint64 ms); // the last one that's started, or -1

// A line not timed yet takes the time of the one before it, so nothing is lost.
QString FormatLrc(const QVector<EditLyricLine>& lines, const QString& title = QString(), const QString& artist = QString());

}
