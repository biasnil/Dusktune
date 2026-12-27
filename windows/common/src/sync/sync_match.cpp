#include "dusktune/sync/sync_match.hpp"

#include <QChar>

#include <algorithm>
#include <limits>
#include <tuple>
#include <vector>

namespace dusktune::sync {

namespace {

constexpr qint64 kFarthest = 10000; // ms; songs further apart in length are never the same recording
constexpr qint64 kSameFile = 1000;
constexpr qint64 kUnknownApart = std::numeric_limits<qint64>::max();

const QString kVersion = QStringLiteral("version");

// These words mark a different recording, so they must be the same on both sides.
const QSet<QString>& VersionWords()
{
    static const QSet<QString> words = [] {
        QSet<QString> set;
        for (const char* word : {"live", "remix", "mix", "acoustic", "instrumental", "karaoke", "cover", "demo", "edit", "slowed",
                                 "sped", "reverb", "nightcore", "orchestral", "unplugged", "session", "reprise", "version"})
        {
            set.insert(QString::fromLatin1(word));
        }
        return set;
    }();
    return words;
}

bool IsSameSongWord(const QString& word)
{
    return word == QLatin1String("remaster") || word == QLatin1String("remastered");
}

// Bracketed words that say nothing about which recording it is.
bool IsNoise(const QString& word)
{
    static const QSet<QString> words = {QStringLiteral("official"), QStringLiteral("video"), QStringLiteral("audio"), QStringLiteral("lyric"),
                                        QStringLiteral("lyrics"), QStringLiteral("mv"), QStringLiteral("feat"), QStringLiteral("ft"),
                                        QStringLiteral("featuring"), QStringLiteral("with")};
    return IsSameSongWord(word) || words.contains(word);
}

bool IsOpening(QChar c)
{
    return QStringView(u"([{（【「『").contains(c);
}

bool IsClosing(QChar c)
{
    return QStringView(u")]}）】」』").contains(c);
}

bool IsGap(QChar c)
{
    return c == u' ' || c == u'\t' || c == QChar(0xA0) || c == QChar(0x3000);
}

bool IsDash(QChar c)
{
    return c == u'-' || c == QChar(0x2013) || c == QChar(0x2014);
}

// LETTER in sync_reference.py: not every letter, and the same in every language.
bool IsLatin(QChar c)
{
    const char16_t u = c.unicode();
    return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || (u >= 0xC0 && u <= 0x24F) || (u >= 0x300 && u <= 0x36F);
}

QSet<QString> Words(const QString& text)
{
    const QStringList list = Norm(text).split(u' ', Qt::SkipEmptyParts);
    return QSet<QString>(list.begin(), list.end());
}

// The length of the separator at `at`, or 0.
qsizetype ArtistSeparator(const QString& text, qsizetype at)
{
    if (QStringView(u",;/&+、").contains(text[at]))
    {
        return 1;
    }
    if (at > 0 && IsLatin(text[at - 1]))
    {
        return 0;
    }
    for (const QLatin1String word : {QLatin1String("feat"), QLatin1String("ft"), QLatin1String("featuring"), QLatin1String("and"),
                                     QLatin1String("with"), QLatin1String("x"), QLatin1String("vs")})
    {
        if (at + word.size() > text.size() || (at + word.size() < text.size() && IsLatin(text[at + word.size()])))
        {
            continue;
        }
        bool same = true;
        for (qsizetype i = 0; same && i < word.size(); ++i)
        {
            const char16_t c = text[at + i].unicode();
            const char16_t small = char16_t(word[i].unicode());
            same = c == small || c == small - 32;
        }
        if (same)
        {
            return word.size();
        }
    }
    return 0;
}

QStringView WithoutBlanks(const QString& title)
{
    const auto isBlank = [](QChar c) { return IsGap(c) || c == u'\r' || c == u'\n'; };
    QStringView view(title);
    while (!view.isEmpty() && isBlank(view.front()))
    {
        view = view.mid(1);
    }
    while (!view.isEmpty() && isBlank(view.back()))
    {
        view.chop(1);
    }
    return view;
}

// A song's words, worked out once and turned into numbers, as libraries are compared by the thousand.
struct Known
{
    qint64 durMs = 0;
    qint64 size = 0;
    int name = 0;             // name, version words and, if the name is only symbols, the title
    std::vector<int> artists; // sorted
    std::vector<int> words;   // sorted
};

class Numbers
{
public:
    int of(const QString& text)
    {
        const auto found = m_numbers.constFind(text);
        return found != m_numbers.constEnd() ? *found : *m_numbers.insert(text, int(m_numbers.size()));
    }
    std::vector<int> of(const QSet<QString>& texts)
    {
        std::vector<int> numbers;
        numbers.reserve(size_t(texts.size()));
        for (const QString& text : texts)
        {
            numbers.push_back(of(text));
        }
        std::sort(numbers.begin(), numbers.end());
        return numbers;
    }

private:
    QHash<QString, int> m_numbers;
};

Known Study(const Song& song, Numbers& names, Numbers& words)
{
    const TitleParts parts = SplitTitle(song.title);
    QStringList versions(parts.versions.begin(), parts.versions.end());
    versions.sort();
    // Never in a name, so nothing runs together.
    const QString key = parts.name + u'\n' + versions.join(u' ') + (parts.name.isEmpty() ? u'\n' + WithoutBlanks(song.title).toString() : QString());
    Known known;
    known.durMs = std::max<qint64>(song.durMs, 0);
    known.size = std::max<qint64>(song.size, 0);
    known.name = names.of(key);
    known.artists = words.of(ArtistNames(song.artist));
    known.words = words.of(parts.words);
    return known;
}

bool HaveCommon(const std::vector<int>& a, const std::vector<int>& b)
{
    for (size_t i = 0, j = 0; i < a.size() && j < b.size();)
    {
        if (a[i] == b[j])
        {
            return true;
        }
        a[i] < b[j] ? ++i : ++j;
    }
    return false;
}

qint64 Apart(const Known& a, const Known& b)
{
    return a.durMs && b.durMs ? qAbs(a.durMs - b.durMs) : kUnknownApart;
}

bool IsSameFile(const Known& a, const Known& b, qint64 apart)
{
    return a.size && a.size == b.size && (apart == kUnknownApart || apart <= kSameFile);
}

Same CompareKnown(const Known& a, const Known& b)
{
    const qint64 apart = Apart(a, b);
    if (IsSameFile(a, b, apart))
    {
        return Same::Same; // whatever its tags say
    }
    if (a.name != b.name)
    {
        return Same::Different;
    }
    const bool known = !a.artists.empty() && !b.artists.empty();
    if (known && !HaveCommon(a.artists, b.artists))
    {
        return Same::Different;
    }
    if (apart == kUnknownApart)
    {
        return Same::Check;
    }
    if (apart > kFarthest)
    {
        return Same::Different;
    }
    if (apart > (known ? 3000 : 1000))
    {
        return Same::Check;
    }
    // "(Part 1)" and "(Part 2)", "(Clean)" and "(Explicit)".
    const bool eachHasMore = !std::includes(a.words.begin(), a.words.end(), b.words.begin(), b.words.end())
        && !std::includes(b.words.begin(), b.words.end(), a.words.begin(), a.words.end());
    return eachHasMore ? Same::Check : Same::Same;
}

// Songs with something in common, sorted by length, so only near ones are compared.
class Groups
{
public:
    void add(qint64 key, int index, qint64 durMs) { m_groups[key].push_back({durMs, index}); }
    void sort()
    {
        for (auto& group : m_groups)
        {
            std::sort(group.begin(), group.end());
        }
    }
    template <typename Look>
    void near(qint64 key, qint64 durMs, qint64 distance, Look look) const
    {
        const auto found = m_groups.constFind(key);
        if (found == m_groups.constEnd())
        {
            return;
        }
        auto at = found->begin();
        // An unknown length (0, so first) is near everything.
        for (; at != found->end() && (durMs == 0 || at->first == 0); ++at)
        {
            look(at->second);
        }
        at = std::lower_bound(at, found->end(), std::pair<qint64, int>(durMs - distance, -1));
        for (; at != found->end() && at->first <= durMs + distance; ++at)
        {
            look(at->second);
        }
    }

private:
    QHash<qint64, std::vector<std::pair<qint64, int>>> m_groups;
};

// Each id's rank among all ids; equal ids have the same rank.
std::vector<int> IdOrder(const QVector<Song>& songs)
{
    std::vector<int> byId(size_t(songs.size()));
    for (size_t i = 0; i < byId.size(); ++i)
    {
        byId[i] = int(i);
    }
    std::sort(byId.begin(), byId.end(), [&](int a, int b) { return songs[a].id < songs[b].id; });
    std::vector<int> order(byId.size());
    int place = 0;
    for (size_t i = 0; i < byId.size(); ++i)
    {
        place += i > 0 && songs[byId[i]].id != songs[byId[i - 1]].id ? 1 : 0;
        order[size_t(byId[i])] = place;
    }
    return order;
}

struct Found
{
    bool check;
    qint64 apart;
    int pcOrder;
    int phoneOrder;
    int pc;
    int phone;
};

}

QString Norm(const QString& text)
{
    QString plain;
    const QString decomposed = text.normalized(QString::NormalizationForm_KD);
    plain.reserve(decomposed.size());
    for (const QChar c : decomposed)
    {
        if (c.unicode() < 0x300 || c.unicode() > 0x36F) // Latin accents only: か and が stay apart
        {
            plain += c;
        }
    }
    plain = plain.toLower();
    plain.replace(u'&', QLatin1String(" and "));

    QString out;
    out.reserve(plain.size());
    for (qsizetype i = 0; i < plain.size(); ++i)
    {
        const QChar c = plain[i];
        if (c == u'\'' || c == QChar(0x2019) || c == u'`')
        {
            continue;
        }
        const bool isPair = c.isHighSurrogate() && i + 1 < plain.size() && plain[i + 1].isLowSurrogate();
        const char32_t point = isPair ? QChar::surrogateToUcs4(c, plain[i + 1]) : char32_t(c.unicode());
        switch (QChar::category(point))
        {
        case QChar::Letter_Uppercase:
        case QChar::Letter_Lowercase:
        case QChar::Letter_Titlecase:
        case QChar::Letter_Modifier:
        case QChar::Letter_Other:
        case QChar::Number_DecimalDigit:
        case QChar::Mark_NonSpacing:
        case QChar::Mark_SpacingCombining:
            out += c == QChar(0x3C2) ? QChar(0x3C3) : c; // one sigma, also at the end of a word
            if (isPair)
            {
                out += plain[i + 1];
            }
            break;
        default:
            if (!out.isEmpty() && !out.endsWith(u' '))
            {
                out += u' ';
            }
        }
        i += isPair ? 1 : 0;
    }
    if (out.endsWith(u' '))
    {
        out.chop(1);
    }
    return out;
}

TitleParts SplitTitle(const QString& title)
{
    QStringList extras;
    QString base;
    for (qsizetype i = 0; i < title.size();)
    {
        qsizetype end = title.size();
        if (IsOpening(title[i]))
        {
            end = i + 1;
            while (end < title.size() && !IsClosing(title[end]))
            {
                ++end;
            }
            if (end == title.size())
            {
                base += title.mid(i); // never closed, and so is no later one
                break;
            }
            extras += title.mid(i + 1, end - i - 1);
            base += u' ';
            i = end + 1;
            continue;
        }
        base += title[i++];
    }
    for (qsizetype i = 0; i + 2 < base.size(); ++i)
    {
        if (!IsGap(base[i]) || !IsDash(base[i + 1]) || !IsGap(base[i + 2]))
        {
            continue;
        }
        const QString tail = base.mid(i + 3);
        const QSet<QString> words = Words(tail);
        if (std::any_of(words.begin(), words.end(), [](const QString& word) { return VersionWords().contains(word) || IsSameSongWord(word); }))
        {
            extras += tail;
            base.truncate(i);
        }
        break;
    }

    TitleParts parts;
    parts.name = Norm(base);
    if (parts.name.isEmpty())
    {
        parts.name = Norm(title); // the whole title was in brackets
        return parts;
    }
    for (const QString& extra : std::as_const(extras))
    {
        const QSet<QString> words = Words(extra);
        parts.versions += words & VersionWords();
        if (std::none_of(words.begin(), words.end(), IsNoise))
        {
            parts.words += words;
        }
    }
    if (parts.versions.size() > 1)
    {
        parts.versions.remove(kVersion); // "Acoustic Version" = "Acoustic"
    }
    parts.words.remove(kVersion);
    return parts;
}

QSet<QString> ArtistNames(const QString& artist)
{
    QSet<QString> names;
    const auto add = [&names](const QString& part) {
        const QString name = Norm(part);
        if (!name.isEmpty())
        {
            names.insert(name);
        }
    };
    qsizetype start = 0;
    for (qsizetype i = 0; i < artist.size();)
    {
        const qsizetype length = ArtistSeparator(artist, i);
        if (length == 0)
        {
            ++i;
            continue;
        }
        add(artist.mid(start, i - start));
        i += length;
        start = i;
    }
    add(artist.mid(start));
    if (names.isEmpty())
    {
        add(artist); // an artist called "X"
    }
    return names;
}

Same Compare(const Song& a, const Song& b)
{
    Numbers names;
    Numbers words;
    const Known knownA = Study(a, names, words);
    const Known knownB = Study(b, names, words);
    return CompareKnown(knownA, knownB);
}

Matches FindMatches(const QVector<Song>& pc, const QVector<Song>& phone, const QVector<QPair<QString, QString>>& stored)
{
    Numbers names;
    Numbers words;
    std::vector<Known> left;
    std::vector<Known> right;
    left.reserve(size_t(pc.size()));
    right.reserve(size_t(phone.size()));
    for (const Song& song : pc)
    {
        left.push_back(Study(song, names, words));
    }
    Groups byName;
    Groups bySize;
    for (const Song& song : phone)
    {
        const int index = int(right.size());
        right.push_back(Study(song, names, words));
        const Known& known = right.back();
        byName.add(known.name, index, known.durMs);
        if (known.size)
        {
            bySize.add(known.size, index, known.durMs);
        }
    }
    byName.sort();
    bySize.sort();

    const std::vector<int> pcOrder = IdOrder(pc);
    const std::vector<int> phoneOrder = IdOrder(phone);
    std::vector<Found> found;
    const auto add = [&](int p, int q, Same result) {
        found.push_back({result != Same::Same, Apart(left[size_t(p)], right[size_t(q)]), pcOrder[size_t(p)], phoneOrder[size_t(q)], p, q});
    };

    QSet<QPair<int, int>> remembered;
    if (!stored.isEmpty())
    {
        QHash<QString, int> pcIndex;
        QHash<QString, int> phoneIndex;
        for (int i = 0; i < pc.size(); ++i)
        {
            pcIndex.insert(pc[i].id, i);
        }
        for (int i = 0; i < phone.size(); ++i)
        {
            phoneIndex.insert(phone[i].id, i);
        }
        for (const auto& [pcId, phoneId] : stored)
        {
            const int p = pcIndex.value(pcId, -1);
            const int q = phoneIndex.value(phoneId, -1);
            if (p >= 0 && q >= 0 && !remembered.contains({p, q}))
            {
                remembered.insert({p, q});
                add(p, q, Same::Same);
            }
        }
    }

    for (int p = 0; p < pc.size(); ++p)
    {
        const Known& song = left[size_t(p)];
        const auto isRemembered = [&](int q) { return !remembered.isEmpty() && remembered.contains({p, q}); };
        byName.near(song.name, song.durMs, kFarthest, [&](int q) {
            const Same result = CompareKnown(song, right[size_t(q)]);
            if (result != Same::Different && !isRemembered(q))
            {
                add(p, q, result);
            }
        });
        if (song.size)
        {
            bySize.near(song.size, song.durMs, kSameFile, [&](int q) {
                // Those with the same name were found above.
                if (right[size_t(q)].name != song.name && !isRemembered(q))
                {
                    add(p, q, Same::Same);
                }
            });
        }
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
        return std::tie(a.check, a.apart, a.pcOrder, a.phoneOrder) < std::tie(b.check, b.apart, b.pcOrder, b.phoneOrder);
    });

    Matches matches;
    const auto standIn = [&](int p, int q) {
        if (pc[p].hidden || phone[q].hidden)
        {
            return;
        }
        if (!matches.toPhone.contains(pc[p].id))
        {
            matches.toPhone.insert(pc[p].id, phone[q].id);
        }
        if (!matches.toPc.contains(phone[q].id))
        {
            matches.toPc.insert(phone[q].id, pc[p].id);
        }
    };
    std::vector<char> usedPc(size_t(pc.size()));
    std::vector<char> usedPhone(size_t(phone.size()));
    // Each song's best answer; `found` is sorted by it.
    enum : char { Missing, Check, Here };
    std::vector<char> bestPc(size_t(pc.size()), Missing);
    std::vector<char> bestPhone(size_t(phone.size()), Missing);
    for (const Found& pair : found)
    {
        char& forPc = bestPc[size_t(pair.pcOrder)];
        char& forPhone = bestPhone[size_t(pair.phoneOrder)];
        forPc = std::max<char>(forPc, pair.check ? Check : Here);
        forPhone = std::max<char>(forPhone, pair.check ? Check : Here);
        if (usedPc[size_t(pair.pcOrder)] || usedPhone[size_t(pair.phoneOrder)])
        {
            continue;
        }
        usedPc[size_t(pair.pcOrder)] = 1;
        usedPhone[size_t(pair.phoneOrder)] = 1;
        matches.partners.append({pc[pair.pc].id, phone[pair.phone].id, pair.check ? Same::Check : Same::Same});
        if (!pair.check)
        {
            standIn(pair.pc, pair.phone);
        }
    }
    // Second copies, and songs whose partner is hidden.
    for (const Found& pair : found)
    {
        if (pair.check)
        {
            break;
        }
        standIn(pair.pc, pair.phone);
    }

    const auto sortOut = [](const QVector<Song>& songs, const std::vector<int>& order, const std::vector<char>& best,
                            QSet<QString>& missing, QSet<QString>& check) {
        for (int i = 0; i < songs.size(); ++i)
        {
            const char answer = best[size_t(order[size_t(i)])];
            if (!songs[i].hidden && answer != Here) // a hidden song is never copied
            {
                (answer == Check ? check : missing).insert(songs[i].id);
            }
        }
    };
    sortOut(pc, pcOrder, bestPc, matches.missingOnPhone, matches.checkOnPhone);
    sortOut(phone, phoneOrder, bestPhone, matches.missingOnPc, matches.checkOnPc);
    return matches;
}

}
