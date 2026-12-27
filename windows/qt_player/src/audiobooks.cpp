#include "dusktune/audiobooks.hpp"
#include "dusktune/app_files.hpp"
#include "dusktune/track_metadata.hpp"

#include <QCollator>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <taglib/fileref.h>
#include <taglib/tag.h>
#include <taglib/tpropertymap.h>

#include <algorithm>

namespace dusktune {

namespace {

// Past this, "previous" restarts the chapter, like the previous-song button.
constexpr double kRestartSeconds = 3.0;

// "2.mp3" before "10.mp3".
QCollator NaturalCollator()
{
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    return collator;
}

// Relative to the root, without the disc: "Dune/CD 1" and "Dune CD1" are both "Dune".
QString BookFolder(const QString& folder)
{
    static const QRegularExpression disc(QStringLiteral("^(cd|dis[ck]|part|tape|side)[ _.-]*\\d+$"),
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression discSuffix(QStringLiteral("^(.*[^\\s_(\\[-])[\\s_(\\[-]+(cd|dis[ck])[ _.-]*\\d+[)\\]]?$"),
                                               QRegularExpression::CaseInsensitiveOption);
    const int slash = folder.lastIndexOf('/');
    const QString name = folder.mid(slash + 1);
    if (slash > 0 && disc.match(name).hasMatch())
    {
        return folder.left(slash);
    }
    if (const QRegularExpressionMatch match = discSuffix.match(name); match.hasMatch())
    {
        return folder.left(slash + 1) + match.captured(1);
    }
    return folder;
}

// The Album tag without its disc: "Dune (Disc 1)" and "Dune (Disc 2)" are both "Dune".
QString BookAlbum(const TrackInfo& track)
{
    return BookFolder(track.album.trimmed());
}

QString FileTitle(const TrackInfo& track)
{
    const QFileInfo file(track.path);
    // Untagged files have their file name as the title.
    return track.title.isEmpty() || track.title == file.fileName() ? file.completeBaseName() : track.title;
}

AudiobookPart ReadPart(const QString& path)
{
    AudiobookPart part;
    part.track = ReadTrackInfo(path, /*includeCoverArt=*/false);
    part.track.title = FileTitle(part.track);
    {
#ifdef _WIN32
        const std::wstring name = path.toStdWString();
        TagLib::FileRef file(name.c_str(), /*readAudioProperties=*/false);
#else
        TagLib::FileRef file(path.toUtf8().constData(), /*readAudioProperties=*/false);
#endif
        if (!file.isNull() && file.tag())
        {
            part.trackNumber = static_cast<int>(file.tag()->track());
            const TagLib::PropertyMap properties = file.tag()->properties();
            if (const auto disc = properties.find("DISCNUMBER"); disc != properties.end() && !disc->second.isEmpty())
            {
                part.discNumber = QString::fromStdWString(disc->second.front().toWString()).section('/', 0, 0).toInt();
            }
        }
    }
    part.chapters = ReadChapters(path);
    return part;
}

// archive.org often has each chapter twice, "ch_01_64kb.mp3" and "ch_01.ogg": the OGG or Opus copy goes.
void DropOggCopies(QVector<AudiobookPart>& parts)
{
    const auto isOgg = [](const QString& path) {
        const QString suffix = QFileInfo(path).suffix().toLower();
        return suffix == QLatin1String("ogg") || suffix == QLatin1String("opus");
    };
    const auto name = [](const QString& path) {
        static const QRegularExpression kBitrate(QStringLiteral("_(\\d+kb|vbr)$"), QRegularExpression::CaseInsensitiveOption);
        const QFileInfo file(path);
        return QString(file.path() + '/' + file.completeBaseName().remove(kBitrate)).toLower();
    };
    QSet<QString> others;
    for (const AudiobookPart& part : std::as_const(parts))
    {
        if (!isOgg(part.track.path))
        {
            others.insert(name(part.track.path));
        }
    }
    parts.removeIf([&](const AudiobookPart& part) { return isOgg(part.track.path) && others.contains(name(part.track.path)); });
}

QString RelativeFolder(const QString& root, const QString& path)
{
    const QString relative = path.mid(root.size() + 1);
    const int slash = relative.lastIndexOf('/');
    return slash < 0 ? QString() : relative.left(slash);
}

// Within a folder by track number if every file has its own, else by file name.
void SortParts(const QString& root, QVector<AudiobookPart>& parts)
{
    QHash<QString, QSet<qint64>> numbers;
    QHash<QString, int> counts;
    auto number = [](const AudiobookPart& part) { return (static_cast<qint64>(part.discNumber) << 32) + part.trackNumber; };
    for (const AudiobookPart& part : parts)
    {
        const QString folder = RelativeFolder(root, part.track.path);
        ++counts[folder];
        if (part.trackNumber > 0)
        {
            numbers[folder].insert(number(part));
        }
    }
    const QCollator collator = NaturalCollator();
    std::stable_sort(parts.begin(), parts.end(), [&](const AudiobookPart& a, const AudiobookPart& b) {
        const QString folderA = RelativeFolder(root, a.track.path);
        const QString folderB = RelativeFolder(root, b.track.path);
        if (folderA != folderB)
        {
            const int order = collator.compare(folderA, folderB);
            return order != 0 ? order < 0 : folderA < folderB;
        }
        if (numbers.value(folderA).size() == counts.value(folderA))
        {
            return number(a) < number(b);
        }
        const int order = collator.compare(QFileInfo(a.track.path).fileName(), QFileInfo(b.track.path).fileName());
        return order != 0 ? order < 0 : a.track.path < b.track.path;
    });
}

}

// Books

double Audiobook::seconds() const
{
    double total = 0.0;
    for (const AudiobookPart& part : parts)
    {
        total += part.track.durationSeconds;
    }
    return total;
}

int Audiobook::partIndex(const QString& path) const
{
    for (int i = 0; i < parts.size(); ++i)
    {
        if (parts[i].track.path.compare(path, Qt::CaseInsensitive) == 0)
        {
            return i;
        }
    }
    return -1;
}

QString Audiobook::partTitle(int index) const
{
    if (index < 0 || index >= parts.size())
    {
        return QString();
    }
    // Files that share one title (often the book's) go by their file names, and "01" on every CD by the folder too.
    const QFileInfo file(parts[index].track.path);
    const QString own = parts[index].track.title;
    const QString name = file.completeBaseName();
    bool sameTitle = false;
    bool sameName = false;
    for (int i = 0; i < parts.size(); ++i)
    {
        if (i != index)
        {
            sameTitle = sameTitle || parts[i].track.title == own;
            sameName = sameName || QFileInfo(parts[i].track.path).completeBaseName() == name;
        }
    }
    return !sameTitle ? own : !sameName ? name : file.dir().dirName() + QStringLiteral(" · ") + name;
}

QVector<TrackInfo> Audiobook::tracks() const
{
    QVector<TrackInfo> tracks;
    tracks.reserve(parts.size());
    for (const AudiobookPart& part : parts)
    {
        tracks << part.track;
    }
    return tracks;
}

QVector<Audiobook> GroupAudiobooks(const QString& root, const QVector<AudiobookPart>& files)
{
    auto albumOf = [](const AudiobookPart& part) { return BookAlbum(part.track).toLower(); };
    auto artistOf = [](const AudiobookPart& part) { return part.track.artist.trimmed().toLower(); };

    QMap<QString, QVector<AudiobookPart>> folders;
    QMap<QString, QVector<AudiobookPart>> groups; // by book key
    for (const AudiobookPart& file : files)
    {
        const QString folder = RelativeFolder(root, file.track.path);
        if (folder.isEmpty())
        {
            groups[QStringLiteral("file|") + file.track.path.mid(root.size() + 1).toLower()] << file;
        }
        else
        {
            folders[BookFolder(folder)] << file;
        }
    }

    for (auto it = folders.begin(); it != folders.end(); ++it)
    {
        const QString& folder = it.key();
        QVector<AudiobookPart>& parts = it.value();
        SortParts(root, parts);
        // Albums count within one top folder, so "Dune/Book one" and "Dune/Book two" tagged alike are one book.
        const QString top = folder.section('/', 0, 0).toLower();
        QSet<QString> albums;
        for (const AudiobookPart& part : parts)
        {
            if (!albumOf(part).isEmpty())
            {
                albums.insert(albumOf(part));
            }
        }
        const QString folderKey = QStringLiteral("folder|") + folder.toLower();
        if (albums.size() <= 1)
        {
            QString artist;
            for (const AudiobookPart& part : parts)
            {
                if (artist = artistOf(part); !artist.isEmpty())
                {
                    break;
                }
            }
            const QString key = albums.isEmpty() ? folderKey
                                                 : QStringLiteral("album|%1|%2|%3").arg(top, *albums.begin(), artist);
            groups[key] += parts;
            continue;
        }
        for (const AudiobookPart& part : parts)
        {
            const QString key = albumOf(part).isEmpty()
                ? folderKey : QStringLiteral("album|%1|%2|%3").arg(top, albumOf(part), artistOf(part));
            groups[key] << part;
        }
    }

    QVector<Audiobook> books;
    for (auto it = groups.begin(); it != groups.end(); ++it)
    {
        Audiobook book;
        book.key = it.key();
        book.parts = it.value();
        SortParts(root, book.parts);
        const QString folder = RelativeFolder(root, book.parts.first().track.path);
        for (const AudiobookPart& part : book.parts)
        {
            if (book.title.isEmpty() && !folder.isEmpty())
            {
                book.title = BookAlbum(part.track);
            }
            if (book.author.isEmpty())
            {
                book.author = part.track.artist.trimmed();
            }
        }
        if (book.title.isEmpty())
        {
            book.title = book.parts.size() == 1 ? FileTitle(book.parts.first().track) : BookFolder(folder).section('/', -1);
        }
        books << book;
    }
    const QCollator collator = NaturalCollator();
    std::stable_sort(books.begin(), books.end(),
                     [&](const Audiobook& a, const Audiobook& b) { return collator.compare(a.title, b.title) < 0; });
    return books;
}

BookProgress ComputeBookProgress(const Audiobook& book, const QString& lastPath,
                                 const std::function<double(const QString&)>& resumePosition,
                                 const std::function<bool(const QString&)>& played)
{
    BookProgress progress;
    progress.total = book.seconds();
    int index = lastPath.isEmpty() ? -1 : book.partIndex(lastPath);
    for (int i = book.parts.size() - 1; index < 0 && i >= 0; --i)
    {
        if (resumePosition(book.parts[i].track.path) > 0.0)
        {
            index = i;
        }
    }
    if (index < 0)
    {
        return progress;
    }
    for (int i = 0; i < index; ++i)
    {
        progress.listened += book.parts[i].track.durationSeconds;
    }
    const TrackInfo& part = book.parts[index].track;
    const double resume = resumePosition(part.path);
    progress.partIndex = index;
    if (resume > 0.0)
    {
        progress.partSeconds = resume;
        progress.listened += part.durationSeconds > 0.0 ? qMin(resume, part.durationSeconds) : 0.0;
    }
    else if (played(part.path))
    {
        progress.listened += part.durationSeconds;
        if (index + 1 < book.parts.size())
        {
            progress.partIndex = index + 1; // stopped right at the end of a part
        }
        else
        {
            progress.partIndex = 0; // the whole book: it starts over
            progress.finished = true;
        }
    }
    return progress;
}

// Chapters

int CurrentChapterIndex(const QVector<ChapterMark>& chapters, double seconds)
{
    int current = -1;
    for (int i = 0; i < chapters.size() && chapters[i].startSeconds <= seconds; ++i)
    {
        current = i;
    }
    return current;
}

std::optional<double> PreviousChapterStart(const QVector<ChapterMark>& chapters, double seconds)
{
    const int index = CurrentChapterIndex(chapters, seconds);
    if (index < 0)
    {
        return std::nullopt;
    }
    if (seconds - chapters[index].startSeconds > kRestartSeconds)
    {
        return chapters[index].startSeconds;
    }
    return index > 0 ? std::optional<double>(chapters[index - 1].startSeconds) : std::nullopt;
}

std::optional<double> NextChapterStart(const QVector<ChapterMark>& chapters, double seconds)
{
    const int next = CurrentChapterIndex(chapters, seconds) + 1;
    return next < chapters.size() ? std::optional<double>(chapters[next].startSeconds) : std::nullopt;
}

QString BookTime(double seconds)
{
    const int total = qMax(0, static_cast<int>(seconds));
    return total >= 3600 ? QStringLiteral("%1:%2:%3").arg(total / 3600).arg(total / 60 % 60, 2, 10, QChar('0')).arg(total % 60, 2, 10, QChar('0'))
                         : QStringLiteral("%1:%2").arg(total / 60).arg(total % 60, 2, 10, QChar('0'));
}

// Bookmarks

AudiobookStore::AudiobookStore(QObject* parent) : QObject(parent), m_file(AppDataFolder() + "/audiobooks.json")
{
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(500);
    connect(m_saveTimer, &QTimer::timeout, this, &AudiobookStore::saveNow);

    const QJsonObject root = ReadJsonFile(m_file);
    if (root.isEmpty() && QFileInfo(m_file).size() > 0)
    {
        // Damaged: kept aside, so the next save doesn't wipe what might be recovered.
        QFile::remove(m_file + ".bak");
        QFile::copy(m_file, m_file + ".bak");
    }
    QSet<QString> ids;
    for (const QJsonValue& value : root.value("bookmarks").toArray())
    {
        const QJsonObject o = value.toObject();
        Bookmark mark;
        mark.id = o.value("id").toString();
        mark.path = o.value("path").toString();
        mark.positionMs = qMax<qint64>(0, o.value("positionMs").toInteger());
        mark.note = o.value("note").toString();
        mark.createdMs = o.value("createdMs").toInteger();
        if (mark.path.isEmpty())
        {
            continue;
        }
        if (mark.id.isEmpty() || ids.contains(mark.id))
        {
            mark.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        ids.insert(mark.id);
        m_bookmarks << mark;
    }
    const QJsonObject last = root.value("lastPart").toObject();
    for (auto it = last.begin(); it != last.end(); ++it)
    {
        if (const QString path = it.value().toString(); !path.isEmpty())
        {
            m_lastPart.insert(it.key(), path);
        }
    }
}

AudiobookStore::~AudiobookStore()
{
    saveNow();
}

QVector<Bookmark> AudiobookStore::bookmarksFor(const Audiobook& book) const
{
    QVector<Bookmark> marks;
    for (const Bookmark& mark : m_bookmarks)
    {
        if (book.partIndex(mark.path) >= 0)
        {
            marks << mark;
        }
    }
    std::stable_sort(marks.begin(), marks.end(),
                     [](const Bookmark& a, const Bookmark& b) { return a.createdMs > b.createdMs; });
    return marks;
}

void AudiobookStore::addBookmark(const QString& path, double seconds, const QString& note)
{
    m_bookmarks << Bookmark{QUuid::createUuid().toString(QUuid::WithoutBraces), path,
                            qMax<qint64>(0, qRound64(seconds * 1000.0)), note.trimmed(),
                            QDateTime::currentMSecsSinceEpoch()};
    scheduleSave();
    emit bookmarksChanged();
}

void AudiobookStore::renameBookmark(const QString& id, const QString& note)
{
    for (Bookmark& mark : m_bookmarks)
    {
        if (mark.id == id)
        {
            mark.note = note.trimmed();
            scheduleSave();
            emit bookmarksChanged();
            return;
        }
    }
}

void AudiobookStore::deleteBookmark(const QString& id)
{
    if (m_bookmarks.removeIf([&id](const Bookmark& mark) { return mark.id == id; }) > 0)
    {
        scheduleSave();
        emit bookmarksChanged();
    }
}

void AudiobookStore::moveBookmarks(const QString& path, const std::function<double(double)>& moved)
{
    bool any = false;
    for (Bookmark& mark : m_bookmarks)
    {
        if (mark.path == path)
        {
            mark.positionMs = qMax<qint64>(0, qRound64(moved(mark.positionMs / 1000.0) * 1000.0));
            any = true;
        }
    }
    if (any)
    {
        scheduleSave();
        emit bookmarksChanged();
    }
}

void AudiobookStore::setLastPart(const QString& bookKey, const QString& path)
{
    if (m_lastPart.value(bookKey) != path)
    {
        m_lastPart.insert(bookKey, path);
        scheduleSave();
    }
}

void AudiobookStore::scheduleSave()
{
    m_dirty = true;
    m_saveTimer->start();
}

void AudiobookStore::saveNow()
{
    m_saveTimer->stop();
    if (!m_dirty)
    {
        return;
    }
    m_dirty = false;
    QJsonArray bookmarks;
    for (const Bookmark& mark : m_bookmarks)
    {
        bookmarks.append(QJsonObject{{"id", mark.id}, {"path", mark.path}, {"positionMs", mark.positionMs},
                                     {"note", mark.note}, {"createdMs", mark.createdMs}});
    }
    QJsonObject last;
    for (auto it = m_lastPart.constBegin(); it != m_lastPart.constEnd(); ++it)
    {
        last.insert(it.key(), it.value());
    }
    WriteJsonFile(m_file, QJsonObject{{"bookmarks", bookmarks}, {"lastPart", last}});
}

// The books on this PC

AudiobookLibrary::AudiobookLibrary(const QString& root, QObject* parent) : QObject(parent), m_root(root)
{
}

AudiobookLibrary::~AudiobookLibrary()
{
    if (m_thread)
    {
        m_cancelled.store(true);
        m_thread->wait();
        delete m_thread;
    }
}

void AudiobookLibrary::rescan()
{
    if (m_thread)
    {
        m_again = true;
        return;
    }
    m_thread = QThread::create([this, root = m_root, known = m_cache]() {
        QHash<QString, CachedFile> files;
        QVector<AudiobookPart> parts;
        QDirIterator it(root, {"*.m4b", "*.m4a", "*.mp3", "*.aac", "*.flac", "*.ogg", "*.opus", "*.wav"}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext() && !m_cancelled.load())
        {
            const QString path = it.next();
            if (path.contains(QLatin1String("/.downloads/"))) // half-downloaded books
            {
                continue;
            }
            const QFileInfo file = it.fileInfo();
            CachedFile entry = known.value(path);
            const qint64 modified = file.lastModified().toMSecsSinceEpoch();
            if (entry.modifiedMs != modified || entry.size != file.size())
            {
                entry = CachedFile{modified, file.size(), ReadPart(path)};
            }
            files.insert(path, entry);
            parts << entry.part;
        }
        if (m_cancelled.load())
        {
            return;
        }
        DropOggCopies(parts);
        const QVector<Audiobook> books = GroupAudiobooks(root, parts);
        QMetaObject::invokeMethod(this, [this, files, books]() { onScanned(files, books); }, Qt::QueuedConnection);
    });
    m_thread->start(QThread::LowPriority);
}

void AudiobookLibrary::onScanned(const QHash<QString, CachedFile>& files, const QVector<Audiobook>& books)
{
    m_thread->wait();
    delete m_thread;
    m_thread = nullptr;
    m_cache = files;
    m_books = books;
    m_ready = true;
    emit changed();
    if (m_again)
    {
        m_again = false;
        rescan();
    }
}

const Audiobook* AudiobookLibrary::bookOf(const QString& path) const
{
    for (const Audiobook& book : m_books)
    {
        if (book.partIndex(path) >= 0)
        {
            return &book;
        }
    }
    return nullptr;
}

const Audiobook* AudiobookLibrary::bookByKey(const QString& key) const
{
    for (const Audiobook& book : m_books)
    {
        if (book.key == key)
        {
            return &book;
        }
    }
    return nullptr;
}

}
