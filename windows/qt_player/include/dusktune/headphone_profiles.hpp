#pragma once

#include "dusktune/headphone_correction.hpp"

#include <QString>
#include <QStringView>
#include <QVector>

#include <optional>
#include <vector>

namespace dusktune {

// AutoEq's correction for one headphone as measured by `source` (oratory1990, crinacle...).
// `kind` is the measuring rig and fit: "over-ear", "711 in-ear".
struct HeadphoneProfile
{
    QString name;
    QString source;
    QString kind;
    double preampDb = 0.0;
    std::vector<HeadphoneFilter> filters;
};

// "L105,6.4,0.7 P8800,5.1,1.42 ...", as in autoeq.tsv. Filters that don't parse are left out.
std::vector<HeadphoneFilter> DecodeHeadphoneFilters(QStringView text);

// One line of resources/headphones/autoeq.tsv; nothing for a comment or a bad line.
// The line is also the profile's id in the settings, so a saved choice survives an update of the list.
std::optional<HeadphoneProfile> ParseHeadphoneProfile(QStringView line);

// "oratory1990 · over-ear"
QString HeadphoneSourceLine(const QString& source, const QString& kind);

// Empty or unreadable id = correction off.
void ApplyHeadphoneProfile(HeadphoneCorrectionStage& stage, const QString& id);

// Only what the picker shows; a line's filters are parsed once it's chosen.
struct HeadphoneEntry
{
    QString id;
    QString name;
    QString source;
    QString kind;
    QString searchName; // the name in lower case
};
QVector<HeadphoneEntry> ReadHeadphoneList(const QString& path = QStringLiteral(":/headphones/autoeq.tsv"));

// Every word of `query` in any order, best-known sources first within a name.
// With no match, spaces and punctuation are ignored too ("wh1000xm4", "hd650").
QVector<int> SearchHeadphones(const QVector<HeadphoneEntry>& list, const QString& query);

}
