#include "dusktune/lyrics_editing.hpp"

#include <QRegularExpression>

#include <algorithm>

namespace dusktune {

namespace {

qint64 TagMs(const QRegularExpressionMatch& match)
{
    const QString fraction = (match.captured(3) + QStringLiteral("000")).left(3);
    return match.captured(1).toLongLong() * 60000 + match.captured(2).toLongLong() * 1000 + fraction.toLongLong();
}

QString LrcTag(QChar open, qint64 ms, QChar close)
{
    const qint64 centis = (qMax<qint64>(0, ms) + 5) / 10;
    return QStringLiteral("%1%2:%3.%4%5").arg(open).arg(centis / 6000, 2, 10, QLatin1Char('0'))
        .arg(centis / 100 % 60, 2, 10, QLatin1Char('0')).arg(centis % 100, 2, 10, QLatin1Char('0')).arg(close);
}

// "<00:12.00>Hello <00:12.50>world" -> (12000, "Hello "), (12500, "world").
QVector<LyricWord> ParseWords(const QString& content, const QRegularExpression& tag)
{
    QVector<LyricWord> words;
    QRegularExpressionMatchIterator it = tag.globalMatch(content);
    while (it.hasNext())
    {
        const QRegularExpressionMatch match = it.next();
        const qsizetype end = it.hasNext() ? it.peekNext().capturedStart() : content.size();
        const QString word = content.mid(match.capturedEnd(), end - match.capturedEnd());
        if (!word.isEmpty())
        {
            words << LyricWord{TagMs(match), word};
        }
    }
    return words;
}

}

QVector<EditLyricLine> EditLinesFrom(const LyricsResult& lyrics, int offsetMs)
{
    static const QRegularExpression timeTag(QStringLiteral(R"(\[(\d{1,3}):(\d{2})(?:[.:](\d{1,3}))?\])"));
    static const QRegularExpression wordTag(QStringLiteral(R"(<(\d{1,3}):(\d{2})(?:[.:](\d{1,3}))?>)"));
    static const QRegularExpression offsetTag(QStringLiteral(R"(\[offset:\s*([+-]?\d+)\s*\])"), QRegularExpression::CaseInsensitiveOption);

    QVector<EditLyricLine> lines;
    qint64 fileOffset = 0; // + = earlier, as in the .lrc format
    if (lyrics.synced)
    {
        for (const QString& raw : lyrics.rawText.split('\n'))
        {
            if (const QRegularExpressionMatch offset = offsetTag.match(raw); offset.hasMatch())
            {
                fileOffset = offset.captured(1).toLongLong();
                continue;
            }
            QVector<qint64> times;
            qsizetype consumed = 0;
            QRegularExpressionMatchIterator it = timeTag.globalMatch(raw);
            while (it.hasNext())
            {
                const QRegularExpressionMatch match = it.next();
                if (match.capturedStart() != consumed)
                {
                    break; // the tags run together from the start of the line
                }
                times << TagMs(match);
                consumed = match.capturedEnd();
            }
            const QString content = raw.mid(consumed);
            QString text = content;
            text.remove(wordTag);
            for (qint64 ms : times)
            {
                EditLyricLine line{ms, text.trimmed(), ParseWords(content, wordTag)};
                if (ms != times.first())
                {
                    // Repeated at another time: the words keep their spacing there.
                    for (LyricWord& word : line.words)
                    {
                        word.ms += ms - times.first();
                    }
                }
                lines << line;
            }
        }
        std::stable_sort(lines.begin(), lines.end(), [](const EditLyricLine& a, const EditLyricLine& b) { return a.ms < b.ms; });
        ShiftLyrics(lines, offsetMs - fileOffset);
    }
    if (lines.isEmpty())
    {
        static const QRegularExpression infoTag(QStringLiteral(R"(^\[[a-zA-Z]+:.*\]$)")); // [ar:...]
        for (const QString& raw : lyrics.rawText.split('\n'))
        {
            const QString text = raw.trimmed();
            if (!text.isEmpty() && !infoTag.match(text).hasMatch())
            {
                lines << EditLyricLine{-1, text, {}};
            }
        }
    }
    return lines;
}

void SetLyricTime(EditLyricLine& line, qint64 ms)
{
    const qint64 time = qMax<qint64>(0, ms);
    const qint64 delta = line.isTimed() ? time - line.ms : 0;
    line.ms = time;
    for (LyricWord& word : line.words)
    {
        word.ms = qMax<qint64>(0, word.ms + delta);
    }
}

void ShiftLyrics(QVector<EditLyricLine>& lines, qint64 deltaMs)
{
    for (EditLyricLine& line : lines)
    {
        if (!line.isTimed())
        {
            continue;
        }
        line.ms = qMax<qint64>(0, line.ms + deltaMs);
        for (LyricWord& word : line.words)
        {
            word.ms = qMax<qint64>(0, word.ms + deltaMs);
        }
    }
}

int CurrentLyricLine(const QVector<EditLyricLine>& lines, qint64 ms)
{
    int current = -1;
    for (int i = 0; i < lines.size(); ++i)
    {
        if (lines[i].isTimed() && lines[i].ms <= ms)
        {
            current = i;
        }
    }
    return current;
}

QString FormatLrc(const QVector<EditLyricLine>& lines, const QString& title, const QString& artist)
{
    QString text;
    if (!title.trimmed().isEmpty())
    {
        text += QStringLiteral("[ti:") + title + QStringLiteral("]\n");
    }
    if (!artist.trimmed().isEmpty())
    {
        text += QStringLiteral("[ar:") + artist + QStringLiteral("]\n");
    }
    qint64 last = 0;
    for (const EditLyricLine& line : lines)
    {
        last = line.isTimed() ? line.ms : last;
        text += LrcTag('[', last, ']');
        if (line.words.isEmpty())
        {
            text += line.text;
        }
        for (const LyricWord& word : line.words)
        {
            text += LrcTag('<', word.ms, '>') + word.text;
        }
        text += '\n';
    }
    return text;
}

}
