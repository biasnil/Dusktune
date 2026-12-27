#include "dusktune/headphone_profiles.hpp"

#include <QFile>
#include <QStringList>

#include <cmath>

namespace dusktune {

namespace {

// Nothing if it isn't a profile.
std::optional<QList<QStringView>> SplitLine(QStringView line)
{
    if (line.startsWith(QLatin1Char('#')))
    {
        return std::nullopt;
    }
    QList<QStringView> fields = line.split(QLatin1Char('\t'));
    if (fields.size() != 5 || fields[0].trimmed().isEmpty())
    {
        return std::nullopt;
    }
    return fields;
}

QString LettersAndDigits(const QString& text)
{
    QString out;
    out.reserve(text.size());
    for (const QChar c : text)
    {
        if (c.isLetterOrNumber())
        {
            out += c;
        }
    }
    return out;
}

bool HasEveryWord(const QString& name, const QStringList& words)
{
    for (const QString& word : words)
    {
        if (!name.contains(word))
        {
            return false;
        }
    }
    return true;
}

}

std::vector<HeadphoneFilter> DecodeHeadphoneFilters(QStringView text)
{
    std::vector<HeadphoneFilter> filters;
    for (const QStringView token : text.split(QLatin1Char(' '), Qt::SkipEmptyParts))
    {
        HeadphoneFilter filter;
        switch (token.front().unicode())
        {
            case 'P': filter.type = HeadphoneFilter::Type::Peaking; break;
            case 'L': filter.type = HeadphoneFilter::Type::LowShelf; break;
            case 'H': filter.type = HeadphoneFilter::Type::HighShelf; break;
            default: continue;
        }
        const QList<QStringView> numbers = token.mid(1).split(QLatin1Char(','));
        if (numbers.size() != 3)
        {
            continue;
        }
        bool okFrequency = false;
        bool okGain = false;
        bool okQ = false;
        filter.frequencyHz = numbers[0].toDouble(&okFrequency);
        filter.gainDb = numbers[1].toDouble(&okGain);
        filter.q = numbers[2].toDouble(&okQ);
        if (okFrequency && okGain && okQ && std::isfinite(filter.frequencyHz) && std::isfinite(filter.gainDb)
            && std::isfinite(filter.q) && filter.frequencyHz > 0 && filter.q > 0)
        {
            filters.push_back(filter);
        }
    }
    return filters;
}

std::optional<HeadphoneProfile> ParseHeadphoneProfile(QStringView line)
{
    const auto fields = SplitLine(line);
    if (!fields)
    {
        return std::nullopt;
    }
    HeadphoneProfile profile;
    bool ok = false;
    profile.preampDb = (*fields)[3].toDouble(&ok);
    profile.filters = DecodeHeadphoneFilters((*fields)[4]);
    if (!ok || !std::isfinite(profile.preampDb) || profile.filters.empty())
    {
        return std::nullopt;
    }
    profile.name = (*fields)[0].toString();
    profile.source = (*fields)[1].toString();
    profile.kind = (*fields)[2].toString();
    return profile;
}

QString HeadphoneSourceLine(const QString& source, const QString& kind)
{
    return QStringLiteral("%1 · %2").arg(source, kind);
}

void ApplyHeadphoneProfile(HeadphoneCorrectionStage& stage, const QString& id)
{
    if (const auto profile = ParseHeadphoneProfile(id))
    {
        stage.setCorrection(profile->preampDb, profile->filters);
    }
    else
    {
        stage.clearCorrection();
    }
}

QVector<HeadphoneEntry> ReadHeadphoneList(const QString& path)
{
    QVector<HeadphoneEntry> list;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        qWarning("Couldn't read the headphone list");
        return list;
    }
    const QString text = QString::fromUtf8(file.readAll());
    list.reserve(static_cast<int>(text.count(QLatin1Char('\n')) + 1));
    for (QStringView line : QStringView(text).split(QLatin1Char('\n'), Qt::SkipEmptyParts))
    {
        if (line.endsWith(QLatin1Char('\r'))) // git may check the file out with Windows line ends
        {
            line.chop(1);
        }
        if (const auto fields = SplitLine(line))
        {
            HeadphoneEntry entry;
            entry.id = line.toString();
            entry.name = (*fields)[0].toString();
            entry.source = (*fields)[1].toString();
            entry.kind = (*fields)[2].toString();
            entry.searchName = entry.name.toLower();
            list.push_back(std::move(entry));
        }
    }
    return list;
}

QVector<int> SearchHeadphones(const QVector<HeadphoneEntry>& list, const QString& query)
{
    QVector<int> found;
    const QStringList words = query.toLower().simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (int i = 0; i < list.size(); ++i)
    {
        if (HasEveryWord(list[i].searchName, words))
        {
            found.push_back(i);
        }
    }
    if (!found.isEmpty())
    {
        return found;
    }

    QStringList bareWords;
    for (const QString& word : words)
    {
        const QString bare = LettersAndDigits(word);
        if (!bare.isEmpty())
        {
            bareWords << bare;
        }
    }
    if (bareWords.isEmpty())
    {
        return found;
    }
    for (int i = 0; i < list.size(); ++i)
    {
        if (HasEveryWord(LettersAndDigits(list[i].searchName), bareWords))
        {
            found.push_back(i);
        }
    }
    return found;
}

}
