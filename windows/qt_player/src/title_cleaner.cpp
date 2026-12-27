#include "dusktune/title_cleaner.hpp"

#include <QRegularExpression>
#include <QVector>

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <utility>

namespace dusktune {

namespace {

constexpr int kMaxLength = 500; // longer names are left alone: no song is called that
// How well known a name is, less how often it's a title. From here it's an artist by the name alone,
constexpr int kAnArtist = 3;
// if it isn't a word many songs are called too, however well known the band ("Lost", "Fall"),
constexpr int kRarelyATitle = 5;
// and if it's this much more than the other side.
constexpr int kClearlyMore = 4;

const QString kOpen = QStringLiteral("([{（【「『《〈［");
const QString kClose = QStringLiteral(")]}）】」』》〉］");
const QString kClosers = QStringLiteral(")]}）】」』》〉］\"”’'");
const QString kEdges = QStringLiteral("-–—|｜┃丨+*/ ");
const QString kDashes = QStringLiteral("-–—");

// As in the Android app, where \s is Unicode's White_Space and \p{IsHan} the script without its extensions.
QRegularExpression Pattern(QString pattern)
{
    pattern.replace(QLatin1String("\\p{Is"), QLatin1String("\\p{sc:"))
        .replace(QLatin1String("\\s"), QLatin1String("\\p{White_Space}"))
        .replace(QLatin1String("\\S"), QLatin1String("\\P{White_Space}"))
        .replace(QLatin1String("\\w"), QLatin1String("\\p{Alphabetic}\\p{M}\\d\\p{Pc}\\x{200C}\\x{200D}"));
    QRegularExpression made(pattern, QRegularExpression::UseUnicodePropertiesOption);
    made.optimize();
    return made;
}

QRegularExpression Words(QStringList words)
{
    std::stable_sort(words.begin(), words.end(), [](const QString& a, const QString& b) { return a.size() > b.size(); });
    for (QString& word : words)
    {
        const bool latin = word.at(0).unicode() < 0x250;
        word = QRegularExpression::escape(word);
        if (latin)
        {
            word = QStringLiteral("(?<![\\p{IsLatin}\\d])") + word + QStringLiteral("(?![\\p{IsLatin}\\d])");
        }
    }
    return Pattern(words.join('|'));
}

const QString kTheme = QStringLiteral("主題曲|主题曲|主題歌|片尾曲|片頭曲|片头曲|插曲|推廣曲|推广曲|宣傳曲|宣传曲|心動曲|心动曲");
const QString kKind = QStringLiteral("(?:video|audio|m/?v|visuali[sz]er|clip)");

struct Patterns
{
    const QRegularExpression separator = Pattern(QStringLiteral(R"(\s+[-–—]\s+)"));
    const QRegularExpression spaces = Pattern(QStringLiteral(R"(\s+)"));
    const QRegularExpression phraseGaps = Pattern(QStringLiteral(R"([\s_.\-]+)"));
    const QRegularExpression channelWords = Pattern(QStringLiteral("official|vevo|music|channel"));
    const QRegularExpression accents = Pattern(QStringLiteral(R"(\p{Mn}+)"));
    const QRegularExpression pipe = Pattern(QStringLiteral(R"(\s*[|｜┃丨♪♫♬]\s*)"));
    // The artist again at the end ("G.E.M.【...】MV 鄧紫棋").
    const QRegularExpression nameAgain = Pattern(QStringLiteral(R"((?<=[\])】》」』\w])\s+(\p{IsHan}{2,8})$)"));
    const QRegularExpression quotedFirst = Pattern(QStringLiteral(R"re(^(?:"([^"]+)"|“([^“”]+)”)(\s*[(\[（].*)$)re"));
    const QRegularExpression quoted = Pattern(QStringLiteral(R"re(^(?:"([^"]+)"|“([^“”]+)”|‘((?:[^‘’]|(?<=\p{L})’(?=\p{L}))+)’|'((?:[^']|(?<=\p{L})'(?=\p{L}))+)')$)re"));
    // "周杰倫【晴天】", "Eric《...》", "BTS ‘SWIM’": a name, the title in brackets or quotes, and what's after it.
    const QRegularExpression named = Pattern(QStringLiteral(
        R"re(^([^《〈【\[［‘“"「『]*?)\s*(?:《([^《》]+)》|〈([^〈〉]+)〉|【([^【】]+)】|\[([^\[\]]+)]|［([^［］]+)］|‘((?:[^‘’]|(?<=\p{L})’(?=\p{L}))+)’|“([^“”]+)”|"([^"]+)"|(?<=\s)'((?:[^']|(?<=\p{L})'(?=\p{L}))+)'|「([^「」]+)」|『([^『』]+)』)\s*(.*)$)re"));
    // "《Title》- Artist": a dash with no space before it.
    const QRegularExpression closeDash = Pattern(QStringLiteral(R"(([》】])[-–—]\s+)"));
    const QRegularExpression themeName = Pattern(QStringLiteral("(?:電影|电影|電視劇|电视剧|動畫|动画|影集)$"));
    // Between the first artist and the others: "A feat. B", "A & B", "A, B".
    const QRegularExpression guest = Pattern(QStringLiteral(R"(\s+(?i:feat\.?|ft\.?|featuring|with|vs\.?|&|x|and)\s+|\s*[,;、/]\s*)"));
    // After the title: "(feat. B)", "(Live)", "ft. B".
    const QRegularExpression endNote =
        Pattern(QStringLiteral(R"re(\s*(?:[(\[（【][^()\[\]（）【】]*[)\]）】]|\s(?i:feat\.?|ft\.?|featuring)\s.*)\s*$)re"));
    const QRegularExpression andWord = Pattern(QStringLiteral(R"(\s+(?i:and)\s+)"));
    const QRegularExpression latin = Pattern(QStringLiteral(R"([\p{IsLatin}\d'’.&-]+)"));
    const QRegularExpression notLatin = Pattern(QStringLiteral(R"([^\p{IsLatin}\p{IsCommon}\p{IsInherited}]+)"));
    const QRegularExpression featured = Pattern(QStringLiteral(R"(^(?i:feat|ft)(?![\w]))"));

    // Say that it's a video or its quality; one is needed for a bracket to go.
    const QRegularExpression strong = Words({
        "video", "vídeo", "audio", "lyric", "lyrics", "lirik", "mv", "m/v", "visual", "visuals", "visualizer", "visualiser", "videolizer",
        "visualization", "hd", "hq", "uhd", "4k", "1080p", "720p", "subs", "legendado", "letra", "paroles", "clip officiel",
        "動態歌詞", "动态歌词", "歌詞", "歌词", "高音質", "高音质", "高畫質", "高画质", "高清", "無損", "无损", "字幕", "音質", "音质", "去雜音", "去杂音"});
    // May stand next to a strong one, and mean nothing by themselves.
    const QRegularExpression weak = Words({
        "official", "officiel", "oficial", "rasmi", "resmi", "music", "muzik", "musik", "full", "animated", "dance", "performance", "explicit", "color", "colour", "coded",
        "with", "and", "x", "chinese", "english", "pinyin", "romaji", "romanized", "eng", "rom", "kan", "han", "jpn", "kor",
        "官方", "完整版", "完整", "首播", "華納", "华纳", "版"});
    const QRegularExpression languageGaps = Pattern(QStringLiteral(R"([\s/]+)"));

    const QRegularExpression themeWord = Pattern(kTheme + QStringLiteral("|(?i:theme song of)"));
    // "- 電影《...》主題曲" at the end: where the song was used, not its name.
    const QRegularExpression themeTail = Pattern(
        QStringLiteral(R"re([\s\-–—:：|｜]*(?:\p{IsHan}+|Netflix)?\s?(?:《[^《》]+》|〈[^〈〉]+〉|「[^「」]+」|『[^『』]+』|【[^【】]+】|“[^“”]+”)[^\-–—|｜《「『【]{0,12}?(?:)re")
        + kTheme + QStringLiteral(R"()\S{0,12}$)"));
    // Extras that are clear without brackets. "Official" or "lyric" has to be there, so "Stop The Music" keeps its name.
    const QVector<QRegularExpression> tails = {
        Pattern(QStringLiteral(R"((?i)(?<![\p{IsLatin}\d])official\s+(?:(?:hd|4k|animated|performance|dance|stage|english)\s+)*(?:(?:music|lyrics?|lirik)\s+)?)")
                + kKind + QStringLiteral(R"((?:\s+(?:hd|4k))*$)")),
        Pattern(QStringLiteral(R"((?i)(?<![\p{IsLatin}\d])(?:(?:lyrics?|lirik)\s+(?:video|visuali[sz]er)(?:\s+with\s+subs)?|with\s+lyrics|(?:chinese\s+)?(?:pinyin|romanized|english)\s+lyrics)$)")),
        Pattern(QStringLiteral(R"((?i)(?<![\p{IsLatin}\d])official\s+(?:lyrics|lirik)$)")),
        Pattern(QStringLiteral(R"((?i)(?:official\s*)?官方\s*(?:完整版?|高[畫画]?[質质清]|official|hd|\s)*(?:mv)?(?:首播)?$)")),
        Pattern(QStringLiteral(R"((?:動態歌詞|动态歌词)(?:版|\s*(?i:mv|lyrics))?$)")),
    };
    const QRegularExpression middle = Pattern(QStringLiteral(R"((?i)(?<![\p{IsLatin}\d])official\s+(?:(?:music|lyrics?|lirik)\s+)?)") + kKind
                                              + QStringLiteral(R"((?![\p{IsLatin}\d]))"));
    // "... Official Music Video - 末日版": which version it is comes after the extras.
    const QRegularExpression beforeVersion = Pattern(QStringLiteral(R"((?i)\s*official\s+(?:music\s+)?(?:video|mv)\s+[-–—]\s+(?=\S{1,12}版$))"));
    // Only right after a closing bracket or quote ("【晴天】MV"), or for lyrics after "Artist - Title".
    const QRegularExpression shortTail =
        Pattern(QStringLiteral(R"((?i)(?<![\p{IsLatin}\d])(?:(?:music|performance)\s+video|m/?v|visuali[sz]er|lyrics|lirik|hd)$)"));
    const QRegularExpression lyricsTail = Pattern(QStringLiteral(R"((?i)(?<=\s)(?:lyrics|lirik)$)"));
    const QRegularExpression hashtags = Pattern(QStringLiteral(R"((?:\s+#[\p{L}_][^\s#]*){2,}$)"));
    const QRegularExpression notes =
        Pattern(QStringLiteral(R"(\s*(?:[♪♫♬][^♪♫♬]{0,30})?[♪♫♬\x{1F3B5}\x{1F3B6}\s]*[♪♫♬\x{1F3B5}\x{1F3B6}]\s*$)"));
    const QRegularExpression loneOfficial = Pattern(QStringLiteral(R"((?i)[-–—]\s+official$)"));
    // Different recordings: never dropped with the rest of the name.
    const QRegularExpression version = Pattern(QStringLiteral(
        R"((?i)(?<![\p{IsLatin}])(?:live|remix|acoustic|cover|version|ver|session|sessions|remaster|remastered|edit|instrumental|karaoke|nightcore|sped|slowed|reverb|demo|mashup|unplugged|by)(?![\p{IsLatin}])|版|現場|现场)"));
};

const Patterns& Rx()
{
    static const Patterns patterns;
    return patterns;
}

bool Has(const QRegularExpression& pattern, const QString& text)
{
    return pattern.match(text).hasMatch();
}

bool Has(const QString& characters, QChar c)
{
    return characters.contains(c);
}

// The next few are Java's, by UTF-16 unit: half a surrogate pair is never a letter.
bool IsSpace(QChar c)
{
    return c.category() == QChar::Separator_Space || c.category() == QChar::Separator_Line || c.category() == QChar::Separator_Paragraph
        || (c.unicode() >= 0x09 && c.unicode() <= 0x0D) || (c.unicode() >= 0x1C && c.unicode() <= 0x1F);
}

bool IsLetterOrDigit(QChar c)
{
    return c.isLetter() || c.category() == QChar::Number_DecimalDigit;
}

QString Trimmed(const QString& text)
{
    qsizetype start = 0;
    qsizetype end = text.size();
    while (start < end && IsSpace(text.at(start)))
    {
        ++start;
    }
    while (end > start && IsSpace(text.at(end - 1)))
    {
        --end;
    }
    return text.mid(start, end - start);
}

QString TrimmedEnd(QString text, const QString& characters)
{
    while (!text.isEmpty() && Has(characters, text.back()))
    {
        text.chop(1);
    }
    return text;
}

// Half a surrogate pair, from a site's broken text, would stop every pattern.
QString Repaired(QString text)
{
    for (qsizetype i = 0; i < text.size(); ++i)
    {
        if (text.at(i).isHighSurrogate() && i + 1 < text.size() && text.at(i + 1).isLowSurrogate())
        {
            ++i;
        }
        else if (text.at(i).isSurrogate())
        {
            text[i] = QChar(QChar::ReplacementCharacter);
        }
    }
    return text;
}

QString Lowercase(QString text)
{
    // Σ at the end of a word is ς, which QString::toLower() leaves out.
    const auto cased = [&text](qsizetype i) {
        return i >= 0 && i < text.size() && (text.at(i).isUpper() || text.at(i).isLower() || text.at(i).isTitleCase());
    };
    for (qsizetype i = text.indexOf(QChar(0x03A3)); i >= 0; i = text.indexOf(QChar(0x03A3), i + 1))
    {
        if (cased(i - 1) && !cased(i + 1))
        {
            text[i] = QChar(0x03C2);
        }
    }
    return text.toLower();
}

QString WithoutSuffix(const QString& text, QLatin1String suffix)
{
    return text.endsWith(suffix) ? text.chopped(suffix.size()) : text;
}

QString Replaced(QString text, const QRegularExpression& pattern, const QString& with)
{
    return text.replace(pattern, with);
}

QString WithoutAccents(const QString& text)
{
    return Repaired(text).normalized(QString::NormalizationForm_D).remove(Rx().accents);
}

QString NameKey(const QString& name)
{
    const QString text = WithoutSuffix(Lowercase(WithoutAccents(name)), QLatin1String(" - topic")).remove(Rx().channelWords);
    QString key;
    std::copy_if(text.begin(), text.end(), std::back_inserter(key), IsLetterOrDigit);
    return key;
}

QString Han(const QString& text)
{
    QString han;
    std::copy_if(text.begin(), text.end(), std::back_inserter(han), [](QChar c) { return c.script() == QChar::Script_Han; });
    return han;
}

// Equal, or one starts with the other and they're nearly as long ("Juice WRLD" / "JuiceWRLD999").
bool SameArtist(const QString& side, const QString& uploader)
{
    if (side.isEmpty())
    {
        return false;
    }
    if (side == uploader)
    {
        return true;
    }
    const QString& shorter = side.size() <= uploader.size() ? side : uploader;
    const QString& longer = side.size() <= uploader.size() ? uploader : side;
    return shorter.size() >= 4 && longer.startsWith(shorter) && shorter.size() * 10 >= longer.size() * 6;
}

// What video sites add to a song's name, found by its words. Anything with an unknown word stays.

QString Plain(const QString& text)
{
    return Lowercase(text.normalized(QString::NormalizationForm_KC)).replace('_', ' ').replace(QChar(0x29F8), '/');
}

// Whether `inner`, the text of one bracket, is only words about the video. `uploader`'s name may be in it too.
bool IsExtra(const QString& inner, const QString& uploader)
{
    static const QSet<QString> kLanguages = {"chinese", "english", "pinyin", "romaji", "romanized", "eng", "rom", "kan", "han", "jpn", "kor"};
    QString text = Trimmed(Plain(inner));
    if (text == QLatin1String("official") || text == QStringLiteral("官方"))
    {
        return true;
    }
    const QString channel = Trimmed(Plain(uploader));
    if (channel.size() >= 4)
    {
        text.replace(channel, QStringLiteral(" "));
    }
    const QStringList languages = text.split(Rx().languageGaps, Qt::SkipEmptyParts);
    if (languages.size() >= 2 && std::all_of(languages.begin(), languages.end(), [](const QString& l) { return kLanguages.contains(l); }))
    {
        return true;
    }
    const QString withoutStrong = Replaced(text, Rx().strong, QStringLiteral(" "));
    if (withoutStrong == text)
    {
        return false;
    }
    const QString left = Replaced(withoutStrong, Rx().weak, QStringLiteral(" "));
    return std::none_of(left.begin(), left.end(), IsLetterOrDigit);
}

// "(電影《...》主題曲)": what the song was used in.
bool IsThemeNote(const QString& inner)
{
    return Has(Rx().themeWord, inner);
}

// A part between "|" that's only about where the song was used.
bool IsThemePart(const QString& part)
{
    return Rx().themeTail.match(part).capturedStart() == 0 || part.startsWith(QLatin1String("Theme Song of"), Qt::CaseInsensitive);
}

// Without "Official Music Video" in the middle of it.
QString WithoutMiddle(const QString& text)
{
    return Trimmed(Replaced(Replaced(text, Rx().middle, QStringLiteral(" ")), Rx().spaces, QStringLiteral(" ")));
}

// A line of the lyrics in quotes, after "Artist - Title": a sentence, so long and with a pause in it.
bool IsLyricLine(QChar open, const QString& inner)
{
    if (!Has(QStringLiteral("「『【(（"), open))
    {
        return false;
    }
    const QString trimmed = Trimmed(inner);
    return Han(inner).size() >= 8
        && std::any_of(trimmed.begin(), trimmed.end(), [](QChar c) { return IsSpace(c) || Has(QStringLiteral("，。,、"), c); })
        && std::none_of(inner.begin(), inner.end(), [](QChar c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); });
}

std::optional<QString> Cut(const QString& text, const QRegularExpression& tail)
{
    const qsizetype at = tail.match(text).capturedStart();
    if (at < 0)
    {
        return std::nullopt;
    }
    QString before = text.left(at);
    while (!before.isEmpty() && IsSpace(before.back()))
    {
        before.chop(1);
    }
    const QString left = TrimmedEnd(before, kEdges);
    if (left.isEmpty() || Has(Rx().loneOfficial, left))
    {
        return std::nullopt;
    }
    // "Artist - Official Video": the name would be gone, unless it's in brackets before it.
    const bool separator = before.size() > left.size() && Has(kDashes, before.back());
    if (separator && !Has(kClosers, left.back()) && !left.contains(QLatin1String(" - ")))
    {
        return std::nullopt;
    }
    return left;
}

// Without the extras at its end; never empty, and never without the title in "Artist - Title".
QString WithoutTail(const QString& text)
{
    const Patterns& rx = Rx();
    QString now = Replaced(text, rx.beforeVersion, QStringLiteral(" "));
    const auto next = [&rx](const QString& now) -> std::optional<QString> {
        for (const QRegularExpression* tail : {&rx.notes, &rx.hashtags, &rx.themeTail, &rx.tails[0], &rx.tails[1], &rx.tails[2], &rx.tails[3], &rx.tails[4]})
        {
            if (const auto cut = Cut(now, *tail))
            {
                return cut;
            }
        }
        if (const auto cut = Cut(now, rx.shortTail); cut && Has(kClosers, cut->back()))
        {
            return cut;
        }
        const auto cut = Cut(now, rx.lyricsTail);
        const bool afterName = cut
            && (cut->contains(QLatin1String(" - ")) || cut->contains(QStringLiteral(" – ")) || Has(kClosers, cut->back()));
        return afterName ? cut : std::nullopt;
    };
    while (const auto shorter = next(now))
    {
        now = *shorter;
    }
    return now;
}

bool IsOnlyTail(const QString& text)
{
    const auto& tails = Rx().tails;
    return std::any_of(tails.begin(), tails.end(), [&text](const QRegularExpression& tail) { return tail.match(text).capturedStart() == 0; });
}

bool IsVersion(const QString& text)
{
    return Has(Rx().version, text);
}

// Artist and title

using Sides = std::pair<QString, QString>;

struct Range
{
    qsizetype start;
    qsizetype end;
};

QVector<Range> TopLevel(const QRegularExpression& separator, const QString& text)
{
    QVector<int> depthAt(text.size() + 1, 0);
    int depth = 0;
    for (qsizetype i = 0; i < text.size(); ++i)
    {
        depth += Has(kOpen, text.at(i)) ? 1 : 0;
        depthAt[i] = depth;
        depth = Has(kClose, text.at(i)) ? std::max(0, depth - 1) : depth;
    }
    QVector<Range> found;
    for (auto matches = separator.globalMatch(text); matches.hasNext();)
    {
        const QRegularExpressionMatch match = matches.next();
        if (depthAt[match.capturedStart()] == 0)
        {
            found.append({match.capturedStart(), match.capturedEnd()});
        }
    }
    return found;
}

// Everything before each separator and everything after.
// Only those outside brackets count: "Song (A - B Remix)" is one title.
QVector<Sides> Cuts(const QString& text)
{
    QVector<Sides> cuts;
    for (const Range& range : TopLevel(Rx().separator, text))
    {
        const Sides sides(Trimmed(text.left(range.start)), Trimmed(text.mid(range.end)));
        if (!sides.first.isEmpty() && !sides.second.isEmpty())
        {
            cuts.append(sides);
        }
    }
    return cuts;
}

struct Segment
{
    QString text;
    std::optional<QString> inner; // for a bracketed segment
};

// Plain text and top-level bracketed parts; nothing if the brackets don't match.
std::optional<QVector<Segment>> BracketSegments(const QString& text)
{
    QVector<Segment> segments;
    QString stack;
    qsizetype start = 0;
    qsizetype openAt = -1;
    for (qsizetype i = 0; i < text.size(); ++i)
    {
        const QChar c = text.at(i);
        if (const qsizetype open = kOpen.indexOf(c); open >= 0)
        {
            if (stack.isEmpty())
            {
                if (i > start)
                {
                    segments.append({text.mid(start, i - start), std::nullopt});
                }
                openAt = i;
            }
            stack.append(kClose.at(open));
        }
        else if (Has(kClose, c))
        {
            if (stack.isEmpty() || stack.back() != c)
            {
                return std::nullopt;
            }
            stack.chop(1);
            if (stack.isEmpty())
            {
                segments.append({text.mid(openAt, i + 1 - openAt), text.mid(openAt + 1, i - openAt - 1)});
                start = i + 1;
            }
        }
    }
    if (!stack.isEmpty())
    {
        return std::nullopt;
    }
    if (start < text.size())
    {
        segments.append({text.mid(start), std::nullopt});
    }
    return segments;
}

// "Artist - Title | Album" -> "Artist - Title". Second: whether it's still unclear what the parts are.
std::pair<QString, bool> WithoutPipes(const QString& text, const QString& uploader)
{
    const QVector<Range> bars = TopLevel(Rx().pipe, text);
    if (bars.isEmpty())
    {
        return {text, false};
    }
    QStringList parts;
    qsizetype start = 0;
    for (const Range& bar : bars)
    {
        parts << Trimmed(text.mid(start, bar.start - start));
        start = bar.end;
    }
    parts << Trimmed(text.mid(start));
    QStringList named;
    for (const QString& part : std::as_const(parts))
    {
        if (!part.isEmpty() && !IsExtra(part, QString()) && !IsThemePart(part))
        {
            named << WithoutTail(part);
        }
    }
    if (named.size() < 2)
    {
        return {named.isEmpty() ? text : named.first(), false};
    }
    const QString key = NameKey(uploader);
    if (key.size() >= 2)
    {
        // The channel is one of the parts: the other one is the title, by the channel.
        QStringList others;
        for (qsizetype i = 0; i < named.size(); ++i)
        {
            const QVector<Sides> cuts = Cuts(named[i]);
            const bool onlyAName = std::all_of(cuts.begin(), cuts.end(), [i](const Sides& cut) { return i > 0 && IsVersion(cut.second); });
            if (!onlyAName || !SameArtist(NameKey(named[i]), key))
            {
                others << named[i];
            }
        }
        if (others.size() == 1)
        {
            return {others.first(), false};
        }
    }
    const QString& first = named.first();
    if (std::any_of(named.begin() + 1, named.end(), IsVersion))
    {
        return {text, true};
    }
    const bool clear = !Cuts(first).isEmpty() || Has(Rx().quoted, first)
        || (key.size() >= 4 && std::any_of(named.begin() + 1, named.end(), [&key](const QString& part) { return NameKey(part).contains(key); }))
        || (first.contains(QChar(u'《')) && (first.startsWith(QChar(u'《')) || Has(Rx().named, first)))
        || (first != parts.first() && Has(Rx().named, first));
    return clear ? std::pair(first, false) : std::pair(text, true);
}

// The channel's spelling when both name the same artist ("Eric周興哲" / "周興哲 Eric Chou"), so one artist stays one.
QString ArtistName(const QString& name, const QString& uploader)
{
    if (name.isEmpty())
    {
        return uploader;
    }
    const QString channel = NameKey(uploader);
    if (channel.isEmpty())
    {
        return name;
    }
    const QString key = NameKey(name);
    if (SameArtist(key, channel))
    {
        return channel.size() >= key.size() ? uploader : name;
    }
    const QString shared = Han(name);
    return shared.size() >= 2 && shared == Han(uploader) ? uploader : name;
}

struct Found
{
    QString artist;
    QString title;
    bool review;
};

// Nothing when the name isn't written that way. `before`: with its extras still there.
std::optional<Found> TitleInBrackets(const QString& text, const QString& before, const QString& uploader)
{
    const Patterns& rx = Rx();
    if (!TopLevel(rx.separator, text).isEmpty()
        && Has(rx.separator, text.section(QChar(u'《'), 0, 0).section(QChar(u'【'), 0, 0)))
    {
        return std::nullopt;
    }
    const QRegularExpressionMatch match = rx.named.match(text);
    if (!match.hasMatch())
    {
        return std::nullopt;
    }
    const QString name = Trimmed(TrimmedEnd(Trimmed(match.captured(1)), QStringLiteral("-–—:：")));
    int group = 2;
    while (!match.hasCaptured(group))
    {
        ++group;
    }
    const QString title = Trimmed(match.captured(group));
    QString rest = WithoutMiddle(match.captured(13));
    // Only 《》 and 〈〉 always hold a name. The others do when a video's extras came after them.
    const bool hadExtras = before.size() > text.size();
    const QString channel = NameKey(uploader);
    const bool byChannel = group >= 11 && !name.isEmpty() && SameArtist(NameKey(name), channel);
    if (title.isEmpty() || (group > 3 && !hadExtras && !byChannel))
    {
        return std::nullopt;
    }
    if (name.contains('-') && group <= 3 && Has(rx.themeName, name))
    {
        return std::nullopt;
    }
    // "《Title》Artist ...", by that artist's channel.
    if (name.isEmpty() && group == 2 && channel.size() >= 2 && NameKey(rest).contains(channel))
    {
        return Found{uploader, title, false};
    }
    if (name.isEmpty() && (uploader.isEmpty() || group <= 6))
    {
        return std::nullopt;
    }
    // The channel's name again ("... [HD] 鄧紫棋").
    if (const QString key = NameKey(rest); key.size() >= 2 && channel.contains(key))
    {
        rest.clear();
    }
    const bool understood = rest.isEmpty() || Has(rx.featured, rest) || (rest.size() <= 20 && IsVersion(rest));
    // A whole sentence after the title is the video's description.
    const QString full = rest.isEmpty() || (!understood && rest.size() > 12) ? title : title + ' ' + rest;
    return Found{ArtistName(name, uploader), full, !understood};
}

// How an artist may be written in the table: "周杰倫 Jay Chou" as either name, "A feat. B" and "BTS (방탄소년단)" as the first.
QStringList ArtistForms(const QString& side)
{
    const Patterns& rx = Rx();
    // "She And Him" is "She & Him", and only the word counts when names are compared.
    const QString whole = Replaced(side, rx.andWord, QStringLiteral(" & "));
    const qsizetype guest = rx.guest.match(side).capturedStart();
    const QString first = Replaced(guest < 0 ? side : side.left(guest), rx.endNote, QString());
    const QString latin = Trimmed(Replaced(first, rx.notLatin, QStringLiteral(" ")));
    const QString other = Trimmed(Replaced(first, rx.latin, QString()));
    const auto isLetter = [](QChar c) { return c.isLetter(); };
    QStringList forms = {side, whole, first};
    if (std::any_of(latin.begin(), latin.end(), isLetter) && std::any_of(other.begin(), other.end(), isLetter))
    {
        forms << latin << other;
    }
    forms.removeDuplicates();
    return forms;
}

QStringList TitleForms(const QString& side)
{
    const QString name = Replaced(side, Rx().endNote, QString());
    QStringList forms = ArtistForms(name.isEmpty() ? side : name) << side;
    forms.removeDuplicates();
    return forms;
}

// Artist and title by who made what, then by which side is more an artist's name than a title; nothing when that doesn't tell.
std::optional<Sides> ByNames(const QVector<Sides>& candidates, const ArtistNames& names)
{
    const auto made = [&names](const QString& artist, const QString& title) {
        const QStringList titles = TitleForms(title);
        for (const QString& by : ArtistForms(artist))
        {
            if (std::any_of(titles.begin(), titles.end(), [&](const QString& form) { return names.made(by, form); }))
            {
                return true;
            }
        }
        return false;
    };
    const auto artistness = [&names](const QString& side) {
        int most = -15;
        for (const QString& form : ArtistForms(side))
        {
            most = std::max(most, names.known(form) - names.titled(form));
        }
        return most;
    };
    const auto surelyArtist = [&names](const QString& side) {
        const QStringList forms = ArtistForms(side);
        return std::any_of(forms.begin(), forms.end(), [&names](const QString& form) {
            return names.titled(form) <= kRarelyATitle && names.known(form) - names.titled(form) >= kAnArtist;
        });
    };
    for (const auto& [left, right] : candidates)
    {
        const bool forward = made(left, right);
        const bool backward = made(right, left);
        if (forward && backward)
        {
            return artistness(right) >= artistness(left) + kClearlyMore ? Sides(right, left) : Sides(left, right);
        }
        if (forward)
        {
            return Sides(left, right);
        }
        if (backward && artistness(right) + kClearlyMore > artistness(left))
        {
            return Sides(right, left);
        }
    }
    if (candidates.size() > 1)
    {
        for (const Sides& sides : candidates)
        {
            if (surelyArtist(sides.first) && !surelyArtist(sides.second))
            {
                return sides;
            }
        }
        return std::nullopt;
    }
    const auto& [left, right] = candidates.first();
    if (surelyArtist(right) && artistness(right) >= artistness(left) + kClearlyMore)
    {
        return Sides(right, left);
    }
    return std::nullopt;
}

// “Title” or 【Title】 with nothing beside it: the marks aren't part of the name.
QString WithoutMarks(const QString& whole, bool hasArtist)
{
    if (const QRegularExpressionMatch match = Rx().quoted.match(whole); match.hasMatch())
    {
        for (int group = 1; group <= 4; ++group)
        {
            if (!match.captured(group).isEmpty())
            {
                return match.captured(group);
            }
        }
    }
    if (const auto segments = BracketSegments(whole);
        segments && segments->size() == 1 && hasArtist && segments->first().inner && Has(QStringLiteral("《〈【「『"), whole.at(0)))
    {
        return *segments->first().inner;
    }
    if (const QRegularExpressionMatch match = Rx().quotedFirst.match(whole); match.hasMatch())
    {
        return match.captured(1) + match.captured(2) + match.captured(3);
    }
    return whole;
}

// Artist and title from "A - B", using the uploader as evidence for which is which.
TitleSuggestion Split(const QString& text, const QString& uploader, TitleOrder order, const QString& original, const QStringList& removed,
                      const QSet<QString>& knownArtists, const ArtistNames* names, bool unsure)
{
    const auto result = [&](const QString& artist, const QString& title, bool review) {
        const QString by = Trimmed(artist);
        const QString whole = Trimmed(title);
        QString name = Trimmed(WithoutMarks(whole, !by.isEmpty()));
        if (name.isEmpty())
        {
            name = whole;
        }
        return TitleSuggestion{by, name, removed, review || unsure, name != Trimmed(original) || by != uploader};
    };

    const QVector<Sides> candidates = Cuts(Replaced(text, Rx().closeDash, QStringLiteral("\\1 - ")));
    if (candidates.isEmpty())
    {
        return result(uploader, text, false);
    }
    const QString uploaderKey = NameKey(uploader);
    if (uploaderKey.size() >= 2)
    {
        // The uploader is one side: that side is the artist, whatever the order setting says.
        for (const Sides& sides : candidates)
        {
            if (SameArtist(NameKey(sides.first), uploaderKey))
            {
                return result(sides.first, sides.second, false);
            }
        }
        for (auto sides = candidates.rbegin(); sides != candidates.rend(); ++sides)
        {
            if (SameArtist(NameKey(sides->second), uploaderKey))
            {
                return result(sides->second, sides->first, false);
            }
        }
    }
    const auto& [left, right] = candidates.first();
    const bool several = candidates.size() > 1;
    if (!several && IsOnlyTail(right))
    {
        return result(uploader, left, true);
    }
    if (order == TitleOrder::Automatic)
    {
        // “Title” - Artist: the title is the one in quotes.
        const auto marked = [](const QString& side) {
            return Has(Rx().quoted, side) || (side.startsWith(QChar(u'《')) && side.endsWith(QChar(u'》')));
        };
        if (!several && marked(left) && !marked(right))
        {
            return result(right, left, false);
        }
        // An artist who's already in the library, on one side only.
        if (!several && knownArtists.contains(NameKey(right)) && !knownArtists.contains(NameKey(left)))
        {
            return result(right, left, false);
        }
        if (names)
        {
            if (const auto sides = ByNames(candidates, *names))
            {
                return result(sides->first, sides->second, false);
            }
        }
    }
    if (order == TitleOrder::TitleFirst)
    {
        return result(candidates.last().second, candidates.last().first, several);
    }
    // Artists rarely have " - " in their name, titles more often: split at the first one.
    return result(left, right, several && order == TitleOrder::Automatic);
}

}

QStringList DefaultTitlePhrases()
{
    return {"Official Video", "Official Music Video", "Official Audio", "Official Lyric Video", "Official Visualizer", "Official Visualiser",
            "Music Video", "Music Visualization", "Lyric Video", "Lyrics", "Audio", "Video", "Visualizer", "MV", "HD", "4K", "Explicit"};
}

QStringList TitleRules::phrases() const
{
    QStringList all;
    for (const QString& phrase : DefaultTitlePhrases())
    {
        if (!disabled.contains(phrase))
        {
            all << phrase;
        }
    }
    return all + custom;
}

QString PhraseKey(const QString& phrase)
{
    return Trimmed(Replaced(Lowercase(WithoutAccents(phrase)), Rx().phraseGaps, QStringLiteral(" ")));
}

QString ArtistKey(const QString& name)
{
    return NameKey(name);
}

TitleCleaner::TitleCleaner(const TitleRules& rules) : m_rules(rules)
{
    for (const QString& phrase : m_rules.phrases())
    {
        m_phraseKeys.insert(PhraseKey(phrase));
    }
    m_phraseKeys.remove(QString(""));
    for (const QString& phrase : m_rules.disabled)
    {
        m_disabledKeys.insert(PhraseKey(phrase));
    }
}

TitleSuggestion TitleCleaner::suggest(const QString& rawTitle, const QString& uploader, const QSet<QString>& knownArtists,
                                      const ArtistNames* names) const
{
    const QString original = Repaired(rawTitle);
    const QString by = Trimmed(WithoutSuffix(Trimmed(Repaired(uploader)), QLatin1String(" - Topic")));
    const TitleSuggestion unchanged{by, Trimmed(original), {}, false, false};
    const QString text = Trimmed(Replaced(original, Rx().spaces, QStringLiteral(" ")));
    if (!m_rules.enabled || text.isEmpty() || text.size() > kMaxLength)
    {
        return unchanged;
    }

    // Drop the brackets that hold exactly a phrase to remove.
    const auto segments = BracketSegments(text);
    if (!segments)
    {
        return Split(text, by, m_rules.order, original, {}, knownArtists, names, true);
    }
    QStringList removed;
    QString kept;
    for (const Segment& segment : *segments)
    {
        bool extra = false;
        if (segment.inner)
        {
            const QString& inner = *segment.inner;
            const QChar open = segment.text.at(0);
            const QString key = PhraseKey(inner);
            const bool alwaysAName = open == QChar(u'《') || open == QChar(u'〈');
            extra = !m_disabledKeys.contains(key)
                && (m_phraseKeys.contains(key)
                    || (!alwaysAName
                        && (IsExtra(inner, by) || IsThemeNote(inner) || (Has(Rx().separator, kept) && IsLyricLine(open, inner)))));
        }
        if (extra)
        {
            removed << Trimmed(*segment.inner);
            kept += ' ';
        }
        else
        {
            kept += segment.text;
        }
    }
    const QString cleaned = Trimmed(TrimmedEnd(Trimmed(Replaced(kept, Rx().spaces, QStringLiteral(" "))), QStringLiteral("-–—|｜ ")));
    // Nothing left (the whole title was "(Official Video)"): keep the original.
    if (cleaned.isEmpty())
    {
        return Split(text, by, m_rules.order, original, {}, knownArtists, names, false);
    }

    // Extras without brackets, and what follows a "|".
    QString once = cleaned;
    if (cleaned.contains(QChar(u'【')) || cleaned.contains(QChar(u'《')))
    {
        const QRegularExpressionMatch again = Rx().nameAgain.match(cleaned);
        if (again.hasMatch() && NameKey(by).contains(NameKey(again.captured(1))))
        {
            once = cleaned.left(again.capturedStart());
        }
    }
    const auto [named, unsure] = WithoutPipes(WithoutTail(once), by);
    const QString shorter = WithoutTail(named);
    // A phrase the user turned off stays without brackets too.
    const bool turnedOff = cleaned.startsWith(shorter) && m_disabledKeys.contains(PhraseKey(cleaned.mid(shorter.size())));
    const QString body = turnedOff ? cleaned : shorter;
    if (body.size() < cleaned.size() && cleaned.startsWith(body))
    {
        static const QString kAround = QStringLiteral(" -–—|｜");
        QString tail = TrimmedEnd(cleaned.mid(body.size()), kAround);
        while (!tail.isEmpty() && Has(kAround, tail.front()))
        {
            tail.remove(0, 1);
        }
        if (!tail.isEmpty())
        {
            removed << tail;
        }
    }

    // The title in brackets after the artist, as most Chinese, Japanese and Korean uploads are named.
    if (const auto found = TitleInBrackets(body, cleaned, by))
    {
        return {found->artist, found->title, removed, found->review, found->title != Trimmed(original) || found->artist != by};
    }
    return Split(body, by, m_rules.order, original, removed, knownArtists, names, unsure);
}

}
