#pragma once

#include "dusktune/theme.hpp"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QVector>
#include <QWidget>

class QFile;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QNetworkAccessManager;
class QNetworkReply;
class QPushButton;
class QStackedWidget;

namespace dusktune {

class WebImageCache;
class OnlineRowDelegate;

// From Apple's podcast directory.
struct PodcastFeedInfo
{
    QString title;
    QString author;
    QString feedUrl;
    QString artworkUrl;
    QString genre;
    qint64 lastCheckedMs = 0; // subscriptions: when its episodes were last looked at
    int newEpisodes = 0;      // how many came out since the show was last opened

    QJsonObject toJson() const;
    static PodcastFeedInfo fromJson(const QJsonObject& object);
};

struct FeedEpisode
{
    QString title;
    QString url;          // the audio file
    QString description;
    QDateTime published;
    int seconds = 0;
};

// Newest first; `info` gets the show's own details.
QVector<FeedEpisode> ParsePodcastFeed(const QByteArray& xml, PodcastFeedInfo* info);

// A Podcasts folder in the user's home, one folder per show.
// It's added to the library as a Podcast folder, so its episodes play like any other.
QString PodcastsRoot();

// The Podcasts tab's online part: search, subscriptions, a show's episodes and their downloads.
class PodcastDirectoryPage : public QWidget
{
    Q_OBJECT

public:
    PodcastDirectoryPage(QNetworkAccessManager* network, WebImageCache* images, QWidget* parent = nullptr);

    void setColors(const theme::Tokens& tokens);
    void search(const QString& text);
    void showSubscriptions();
    // Apple's top podcasts for this region: fetched once a day at most, kept in podcast_top.json.
    void showTopPodcasts();
    void checkForNewEpisodes();
    int subscriptionCount() const { return m_subscriptions.size(); }

signals:
    void episodeDownloaded(const QString& path); // a new file under PodcastsRoot()
    void playFile(const QString& path, const QString& show);
    void message(const QString& text);          // for a toast

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // row buttons

private:
    void showFeedList(const QVector<PodcastFeedInfo>& feeds, const QString& emptyText, bool ranked = false);
    void fetchTopPodcasts(const QString& country);
    void openShow(const PodcastFeedInfo& feed);
    void showEpisodes();
    void updateEpisodeRow(int index);
    void toggleSubscription(const PodcastFeedInfo& feed);
    bool isSubscribed(const QString& feedUrl) const;
    int subscriptionIndex(const QString& feedUrl) const;
    void saveSubscriptions() const;
    QString episodePath(const FeedEpisode& episode) const; // for the open show
    void download(const FeedEpisode& episode);
    void updateSubscribeButton();

    QNetworkAccessManager* m_network;
    WebImageCache* m_images;
    OnlineRowDelegate* m_delegate;
    QStackedWidget* m_stack;    // the shows (0) or one show (1)
    QLabel* m_listTitle;
    QListWidget* m_feedList;
    QLabel* m_feedStatus;
    QLabel* m_showArt;
    QLabel* m_showTitle;
    QLabel* m_showDetails;
    QPushButton* m_subscribeButton;
    QPushButton* m_showBack;
    QListWidget* m_episodeList;
    QLabel* m_episodeStatus;

    QVector<PodcastFeedInfo> m_subscriptions;
    QVector<PodcastFeedInfo> m_listed;   // the feeds the list shows
    PodcastFeedInfo m_show;              // the open show
    QVector<FeedEpisode> m_episodes;
    QHash<QString, int> m_episodeNames; // how many of them share each file name (lower case)
    QHash<QString, double> m_downloads;  // episode URL -> progress, while it downloads
    int m_generation = 0;
};

}
