#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/app_files.hpp"
#include "dusktune/podcast_directory.hpp"
#include "dusktune/podcasts.hpp"
#include "dusktune/track_metadata.hpp"
#include "dusktune/widgets/online_views.hpp"

#include <QButtonGroup>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QPixmap>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace dusktune {

QWidget* PlayerWindow::buildPodcastsTab()
{
    auto* tab = new QWidget();
    auto* tabLayout = new QVBoxLayout(tab);
    tabLayout->setSpacing(12);

    // Search the directory | On this PC / Subscriptions | Check for new episodes.
    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(8);
    m_podcastSearch = new QLineEdit();
    m_podcastSearch->setPlaceholderText(tr("Search for podcasts"));
    m_podcastSearch->setClearButtonEnabled(true);
    m_podcastSearch->setAccessibleName(tr("Search for podcasts"));
    m_podcastSearch->setMaximumWidth(360);
    topRow->addWidget(m_podcastSearch, 1);
    m_podcastModes = new QButtonGroup(this);
    m_podcastModes->setExclusive(true);
    QPushButton* onThisPc = OnlinePill(tr("On this PC"));
    QPushButton* subscriptions = OnlinePill(tr("Subscriptions"));
    QPushButton* top = OnlinePill(tr("Top podcasts"));
    onThisPc->setChecked(true);
    m_podcastModes->addButton(onThisPc, 0);
    m_podcastModes->addButton(subscriptions, 1);
    m_podcastModes->addButton(top, 2);
    topRow->addSpacing(6);
    topRow->addWidget(onThisPc);
    topRow->addWidget(subscriptions);
    topRow->addWidget(top);
    topRow->addStretch();
    QPushButton* check = OnlineButton(tr("Check for new episodes"));
    topRow->addWidget(check);
    tabLayout->addLayout(topRow);

    m_podcastsStack = new QStackedWidget();
    tabLayout->addWidget(m_podcastsStack, 1);

    // Page 0: the shows.
    auto* showsPage = new QWidget();
    auto* showsLayout = new QVBoxLayout(showsPage);
    m_podcastsEmptyLabel = new QLabel(tr("No podcasts on this PC yet. Search for a show above and download its episodes, "
                                         "or tick Podcast for a folder of podcasts in Folders."));
    m_podcastsEmptyLabel->setObjectName("MutedLabel");
    m_podcastsEmptyLabel->setWordWrap(true);
    m_podcastsEmptyLabel->setAlignment(Qt::AlignCenter);
    showsLayout->addWidget(m_podcastsEmptyLabel, 1);
    m_podcastShowsList = new QListWidget();
    m_podcastShowsList->setIconSize(QSize(44, 44));
    m_podcastShowsList->setSpacing(2);
    connect(m_podcastShowsList, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        openPodcastShow(item->data(Qt::UserRole).toString());
    });
    showsLayout->addWidget(m_podcastShowsList, 1);
    m_podcastsStack->addWidget(showsPage);

    // Page 1: one show's episodes, newest first.
    auto* episodesPage = new QWidget();
    auto* episodesLayout = new QVBoxLayout(episodesPage);
    auto* header = new QHBoxLayout();
    m_podcastBackButton = MakeIconButton(32, 18, tr("All podcasts"));
    connect(m_podcastBackButton, &QPushButton::clicked, this, [this]() {
        m_openPodcastShow.clear();
        m_podcastsStack->setCurrentIndex(0);
    });
    header->addWidget(m_podcastBackButton);
    m_podcastShowTitle = new QLabel();
    m_podcastShowTitle->setObjectName("SettingsSectionTitle");
    header->addWidget(m_podcastShowTitle, 1);
    episodesLayout->addLayout(header);
    m_podcastEpisodesList = new QListWidget();
    m_podcastEpisodesList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_podcastEpisodesList, &QListWidget::customContextMenuRequested, this, &PlayerWindow::showPodcastEpisodeMenu);
    connect(m_podcastEpisodesList, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        for (const PodcastShow& show : PodcastShows(m_library))
        {
            if (show.name == m_openPodcastShow)
            {
                // From this episode on; each one continues where it was left.
                setQueueAndPlay(show.episodes, m_podcastEpisodesList->row(item), show.name);
                return;
            }
        }
    });
    episodesLayout->addWidget(m_podcastEpisodesList, 1);
    auto* hint = new QLabel(tr("Double-click an episode to play it; right-click to mark it played or unplayed."));
    hint->setObjectName("MutedLabel");
    hint->setWordWrap(true); // on one line, a long translation sets the window's minimum width
    episodesLayout->addWidget(hint);
    m_podcastsStack->addWidget(episodesPage);

    // Page 2: search results, subscriptions, an online show's episodes.
    m_podcastDirectory = new PodcastDirectoryPage(m_network, m_webImages);
    m_podcastsStack->addWidget(m_podcastDirectory);
    connect(m_podcastSearch, &QLineEdit::returnPressed, this, [this]() {
        if (!m_podcastSearch->text().trimmed().isEmpty())
        {
            m_podcastModes->setExclusive(false);
            m_podcastModes->checkedButton() ? m_podcastModes->checkedButton()->setChecked(false) : void();
            m_podcastModes->setExclusive(true);
            m_podcastDirectory->search(m_podcastSearch->text());
            m_podcastsStack->setCurrentIndex(2);
        }
    });
    connect(m_podcastModes, &QButtonGroup::idClicked, this, [this](int id) {
        m_podcastSearch->clear();
        if (id == 0)
        {
            m_podcastsStack->setCurrentIndex(m_openPodcastShow.isEmpty() ? 0 : 1);
        }
        else if (id == 1)
        {
            m_podcastDirectory->showSubscriptions();
            m_podcastsStack->setCurrentIndex(2);
        }
        else
        {
            m_podcastDirectory->showTopPodcasts();
            m_podcastsStack->setCurrentIndex(2);
        }
    });
    connect(check, &QPushButton::clicked, this, [this]() {
        m_podcastModes->button(1)->setChecked(true);
        m_podcastsStack->setCurrentIndex(2);
        m_podcastDirectory->checkForNewEpisodes();
    });
    connect(m_podcastDirectory, &PodcastDirectoryPage::message, this, &PlayerWindow::showToast);
    connect(m_podcastDirectory, &PodcastDirectoryPage::playFile, this, [this](const QString& path, const QString& show) {
        setQueueAndPlay({m_library.findTrackInfo(path)}, 0, show);
    });
    connect(m_podcastDirectory, &PodcastDirectoryPage::episodeDownloaded, this, [this](const QString& path) {
        // Downloads go to ~/Podcasts, which joins the library as a Podcast folder.
        const QString root = PodcastsRoot();
        if (!m_library.folders().contains(root))
        {
            m_library.addFolder(root);
            refreshFoldersList();
            setFolderIsPodcast(root, true); // (scans)
        }
        else
        {
            startLibraryScan();
        }
        showToast(tr("Downloaded “%1”.").arg(QFileInfo(path).completeBaseName()));
    });
    return tab;
}

void PlayerWindow::podcastsShown()
{
    refreshPodcasts(); // played marks and "left" times move on while it's hidden
    // Nothing here yet (no episodes, no subscriptions): today's top podcasts to start from.
    if (!m_podcastsShownOnce && m_library.podcasts().isEmpty() && m_podcastDirectory->subscriptionCount() == 0)
    {
        m_podcastModes->button(2)->setChecked(true);
        m_podcastDirectory->showTopPodcasts();
        m_podcastsStack->setCurrentIndex(2);
    }
    m_podcastsShownOnce = true;
}

void PlayerWindow::refreshPodcasts()
{
    if (!m_podcastShowsList)
    {
        return;
    }
    const QVector<PodcastShow> shows = PodcastShows(m_library);
    const QHash<QString, SongStats>& stats = m_songData->allStats();

    m_podcastShowsList->clear();
    const QPixmap placeholder = theme::icon(theme::Icon::Podcast, theme::tokens(m_darkMode).muted, QColor(), QColor(), 44).pixmap(44, 44);
    for (const PodcastShow& show : shows)
    {
        int unplayed = 0;
        for (const TrackInfo& e : show.episodes)
        {
            unplayed += stats.value(e.path).played ? 0 : 1;
        }
        const QPixmap cover = ScaledCoverArt(ReadCoverArt(show.episodes.first().path), QSize(88, 88));
        auto* item = new QListWidgetItem(QIcon(cover.isNull() ? placeholder : theme::roundedPixmap(cover, 8)),
                                         show.name + '\n' + tr("%1 episodes · %2 unplayed").arg(show.episodes.size()).arg(unplayed));
        item->setData(Qt::UserRole, show.name);
        m_podcastShowsList->addItem(item);
    }
    m_podcastsEmptyLabel->setVisible(shows.isEmpty());
    m_podcastShowsList->setVisible(!shows.isEmpty());

    // The open show's episodes (it may have gone: folder unmarked, or emptied).
    const PodcastShow* open = nullptr;
    for (const PodcastShow& show : shows)
    {
        if (show.name == m_openPodcastShow)
        {
            open = &show;
        }
    }
    if (!open)
    {
        m_openPodcastShow.clear();
        m_podcastsStack->setCurrentIndex(0);
        return;
    }
    const int row = m_podcastEpisodesList->currentRow();
    m_podcastEpisodesList->clear();
    const QString playing = !m_queue.isEmpty() && m_engine.isLoaded() ? m_queue.currentTrack().path : QString();
    for (const TrackInfo& e : open->episodes)
    {
        const SongStats s = stats.value(e.path);
        const double resume = m_songData->resumePosition(e.path);
        QString status;
        if (s.played)
        {
            status = QStringLiteral("✓ ") + tr("Played");
        }
        else if (resume > 0.0 && e.durationSeconds > resume)
        {
            status = tr("%1 left").arg(FormatDuration(static_cast<int>(e.durationSeconds - resume)));
        }
        else
        {
            status = FormatDuration(static_cast<int>(e.durationSeconds + 0.5));
        }
        const QString date = e.addedMs > 0 ? QLocale().toString(QDateTime::fromMSecsSinceEpoch(e.addedMs).date(), QLocale::ShortFormat)
                                           : QString();
        auto* item = new QListWidgetItem((e.title.isEmpty() ? QFileInfo(e.path).completeBaseName() : e.title) + '\n'
                                         + (date.isEmpty() ? status : date + QStringLiteral("  ·  ") + status));
        item->setData(Qt::UserRole, e.path);
        item->setToolTip(QDir::toNativeSeparators(e.path));
        if (e.path == playing)
        {
            QFont font = item->font();
            font.setBold(true);
            item->setFont(font);
        }
        if (s.played)
        {
            item->setForeground(theme::tokens(m_darkMode).muted);
        }
        m_podcastEpisodesList->addItem(item);
    }
    m_podcastEpisodesList->setCurrentRow(qMin(row, m_podcastEpisodesList->count() - 1));
}

void PlayerWindow::openPodcastShow(const QString& name)
{
    m_openPodcastShow = name;
    m_podcastShowTitle->setText(name);
    m_podcastEpisodesList->clear();
    refreshPodcasts();
    if (!m_openPodcastShow.isEmpty())
    {
        m_podcastsStack->setCurrentIndex(1);
    }
}

void PlayerWindow::showPodcastEpisodeMenu(const QPoint& pos)
{
    QListWidgetItem* item = m_podcastEpisodesList->itemAt(pos);
    if (!item)
    {
        return;
    }
    const QString path = item->data(Qt::UserRole).toString();
    const bool played = m_songData->statsFor(path).played;
    const TrackInfo episode = m_library.findTrackInfo(path);
    QMenu menu(this);
    menu.addAction(played ? tr("Mark as Unplayed") : tr("Mark as Played"), this, [this, path, played]() {
        m_songData->setPlayed(path, !played);
        refreshPodcasts();
    });
    menu.addSeparator();
    menu.addAction(MenuIcon(theme::Icon::Next, m_darkMode), tr("Play Next"), this, [this, episode]() { playNextTracks({episode}); });
    menu.addAction(MenuIcon(theme::Icon::Queue, m_darkMode), tr("Add to Queue"), this, [this, episode]() { addTracksToQueue({episode}); });
    menu.addAction(tr("Show in Folder"), this, [path]() { ShowInFileManager(path); });
    menu.exec(m_podcastEpisodesList->viewport()->mapToGlobal(pos));
}

} // namespace dusktune
