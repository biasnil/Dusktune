#pragma once

#include <QSet>
#include <QString>
#include <QStringList>

namespace dusktune {

// Which side of "A - B" is the artist.
enum class TitleOrder { Automatic, ArtistFirst, TitleFirst };

// Only text that never belongs to a song's name.
// Other forms are found by themselves ("(Official 4K Video)", "... Official MV").
QStringList DefaultTitlePhrases();

// Only the user's changes are kept, so a later version can add built-in phrases.
struct TitleRules
{
    bool enabled = true;
    TitleOrder order = TitleOrder::Automatic;
    QStringList custom;
    QStringList disabled; // the built-in phrases that are turned off

    QStringList phrases() const; // every phrase that goes when it's the whole text in brackets
};

// What's known about artists' names without internet (artist_table.hpp).
class ArtistNames
{
public:
    virtual ~ArtistNames() = default;
    virtual int known(const QString& name) const = 0;  // 0: no artist is called that ... 15: very well known
    virtual int titled(const QString& name) const = 0; // 0: nothing by others is called that ... 15: very many songs and albums are
    // Whether `artist` made a single, EP or album called `title`. False can also mean that it isn't known.
    virtual bool made(const QString& artist, const QString& title) const = 0;
};

struct TitleSuggestion
{
    QString artist;
    QString title;
    QStringList removed;      // what was taken out ("Official Music Video")
    bool needsReview = false; // both orders were plausible, or the name couldn't be cleaned
    bool changed = false;     // differs from the original title and the uploader
};

// "Artist - Title", "Title - Artist", "Artist《Title》", without the extras about the video.
// A port of the Android app's TitleCleaner.kt and TitleExtras.kt, for the same results: change them together.
class TitleCleaner
{
public:
    explicit TitleCleaner(const TitleRules& rules);

    // `knownArtists` (ArtistKey()s of the library's artists) and `names` tell "Title - Artist" from "Artist - Title".
    TitleSuggestion suggest(const QString& rawTitle, const QString& uploader, const QSet<QString>& knownArtists = {},
                            const ArtistNames* names = nullptr) const;

    const TitleRules& rules() const { return m_rules; }

private:
    TitleRules m_rules;
    QSet<QString> m_phraseKeys;
    QSet<QString> m_disabledKeys;
};

QString PhraseKey(const QString& phrase); // as phrases are compared
QString ArtistKey(const QString& name);   // as artists are compared

}
