#pragma once

#include "dusktune/audiobooks.hpp"
#include "dusktune/theme.hpp"

#include <QDialog>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QStackedWidget;

namespace dusktune {

// A book's files, chapters and bookmarks: click one to go there. Stays open while the book plays.
class AudiobookDialog : public QDialog
{
    Q_OBJECT

public:
    AudiobookDialog(const QString& bookKey, AudiobookLibrary* library, AudiobookStore* store, const theme::Tokens& tokens,
                    QWidget* parent = nullptr);

    void setColors(const theme::Tokens& tokens);
    void setPlaying(const QString& path, double seconds); // what the player is on, this book or not

signals:
    void playRequested(const QString& bookKey, const QString& path, double seconds);
    void addBookmarkRequested();

private:
    void fillChapters();
    void fillBookmarks();
    void markCurrent();
    void showPage(int page);
    void renameBookmark(const QString& id);
    void requestPlay(QListWidgetItem* item);

    QString m_key;
    AudiobookLibrary* m_library;
    AudiobookStore* m_store;
    theme::Tokens m_tokens;
    QString m_playingPath;
    double m_playingSeconds = 0.0;
    int m_currentRow = -1;
    QLabel* m_title;
    QLabel* m_details;
    QPushButton* m_chaptersPill;
    QPushButton* m_bookmarksPill;
    QStackedWidget* m_pages;
    QListWidget* m_chapters;
    QListWidget* m_bookmarks;
    QLabel* m_noBookmarks;
    QPushButton* m_addButton;
};

}
