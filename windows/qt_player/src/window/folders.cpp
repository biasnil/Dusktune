#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/link_download.hpp"

#include <QCheckBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <thread>

// Folders page and library scan
namespace dusktune {

QWidget* PlayerWindow::buildFoldersTab()
{
    auto* w = new QWidget();
    auto* l = new QVBoxLayout(w);

    m_foldersList = new QListWidget();
    m_foldersList->setObjectName("FoldersList");
    m_foldersList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_foldersList->setResizeMode(QListView::Adjust); // rows follow the list's width
    l->addWidget(m_foldersList);

    auto* podcastNote = new QLabel(tr(
        "Tick Podcast for a folder of podcasts: its episodes only show in the Podcasts tab (never in Tracks, "
        "Albums, playlists or shuffle), continue where you left them, and .m4b files in it are found too."));
    podcastNote->setObjectName("MutedLabel");
    podcastNote->setWordWrap(true);
    l->addWidget(podcastNote);

    auto* addFolderButton = new QPushButton(tr("Add Folder..."));
    connect(addFolderButton, &QPushButton::clicked, this, &PlayerWindow::addFolder);

    auto* row = new QHBoxLayout();
    row->addStretch();
    row->addWidget(addFolderButton);
    row->addStretch();
    l->addLayout(row);

    return w;
}

void PlayerWindow::addFolder()
{
    QString dir = QFileDialog::getExistingDirectory(this, tr("Select Music Folder"));
    if (dir.isEmpty())
    {
        return;
    }
    if (!m_library.addFolder(dir))
    {
        return; // already added
    }
    refreshFoldersList();
    startLibraryScan(); // reads the new folder's songs in the background
}

void PlayerWindow::removeFolder(const QString& dir)
{
    m_library.removeFolder(dir);
    ++m_libraryRevision;
    refreshFoldersList();
    refreshTracksTable();
    refreshAlbumsAndArtists();
    updateLibraryStatsUi();
    refreshPodcasts();
    syncLibraryChanged();
}

void PlayerWindow::setFolderIsPodcast(const QString& dir, bool podcast)
{
    QStringList folders = m_library.podcastFolders();
    folders.removeAll(dir);
    if (podcast)
    {
        folders << dir;
    }
    m_library.setPodcastFolders(folders); // the songs move between Tracks and Podcasts at once
    refreshTracksTable();
    refreshAlbumsAndArtists();
    refreshPlaylistsList();
    updateLibraryStatsUi();
    refreshPodcasts();
    startLibraryScan(); // music and podcast folders hold different formats: finds the ones not looked for so far
}

void PlayerWindow::refreshFoldersList()
{
    m_foldersList->clear();
    for (const QString& dir : m_library.folders())
    {
        auto* item = new QListWidgetItem();
        m_foldersList->addItem(item);

        auto* rowWidget = new QWidget();
        auto* rowLayout = new QHBoxLayout(rowWidget);
        rowLayout->setContentsMargins(4, 2, 4, 2);
        rowLayout->addWidget(new QLabel(dir), 1);
        if (m_library.missingFolders().contains(dir))
        {
            auto* missing = new QLabel(tr("Not found right now"));
            missing->setObjectName("MutedLabel");
            missing->setToolTip(tr("Its songs come back by themselves when the folder does. Remove it if it's gone for good."));
            rowLayout->addWidget(missing);
        }

        auto* podcast = new QCheckBox(tr("Podcast"));
        podcast->setChecked(m_library.isPodcastFolder(dir));
        podcast->setToolTip(tr("This folder holds podcasts: show its episodes in the Podcasts tab only."));
        connect(podcast, &QCheckBox::toggled, this, [this, dir](bool checked) { setFolderIsPodcast(dir, checked); });
        rowLayout->addWidget(podcast);

        auto* removeButton = new QPushButton(tr("Remove"));
        connect(removeButton, &QPushButton::clicked, this, [this, dir]() { removeFolder(dir); });
        rowLayout->addWidget(removeButton);

        // Measured once it's in the list: before that the stylesheet's padding is missing and Remove gets squashed.
        // Width 0: the row takes the list's width.
        m_foldersList->setItemWidget(item, rowWidget);
        rowWidget->ensurePolished();
        removeButton->ensurePolished();
        podcast->ensurePolished();
        item->setSizeHint(QSize(0, rowWidget->sizeHint().height()));
    }
}

void PlayerWindow::refreshLibrary()
{
    startLibraryScan();
}

void PlayerWindow::startLibraryScan()
{
    if (m_scanThread)
    {
        m_scanPending = true; // one more pass once this one's done (e.g. a folder added mid-scan)
        return;
    }

    const QStringList folders = m_library.folders();
    const QStringList podcastFolders = m_library.podcastFolders();
    const QVector<TrackInfo> known = m_library.allTracks();
    m_scanCancel = std::make_shared<std::atomic<bool>>(false);
    auto cancel = m_scanCancel;

    m_scanThread = QThread::create([this, folders, podcastFolders, known, cancel]() {
        QElapsedTimer sinceReport;
        sinceReport.start();
        const MusicLibrary::ScanResult result = MusicLibrary::ScanFolders(folders, podcastFolders, known,
            [this, &sinceReport](int done, int total) {
                // About 12 updates a second is plenty for a progress bar.
                if (done == total || sinceReport.elapsed() >= 80)
                {
                    sinceReport.restart();
                    QMetaObject::invokeMethod(this, [this, done, total]() { onLibraryScanProgress(done, total); },
                                              Qt::QueuedConnection);
                }
            },
            *cancel);
        if (!cancel->load())
        {
            QMetaObject::invokeMethod(this, [this, result]() { onLibraryScanFinished(result); }, Qt::QueuedConnection);
        }
    });
    connect(m_scanThread, &QThread::finished, m_scanThread, &QObject::deleteLater);
    syncScanStarted();
    m_scanThread->start(QThread::LowPriority);

    m_refreshLibraryButton->setEnabled(false);
    m_analyzeButton->setEnabled(false);
    m_genreButton->setEnabled(false);
    m_scanLabel->setText(tr("Loading library\u2026"));
    m_scanPercentLabel->clear();
    m_scanProgress->setRange(0, 0); // "busy" until the file count is known
    updateTracksHeader(); // with no songs yet: placeholder rows while the tags are read
    // Only if it takes a moment: an up-to-date library is checked in a blink.
    QTimer::singleShot(300, this, [this]() {
        if (m_scanThread)
        {
            m_scanBar->show();
        }
    });
}

void PlayerWindow::onLibraryScanProgress(int done, int total)
{
    m_scanProgress->setRange(0, qMax(1, total));
    m_scanProgress->setValue(done);
    m_scanLabel->setText(tr("Loading library\u2026 %1 of %2").arg(QLocale().toString(done), QLocale().toString(total)));
    m_scanPercentLabel->setText(QStringLiteral("%1%").arg(total > 0 ? done * 100 / total : 0));
}

void PlayerWindow::onLibraryScanFinished(const MusicLibrary::ScanResult& scanned)
{
    m_scanThread = nullptr; // finishing on its own; deleteLater cleans it up

    // A folder removed while the scan ran must not come back with it.
    const QVector<TrackInfo> tracks = TracksInFolders(scanned.tracks, m_library.folders());
    QStringList missing = scanned.missingFolders;
    missing.removeIf([this](const QString& dir) { return !m_library.folders().contains(dir); });
    const bool sameFolders = missing == m_library.missingFolders();

    // The usual case at launch. Rebuilding every view would make a big library hitch for nothing.
    bool unchanged = sameFolders && tracks.size() == m_library.allTracks().size();
    for (int i = 0; unchanged && i < tracks.size(); ++i)
    {
        const TrackInfo& a = tracks[i];
        const TrackInfo& b = m_library.allTracks()[i];
        unchanged = a.path == b.path && a.modifiedMs == b.modifiedMs && a.sizeBytes == b.sizeBytes && a.addedMs == b.addedMs;
    }

    if (!unchanged)
    {
        m_library.setMissingFolders(missing);
        m_library.setTracks(tracks);
        const int revision = ++m_libraryRevision;
        m_background.start([this, tracks, revision]() {
            MusicLibrary::SaveCache(tracks);
            QMetaObject::invokeMethod(this, [this, revision]() { m_savedRevision = revision; }, Qt::QueuedConnection);
        });
        if (!sameFolders)
        {
            refreshFoldersList();
            watchMissingFolders();
        }
        refreshTracksTable();
        refreshAlbumsAndArtists();
        refreshPlaylistsList();
        updateLibraryStatsUi();
        refreshPodcasts();
        if (m_linkDialog)
        {
            updateKnownArtists();
        }
    }

    m_scanBar->hide();
    updateTracksHeader(); // the songs, or (still none) how to add some
    m_refreshLibraryButton->setEnabled(true);
    updateAnalysisProgressUi(); // re-enables Analyze
    updateGenreProgressUi();    // ...and Detect Genres
    syncScanFinished();

    if (m_scanPending)
    {
        m_scanPending = false;
        startLibraryScan();
    }
}

// Looks every few seconds whether a missing folder is back, then rescans.
// Off the UI thread: a PC that's off takes long to say no.
void PlayerWindow::watchMissingFolders()
{
    if (!m_missingTimer)
    {
        m_missingTimer = new QTimer(this);
        m_missingTimer->setInterval(5000);
        enum : int { Idle, Looking, Back };
        auto state = std::make_shared<std::atomic<int>>(Idle);
        connect(m_missingTimer, &QTimer::timeout, this, [this, state]() {
            if (state->load() == Back)
            {
                state->store(Idle);
                startLibraryScan();
            }
            else if (state->load() == Idle)
            {
                state->store(Looking);
                std::thread([state, missing = m_library.missingFolders()]() {
                    const bool back = std::any_of(missing.begin(), missing.end(), [](const QString& dir) { return QFileInfo(dir).isDir(); });
                    state->store(back ? Back : Idle);
                }).detach();
            }
        });
    }
    if (m_library.missingFolders().isEmpty())
    {
        m_missingTimer->stop();
    }
    else if (!m_missingTimer->isActive())
    {
        m_missingTimer->start();
    }
}

} // namespace dusktune
