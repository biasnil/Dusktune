#pragma once

#include "dusktune/media_mux.hpp"
#include "dusktune/track_info.hpp"

#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

#include <atomic>
#include <functional>
#include <optional>

class QThread;
class QTimer;

namespace dusktune {

struct AudiobookPart
{
    TrackInfo track;
    int trackNumber = 0;           // 0 = no tag
    int discNumber = 0;
    QVector<ChapterMark> chapters; // inside the file
};

// One file, or a folder of them in reading order. `key` identifies the book across launches.
struct Audiobook
{
    QString key;
    QString title;
    QString author;
    QVector<AudiobookPart> parts;

    double seconds() const;
    int partIndex(const QString& path) const; // -1 = not in this book
    QString partTitle(int index) const;       // the file's title, or its name if the parts share one title
    QVector<TrackInfo> tracks() const;
};

// Files directly in `root` are books of their own. A folder is one book, or one per Album tag if they differ;
// "CD 1", "Disc 2"... belong to the book around them.
QVector<Audiobook> GroupAudiobooks(const QString& root, const QVector<AudiobookPart>& files);

struct BookProgress
{
    int partIndex = 0;       // the part to continue with
    double partSeconds = 0;  // where in that part
    double listened = 0;     // seconds, earlier parts included
    double total = 0;
    bool finished = false;

    double fraction() const { return total > 0 ? qBound(0.0, listened / total, 1.0) : 0.0; }
    double remaining() const { return qMax(0.0, total - listened); }
};

// Every part before the one played last counts as heard.
// Without a last part, it's the furthest one with a saved position.
BookProgress ComputeBookProgress(const Audiobook& book, const QString& lastPath,
                                 const std::function<double(const QString&)>& resumePosition,
                                 const std::function<bool(const QString&)>& played);

// -1 before the first one, or without chapters.
int CurrentChapterIndex(const QVector<ChapterMark>& chapters, double seconds);
// The start of this chapter, or of the one before when it only just began. nullopt = the previous file.
std::optional<double> PreviousChapterStart(const QVector<ChapterMark>& chapters, double seconds);
// nullopt = this is the last one: the next file.
std::optional<double> NextChapterStart(const QVector<ChapterMark>& chapters, double seconds);

// "4:03", "1:02:03".
QString BookTime(double seconds);

struct Bookmark
{
    QString id;
    QString path; // the file it's in
    qint64 positionMs = 0;
    QString note; // may be empty
    qint64 createdMs = 0;
};

// Bookmarks and each book's last-played file: audiobooks.json, written a moment after each change.
// Positions inside the files are in SongDataStore.
class AudiobookStore : public QObject
{
    Q_OBJECT

public:
    explicit AudiobookStore(QObject* parent = nullptr);
    ~AudiobookStore() override; // saves anything pending

    QVector<Bookmark> bookmarksFor(const Audiobook& book) const; // newest first
    void addBookmark(const QString& path, double seconds, const QString& note);
    void renameBookmark(const QString& id, const QString& note);
    void deleteBookmark(const QString& id);
    void moveBookmarks(const QString& path, const std::function<double(double)>& moved); // the file was cut: old seconds -> new

    QString lastPart(const QString& bookKey) const { return m_lastPart.value(bookKey); }
    void setLastPart(const QString& bookKey, const QString& path);

    void saveNow();

signals:
    void bookmarksChanged();

private:
    void scheduleSave();

    QString m_file;
    QVector<Bookmark> m_bookmarks;
    QHash<QString, QString> m_lastPart;
    QTimer* m_saveTimer;
    bool m_dirty = false;
};

// Reads the books on a worker thread; files that haven't changed aren't read again.
class AudiobookLibrary : public QObject
{
    Q_OBJECT

public:
    explicit AudiobookLibrary(const QString& root, QObject* parent = nullptr);
    ~AudiobookLibrary() override;

    void rescan();
    bool isReady() const { return m_ready; } // the first scan is done
    const QVector<Audiobook>& books() const { return m_books; }
    const Audiobook* bookOf(const QString& path) const; // valid until the next `changed`
    const Audiobook* bookByKey(const QString& key) const;

signals:
    void changed();

private:
    struct CachedFile
    {
        qint64 modifiedMs = 0;
        qint64 size = 0;
        AudiobookPart part;
    };

    void onScanned(const QHash<QString, CachedFile>& files, const QVector<Audiobook>& books);

    QString m_root;
    QVector<Audiobook> m_books;
    QHash<QString, CachedFile> m_cache;
    QThread* m_thread = nullptr;
    std::atomic<bool> m_cancelled{false};
    bool m_again = false; // asked for while one was running
    bool m_ready = false;
};

}
