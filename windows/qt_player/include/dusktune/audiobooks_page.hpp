#pragma once

#include "dusktune/audiobooks.hpp"
#include "dusktune/theme.hpp"

#include <QJsonObject>
#include <QPointer>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <functional>

class QLabel;
class QLineEdit;
class QListWidget;
class QNetworkAccessManager;
class QNetworkReply;
class QPushButton;
class QScrollArea;
class QStackedWidget;

namespace dusktune {

class WebImageCache;
class OnlineRowDelegate;

// An Audiobooks folder in the user's home. Its books stay out of Tracks.
QString AudiobooksRoot();
bool IsInAudiobooks(const QString& path);

// A LibriVox book (an Internet Archive item).
struct FreeBook
{
    QString id;     // the Internet Archive identifier
    QString title;
    QString author;
    QString description;
    QString coverUrl;
    struct Part
    {
        QString url;
        QString title;
        double seconds = 0.0;
    };
    QVector<Part> parts; // its chapters, one file each (filled by the book's page)

    double seconds() const;
};

// The books on this PC, and LibriVox search and download.
// A download closed midway carries on at the next start and ends as one .m4b with cover and chapters.
class AudiobooksPage : public QWidget
{
    Q_OBJECT

public:
    AudiobooksPage(QNetworkAccessManager* network, WebImageCache* images, AudiobookLibrary* library, AudiobookStore* store,
                   QWidget* parent = nullptr);
    ~AudiobooksPage() override;

    void activate();                 // the tab was opened: refreshes the books
    void refreshBooks();             // e.g. after "Download from link" saved one
    void setColors(const theme::Tokens& tokens);
    void setPlayingPath(const QString& path);
    void updateProgress(); // how far each book is, e.g. while one plays
    std::function<BookProgress(const Audiobook&)> progressOf;

signals:
    void playFile(const QString& path);
    void playBook(const QString& key, bool fromStart);
    void showBook(const QString& key); // its chapters and bookmarks
    void message(const QString& text);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    // A book downloading part by part into AudiobooksRoot()/.downloads/<id>/.
    struct Job
    {
        FreeBook book;
        QVector<bool> done;
        QVector<int> attempts;
        int current = -1;          // the part downloading now
        double partProgress = 0.0;
        bool assembling = false;
        bool failed = false;       // some parts failed: waiting for "Try again"
        QPointer<QNetworkReply> reply;
        QString folder() const;
        double progress() const;
    };

    void showLibrary();
    void showBooks(); // fills the list from what's been read so far
    void search(const QString& text);
    void openBook(const FreeBook& book);
    void showBookPage();
    void updateBookButton();
    void startDownload(const FreeBook& book);
    void resumeSavedDownloads();
    void saveJob(const Job& job) const;
    void downloadNextPart(Job* job);
    void assemble(Job* job);
    Job* jobFor(const QString& id);
    QString bookOutputPath(const FreeBook& book) const;

    QNetworkAccessManager* m_network;
    WebImageCache* m_images;
    AudiobookLibrary* m_library;
    AudiobookStore* m_store;
    OnlineRowDelegate* m_delegate;
    OnlineRowDelegate* m_bookDelegate; // with a progress bar
    QStackedWidget* m_stack;  // my books (0), search (1), a book (2)
    QLabel* m_subtitle;
    QPushButton* m_findButton;
    QPushButton* m_backButton;
    QListWidget* m_books;
    QLabel* m_booksStatus;
    QLineEdit* m_search;
    QListWidget* m_results;
    QLabel* m_resultsStatus;
    QLabel* m_bookCover;
    QLabel* m_bookTitle;
    QLabel* m_bookDetails;
    QLabel* m_bookDescription;
    QPushButton* m_downloadButton;
    QListWidget* m_chapters;

    QStringList m_bookKeys;      // the books list's books, in order
    QVector<FreeBook> m_found;
    FreeBook m_book;             // the open book page
    QVector<Job*> m_jobs;
    QString m_playingPath;
    int m_generation = 0;
    bool m_resumed = false;
    std::atomic<bool> m_closing{false};
};

}
