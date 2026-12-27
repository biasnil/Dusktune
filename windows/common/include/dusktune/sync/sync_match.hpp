#pragma once

#include <QPair>
#include <QSet>

#include "dusktune/sync/sync_types.hpp"

// Is it the same song (8)? Must answer exactly like sync_reference.py; tested with sync_vectors.json.
namespace dusktune::sync {

enum class Same { Same, Check, Different };

QString Norm(const QString& text);
struct TitleParts
{
    QString name;
    QSet<QString> versions;
    QSet<QString> words;
};
TitleParts SplitTitle(const QString& title);
QSet<QString> ArtistNames(const QString& artist);
Same Compare(const Song& a, const Song& b);

struct Matches
{
    struct Pair
    {
        QString pc;
        QString phone;
        Same result = Same::Same;
    };
    QVector<Pair> partners;             // one to one
    QHash<QString, QString> toPhone;    // PC id -> the phone's id to use for playing and lists (standIns)
    QHash<QString, QString> toPc;
    QSet<QString> missingOnPhone;       // PC ids
    QSet<QString> missingOnPc;          // phone ids
    QSet<QString> checkOnPhone;         // PC ids left over with "check" as their best answer
    QSet<QString> checkOnPc;
};

// `stored`: (PC id, phone id) pairs from sync.pairs, always Same (rules 30 and 31).
// Fast for 20,000 songs a side: groups by size and plain name first.
Matches FindMatches(const QVector<Song>& pc, const QVector<Song>& phone, const QVector<QPair<QString, QString>>& stored = {});

}
