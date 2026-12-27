#pragma once

#include "dusktune/title_rules.hpp"
#include "dusktune/yt_dlp.hpp"

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>

class QButtonGroup;
class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QNetworkAccessManager;
class QProgressBar;
class QPushButton;
class QShortcut;

namespace dusktune {

class LinkPreview;
struct JoinRequest;

// Saves a video, a playlist or search results as songs or as an audiobook, one item at a time.
// It carries on while the dialog is closed. yt-dlp is fetched from GitHub on first use and updates itself.
class LinkDownloadDialog : public QDialog
{
    Q_OBJECT

public:
    LinkDownloadDialog(QNetworkAccessManager* network, QWidget* parent = nullptr);
    ~LinkDownloadDialog() override;

    std::function<QString()> musicFolder;  // where songs go (the library's)
    void setLink(const QString& url);      // e.g. a link that was on the clipboard
    LinkPreview* preview() const { return m_preview; }

signals:
    void songSaved(const QString& path);
    void bookSaved(const QString& path);
    void message(const QString& text);

private:
    struct Item
    {
        QString url;
        QString title;
        int seconds = 0;
        int playlistIndex = 0; // 1-based, for one that's only reachable through its playlist (then `url` is the playlist's)
        QString channel;       // who put it up, for a search
        QString thumbnail;
    };
    enum class State { Idle, Installing, LookingUp, Ready, Downloading };

    void lookUp();
    void search(const QString& words, int asksFor);
    void ensureYtDlp(const std::function<void()>& then);
    void updateYtDlp(const std::function<void()>& then);
    void probe();
    void clearFound();
    void showLookUpButton(); // "Look up" for a link, "Search" for words
    void addEntries(const QJsonArray& entries, bool topLevel);
    void showItems();
    void previewTicked(int row);
    void startDownloads();
    void downloadNext();
    void downloadItem(int index, int attempt);
    void finishItem(const QJsonObject& info, const QString& file);
    void fetchCover(const QStringList& urls, const std::function<void(const QByteArray&)>& then); // the first that loads
    // `instead`: what's saved when `request` can't be (a playlist's videos that don't fit in one file).
    void saveFile(const JoinRequest& request, bool book, const QVector<JoinRequest>& instead = {});
    void saveBook(); // a playlist as one book, once every item is in
    void stop();
    void setState(State state);
    void setStatus(const QString& text, double progress = -1.0);
    QString tempFolder() const;
    QString runFolder() const; // this run's own: a stopped one can still have its files open

    QNetworkAccessManager* m_network;
    QLineEdit* m_link;
    QPushButton* m_lookUpButton;
    QLabel* m_sourceLabel;
    QButtonGroup* m_saveAs;     // 0 = songs, 1 = audiobook
    QCheckBox* m_oneBook;
    QListWidget* m_items;
    QVector<QShortcut*> m_enterKeys; // in the list and the preview's tick box, for a search: Download
    Qt::CheckState m_pressedState = Qt::Unchecked;
    LinkPreview* m_preview;
    int m_previewed = -1; // its place in m_found
    QLabel* m_status;
    QProgressBar* m_progress;
    QPushButton* m_downloadButton;
    QPushButton* m_stopButton;

    State m_state = State::Idle;
    QPointer<YtDlpProcess> m_process;
    QString m_playlistTitle;
    QString m_playlistUploader;
    QString m_lookedUp;       // the link m_found came from
    QString m_offered;        // the link that was filled in from the clipboard, or looked up, last
    bool m_isSearch = false;  // m_found is what a search found: loose videos, nothing ticked at first
    QVector<Item> m_found;
    int m_current = -1;       // the one that's downloading
    QVector<int> m_queue;     // indexes into m_found still to download
    int m_total = 0;
    int m_saved = 0;
    int m_failed = 0;
    QString m_lastError;
    int m_run = 0; // goes up with each look-up, download and stop, so late answers to an old one are ignored
    std::shared_ptr<std::atomic<bool>> m_cancelled = std::make_shared<std::atomic<bool>>(false); // the current download's
    bool m_asBook = false;
    bool m_asOneBook = false;
    struct Downloaded
    {
        QJsonObject info;
        QString file;
    };
    QVector<Downloaded> m_bookParts; // a one-book playlist's items, until all are in
    QByteArray m_bookCover;          // its cover: the first item's
};

}
