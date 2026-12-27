#pragma once

#include <QSet>
#include <QString>
#include <QVector>

#include "dusktune/track_info.hpp"

namespace dusktune {

// Copies of the same song, even when their names differ a little ("01 - Yellow" / "Yellow").
// A port of the Android app's DuplicateFinder.kt: same rules and thresholds.

// `similar`: at least one pair only has similar names.
// `best`: the copy to keep if one stands out (highest bitrate, then lossless), else empty.
struct DuplicateGroup
{
    QVector<TrackInfo> tracks;
    bool similar = false;
    QString best;
};

struct DuplicateResult
{
    QVector<DuplicateGroup> groups;    // "Same song" first, then "Similar names"; A-Z within each
    QVector<DuplicateGroup> dismissed; // the pairs the user marked "Not duplicates", grouped
};

// The same whichever way round.
QString DuplicatePairKey(const QString& a, const QString& b);
QSet<QString> PairsAmong(const QStringList& paths);
// "These songs aren't copies of the rest": the pairs among `selected`, and between it and the group's others.
QSet<QString> PairsForSelection(const QStringList& selected, const QStringList& group);

// Pairs in `dismissed` are never joined; they form the result's dismissed groups instead.
DuplicateResult FindDuplicates(const QVector<TrackInfo>& tracks, const QSet<QString>& dismissed);

// duplicate_dismissals.json. Pairs, so a new copy of a dismissed song is still compared.
// Pairs whose songs are gone are dropped on load.
QSet<QString> LoadDuplicateDismissals(const QVector<TrackInfo>& library);
void SaveDuplicateDismissals(const QSet<QString>& pairs);

// For tests: how alike two names are (0..1), and the name normalization.
double NameSimilarity(const QString& a, const QString& b, double atLeast = 0.0);
QString NormalizeSongName(const QString& text, bool isTitle);

}
