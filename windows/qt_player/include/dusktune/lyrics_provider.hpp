#pragma once

#include <QString>
#include <QVector>

namespace dusktune {

// In seconds from the track's start.
struct SyncedLyricLine
{
    float seconds = 0.0f;
    QString text;
};

// `rawText` is empty if nothing was found; `synced`: it still has its .lrc timestamps.
struct LyricsResult
{
    QString rawText;
    bool synced = false;
};

// Sorted by time, one entry per [mm:ss.xx] tag; lines without one ([ar:...] too) are skipped.
// Empty: the text isn't synced, so show it as plain lyrics.
QVector<SyncedLyricLine> ParseSyncedLyrics(const QString& lrcText);

// A .lrc or .txt file with the track's name, next to it.
LyricsResult ReadSidecarLyrics(const QString& trackPath);

// %TEMP%/Dusktune/lyrics/<hash of trackPath>.lrc|.txt, for lyrics from LRCLIB, which allows storing them.
// Never for Musixmatch's snippet: its licence doesn't.
LyricsResult ReadCachedLyrics(const QString& trackPath);
void WriteCachedLyrics(const QString& trackPath, const QString& lyricsText, bool synced);

// ReadCachedLyrics() finds these before anything it looked up. False if they couldn't be written.
bool SaveEditedLyrics(const QString& trackPath, const QString& lrcText);

}