#include "dusktune/lyrics_provider.hpp"
#include "dusktune/app_files.hpp"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QDir>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QStringList>
#include <QStringDecoder>

#include <algorithm>
#include <optional>

namespace dusktune {

namespace {

// A BOM wins, then strict UTF-8, then the system codepage: .lrc and .txt files come from all over.
// Opened as binary: QIODevice::Text strips \r from raw bytes, which corrupts UTF-16.
QString ReadWholeFile(const QString& path)
{
    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly))
    {
        return QString();
    }
    const QByteArray bytes = file.readAll();

    QString text;
    if (std::optional<QStringConverter::Encoding> bom = QStringConverter::encodingForData(bytes))
    {
        QStringDecoder decoder(*bom);
        text = decoder(bytes);
    }
    else
    {
        QStringDecoder decoder(QStringConverter::Utf8);
        text = decoder(bytes);
        if (decoder.hasError())
        {
            text = QString::fromLocal8Bit(bytes);
        }
    }
    text.replace("\r\n", "\n");
    return text;
}

QString CacheDir()
{
    QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("Dusktune/lyrics");
    QDir().mkpath(dir);
    return dir;
}

// Next to the settings, not in %TEMP%, which gets cleaned.
QString EditedDir()
{
    return AppDataFolder() + "/lyrics";
}

// Hashed, so special characters in the path don't matter.
QString CacheKeyFor(const QString& trackPath)
{
    return QString::fromLatin1(QCryptographicHash::hash(trackPath.toUtf8(), QCryptographicHash::Md5).toHex());
}

}

QVector<SyncedLyricLine> ParseSyncedLyrics(const QString& lrcText)
{
    // [mm:ss] or [mm:ss.xx]; a line can have several ("[00:12.00][00:45.30]word").
    static const QRegularExpression tagPattern(R"(\[(\d{1,3}):(\d{2})(?:[.:](\d{1,3}))?\])");
    // Enhanced .lrc also times each word, "<00:12.50>": not shown.
    static const QRegularExpression wordPattern(R"(<\d{1,3}:\d{2}(?:[.:]\d{1,3})?>)");
    // In ms, for every line; + = earlier.
    static const QRegularExpression offsetPattern(R"(\[offset:\s*([+-]?\d+)\s*\])", QRegularExpression::CaseInsensitiveOption);

    QVector<SyncedLyricLine> lines;
    float offsetSeconds = 0.0f;
    for (const QString& rawLine : lrcText.split('\n'))
    {
        if (const QRegularExpressionMatch offset = offsetPattern.match(rawLine); offset.hasMatch())
        {
            offsetSeconds = offset.captured(1).toInt() / 1000.0f;
            continue;
        }
        QVector<float> timestamps;
        int consumedUpTo = 0;

        QRegularExpressionMatchIterator it = tagPattern.globalMatch(rawLine);
        while (it.hasNext())
        {
            QRegularExpressionMatch match = it.next();
            if (match.capturedStart() != consumedUpTo)
            {
                break; // the tags run together from the start of the line
            }

            int minutes = match.captured(1).toInt();
            int seconds = match.captured(2).toInt();
            QString fraction = match.captured(3);

            float frac = 0.0f;
            if (!fraction.isEmpty())
            {
                int divisor = 1;
                for (int i = 0; i < fraction.length(); ++i)
                {
                    divisor *= 10;
                }
                frac = static_cast<float>(fraction.toInt()) / divisor;
            }

            timestamps << (minutes * 60.0f + seconds + frac);
            consumedUpTo = match.capturedEnd();
        }

        if (timestamps.isEmpty())
        {
            continue; // plain text, or a tag like [ar:...]
        }

        QString text = rawLine.mid(consumedUpTo).remove(wordPattern).trimmed();
        for (float seconds : timestamps)
        {
            lines.append({seconds, text});
        }
    }

    if (offsetSeconds != 0.0f)
    {
        for (SyncedLyricLine& line : lines)
        {
            line.seconds = std::max(0.0f, line.seconds - offsetSeconds);
        }
    }
    std::sort(lines.begin(), lines.end(), [](const SyncedLyricLine& a, const SyncedLyricLine& b) {
        return a.seconds < b.seconds;
    });
    return lines;
}

LyricsResult ReadSidecarLyrics(const QString& trackPath)
{
    QFileInfo info(trackPath);
    QString base = info.dir().filePath(info.completeBaseName());

    QString lrcText = ReadWholeFile(base + ".lrc");
    if (!lrcText.isEmpty())
    {
        return {lrcText, true};
    }

    QString txtText = ReadWholeFile(base + ".txt");
    if (!txtText.isEmpty())
    {
        return {txtText.trimmed(), false};
    }
    return {};
}

LyricsResult ReadCachedLyrics(const QString& trackPath)
{
    QString key = CacheKeyFor(trackPath);
    const QString edited = ReadWholeFile(EditedDir() + "/" + key + ".lrc");
    if (!edited.isEmpty())
    {
        return {edited, true};
    }
    QString dir = CacheDir();

    QString lrcText = ReadWholeFile(dir + "/" + key + ".lrc");
    if (!lrcText.isEmpty())
    {
        return {lrcText, true};
    }

    QString txtText = ReadWholeFile(dir + "/" + key + ".txt");
    if (!txtText.isEmpty())
    {
        return {txtText.trimmed(), false};
    }
    return {};
}

bool SaveEditedLyrics(const QString& trackPath, const QString& lrcText)
{
    QDir().mkpath(EditedDir());
    QSaveFile file(EditedDir() + "/" + CacheKeyFor(trackPath) + ".lrc");
    return file.open(QIODevice::WriteOnly) && file.write(lrcText.toUtf8()) >= 0 && file.commit();
}

void WriteCachedLyrics(const QString& trackPath, const QString& lyricsText, bool synced)
{
    if (lyricsText.trimmed().isEmpty())
    {
        return;
    }

    QString path = CacheDir() + "/" + CacheKeyFor(trackPath) + (synced ? ".lrc" : ".txt");
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        file.write(lyricsText.toUtf8());
    }
    // A failed write only means no cache next time.
}

}