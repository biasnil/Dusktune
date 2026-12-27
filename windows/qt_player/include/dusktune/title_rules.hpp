#pragma once

#include "dusktune/title_cleaner.hpp"

class QWidget;

namespace dusktune {

// A video's name as a song's tags; `track` / `artist` are what the site says, when it says.
// Everything here is for the UI thread.
struct SongName
{
    QString artist;
    QString title;
};
SongName SongNameFromVideo(const QString& videoTitle, const QString& uploader, const QString& track, const QString& artist);

// `title` can be the file's name; the artist stays when there is one.
SongName SongNameForLookup(const QString& path, const QString& title, const QString& artist);

// The library's artists; SongNameFromVideo tells "Title - Artist" from "Artist - Title" by them.
void SetKnownArtists(const QStringList& artists);

// Settings > Download from link > Smart title detection.
TitleRules SavedTitleRules();
void SaveTitleRules(const TitleRules& rules);
TitleRules WithPhrases(TitleRules rules, const QStringList& phrases); // `phrases`: all that are to go, built-in ones too
bool EditTitleDropWords(QWidget* parent); // the phrases' editor; true if they were saved

}
