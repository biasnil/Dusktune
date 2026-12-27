#include "dusktune/player_window.hpp"

#include "dusktune/audio_formats.hpp"
#include "dusktune/audiobooks_page.hpp"
#include "dusktune/device_sound_controller.hpp"
#include "dusktune/dialogs/audiobook_dialog.hpp"
#include "dusktune/output_device_monitor.hpp"
#include "dusktune/podcasts.hpp"
#include "dusktune/sync/sync_service.hpp"
#include "dusktune/update_checker.hpp"
#include "dusktune/warnings.hpp"
#include "dusktune/widgets/library_views.hpp"
#include "dusktune/widgets/online_views.hpp"
#include "dusktune/widgets/single_page_stacked_widget.hpp"
#include "dusktune/widgets/tracks_table.hpp"
#include "dusktune/widgets/up_next_panel.hpp"
#include "dusktune/widgets/video_background_widget.hpp"
#include "dusktune/windows_integration.hpp"

#include <QAbstractButton>
#include <QAction>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEvent>
#include <QFileInfo>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent>
#include <QNetworkAccessManager>
#include <QResizeEvent>
#include <QScreen>
#include <QShortcut>
#include <QSlider>
#include <QStackedWidget>
#include <QStyleHints>
#include <QSystemTrayIcon>
#include <QTabWidget>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

// The window itself: start, exit, events, shortcuts, the update tick
namespace dusktune {

PlayerWindow::PlayerWindow(QWidget* parent) : QWidget(parent)
{
    setWindowTitle("Dusktune");
    // 1200x780, or 90% of a smaller screen (taskbar excluded).
    QSize initialSize(1200, 780);
    if (QScreen* screen = QGuiApplication::primaryScreen())
    {
        const QRect available = screen->availableGeometry();
        initialSize = initialSize.boundedTo(QSize(available.width() * 9 / 10, available.height() * 9 / 10));
    }
    resize(initialSize);

    // Queued: it comes from a Windows thread.
    m_engine.outputRerouted = [this]() {
        QMetaObject::invokeMethod(this, [this]() {
            if (m_outputMonitor)
            {
                m_outputMonitor->refresh(); // the new device's sound, if it isn't in place yet
            }
            m_engine.releaseOutput();
        }, Qt::QueuedConnection);
    };
    if (!m_engine.init())
    {
        ErrorReporter::warn(this, tr("Audio engine failed to start"),
            tr("The audio engine could not be initialized (no audio device found?). Playback controls won't work."));
    }

    m_network = new QNetworkAccessManager(this);
    m_updateChecker = new UpdateChecker(m_network, this); // before the Settings tab, which shows its state

    m_stack = new SinglePageStackedWidget();
    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->addWidget(m_stack);

    // Before the pages are built: the Wallpapers page shows it.
    m_wallpaperLibrary.load();

    // ~PlayerWindow deletes the analyzers before the store: they write into it.
    m_songData = new SongDataStore();
    m_songData->load();
    m_analyzer = new LibraryAnalyzer(m_songData);
    connect(m_analyzer, &LibraryAnalyzer::progressChanged, this, &PlayerWindow::updateAnalysisProgressUi);
    connect(m_analyzer, &LibraryAnalyzer::finished, this, &PlayerWindow::onAnalysisFinished);
    m_genreAnalyzer = new GenreAnalyzer(m_songData);
    connect(m_genreAnalyzer, &GenreAnalyzer::progressChanged, this, &PlayerWindow::updateGenreProgressUi);
    connect(m_genreAnalyzer, &GenreAnalyzer::finished, this, [this]() {
        updateGenreProgressUi();
        // Newly detected genres replace empty and "Music"-like ones in the list.
        refreshTracksTable();
        updateLibraryStatsUi();
    });

    m_sync = std::make_unique<sync::SyncService>(); // before the Sync page, which shows it

    m_visualizerMedia.load();
    m_smartPlaylists = LoadSmartPlaylists();

    // Theme "System" follows Windows' light/dark setting, live.
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this]() {
        if (m_themeMode == 0)
        {
            applyTheme();
        }
    });

    // The library screen: (sidebar | page + Up Next) over the full-width player bar
    m_background.setMaxThreadCount(1);
    m_background.setThreadPriority(QThread::LowPriority);
    m_covers = new CoverCache(this);
    m_webImages = new WebImageCache(m_network, this);
    auto* libraryPage = new QWidget();
    auto* libraryLayout = new QVBoxLayout(libraryPage);
    libraryLayout->setContentsMargins(0, 0, 0, 0);
    libraryLayout->setSpacing(0);
    auto* libraryRow = new QHBoxLayout();
    libraryRow->setContentsMargins(0, 0, 0, 0);
    libraryRow->setSpacing(0);

    auto* mainArea = new QWidget();
    auto* rootLayout = new QVBoxLayout(mainArea);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // The search box sits in the sidebar (buildSidebar); what it finds shows in Tracks.
    m_searchBar = new QLineEdit();
    m_searchBar->setObjectName("SearchBar");
    m_searchBar->setPlaceholderText(tr("Search library"));
    m_searchBar->setAccessibleName(tr("Search library"));
    m_searchBar->setClearButtonEnabled(true);
    m_searchBar->setFocusPolicy(Qt::ClickFocus); // not focused at start (its accent border); Ctrl+F still goes there
    m_searchIconAction = m_searchBar->addAction(QIcon(), QLineEdit::LeadingPosition);
    connect(m_searchBar, &QLineEdit::textChanged, this, &PlayerWindow::applySearchFilter);

    m_tabs = new QTabWidget();
    m_tabs->tabBar()->hide(); // navigation lives in the sidebar
    m_tabs->setDocumentMode(true);

    // Up Next sits beside the page, not over the player bar.
    auto* contentRow = new QHBoxLayout();
    contentRow->setContentsMargins(0, 0, 0, 0);
    contentRow->setSpacing(0);
    contentRow->addWidget(m_tabs, 1);
    m_upNextPanel = new UpNextPanel();
    m_upNextPanel->hide();
    auto* upNextBox = new QVBoxLayout();
    upNextBox->setContentsMargins(0, 16, 16, 16);
    upNextBox->addWidget(m_upNextPanel);
    contentRow->addLayout(upNextBox);
    rootLayout->addLayout(contentRow, 1);

    connect(m_upNextPanel, &UpNextPanel::closeRequested, this, [this]() { setUpNextVisible(false); });
    connect(m_upNextPanel, &UpNextPanel::jumpToPlayingNext, this, [this](int position) {
        rememberLongTrackPosition();
        abortCrossfade();
        m_queue.jumpToManual(position);
        loadTrack(m_queue.currentTrack());
    });
    connect(m_upNextPanel, &UpNextPanel::jumpToListItem, this, [this](int index) {
        rememberLongTrackPosition();
        abortCrossfade();
        m_queue.jumpTo(index);
        loadTrack(m_queue.currentTrack(), true, partStart());
    });
    connect(m_upNextPanel, &UpNextPanel::removePlayingNext, this, [this](int position) {
        settleHandOff();
        m_queue.removeFromManualQueue(position);
        refreshUpNext();
    });
    connect(m_upNextPanel, &UpNextPanel::movePlayingNext, this, [this](int from, int to) {
        settleHandOff();
        m_queue.moveInManualQueue(from, to);
        refreshUpNext();
    });
    connect(m_upNextPanel, &UpNextPanel::removeListItem, this, [this](int index) {
        settleHandOff();
        m_queue.removeAt(index);
        refreshUpNext();
    });
    connect(m_upNextPanel, &UpNextPanel::clearPlayingNextRequested, this, [this]() {
        settleHandOff();
        m_queue.clearManualQueue();
        refreshUpNext();
    });
    connect(m_upNextPanel, &UpNextPanel::saveAsPlaylistRequested, this, &PlayerWindow::saveQueueAsPlaylist);
    // History rows are positions in the shown History list (the last 20 played, minus the current track).
    auto historyTrack = [this](int position) -> std::optional<TrackInfo> {
        const int pastCount = m_playHistory.size() - (!m_queue.isEmpty() && m_engine.isLoaded() ? 1 : 0); // same as refreshUpNext
        const int index = qMax(0, pastCount - 20) + position;
        if (index < 0 || index >= pastCount)
        {
            return std::nullopt;
        }
        return m_playHistory[index];
    };
    connect(m_upNextPanel, &UpNextPanel::playHistoryNow, this, [this, historyTrack](int position) {
        if (const std::optional<TrackInfo> track = historyTrack(position))
        {
            if (syncSendsButtons())
            {
                setQueueAndPlay({*track}, 0); // Next would be the phone's
                return;
            }
            // In front of everything queued, then skip to it: the list carries on afterwards.
            settleHandOff();
            m_queue.playNext({*track});
            next(false);
        }
    });
    connect(m_upNextPanel, &UpNextPanel::playHistoryNext, this, [this, historyTrack](int position) {
        if (const std::optional<TrackInfo> track = historyTrack(position))
        {
            playNextTracks({*track});
        }
    });
    connect(m_upNextPanel, &UpNextPanel::addHistoryToQueue, this, [this, historyTrack](int position) {
        if (const std::optional<TrackInfo> track = historyTrack(position))
        {
            addTracksToQueue({*track});
        }
    });

    m_toast = new QLabel(this);
    m_toast->setObjectName("Toast");
    m_toast->hide();
    m_toastTimer = new QTimer(this);
    m_toastTimer->setSingleShot(true);
    connect(m_toastTimer, &QTimer::timeout, m_toast, &QWidget::hide);

    buildPages();
    QWidget* playerBar = buildPlayerBar();

    libraryRow->addWidget(buildSidebar());
    libraryRow->addWidget(mainArea, 1);
    libraryLayout->addLayout(libraryRow, 1);
    libraryLayout->addWidget(playerBar); // the window's whole width, under the sidebar too

    connect(m_tabs, &QTabWidget::currentChanged, this, &PlayerWindow::onTabChanged);
    connect(m_tabs, &QTabWidget::currentChanged, this, &PlayerWindow::fitTracksColumns); // if Tracks wasn't showing at start
    showPage(Page::Tracks);
    onTabChanged(m_tabs->currentIndex()); // showPage doesn't emit if Tracks was already current

    m_stack->insertWidget(LibraryScreen, libraryPage);
    m_stack->insertWidget(NowPlayingScreen, buildNowPlayingPage());
    m_stack->setCurrentIndex(LibraryScreen);
    // Decodes only while it's on screen: without hardware video conversion it costs CPU.
    m_wallpaperWidget->setPaused(true);
    connect(m_stack, &QStackedWidget::currentChanged, this, [this](int index) {
        m_wallpaperWidget->setPaused(index != NowPlayingScreen || isMinimized());
        updateVisualizerActive();
    });

    // Position, end of track and crossfades are polled.
    m_updateTimer = new QTimer(this);
    connect(m_updateTimer, &QTimer::timeout, this, &PlayerWindow::updatePlayback);
    m_updateTimer->start(200);

    setupShortcuts();
    loadSettings();
    setupSyncLibrary();
    setupSyncPlayer();
    if (m_sync->store().isOn())
    {
        m_sync->link()->start(); // now that the page, the library and the player all hear its signals
    }
    m_deviceSound->start(m_outputMonitor->device()); // after the saved EQ and headphone correction are live
    restoreQueueState(); // needs the library (loadSettings) to look tracks up
    startLibraryScan();  // checks the cached library against the disk, in the background
    QTimer::singleShot(0, this, &PlayerWindow::fitTracksColumns); // once the window is on screen

    setupWindowsIntegration();
    QTimer::singleShot(3000, this, [this]() { m_startupSettled = true; }); // the restored song isn't "new"
    setAcceptDrops(true); // music files to play, folders to add (dropEvent)
    connect(qApp, &QCoreApplication::aboutToQuit, this, &PlayerWindow::saveBeforeExit); // e.g. Windows shutting down while in the tray

    // Development aid: DUSKTUNE_SNAPSHOT="4:playlists.png;nowplaying:np.png" saves pictures of those pages
    // (a number from Page, or "nowplaying") a few seconds after start, then quits.
    const QString snapshots = qEnvironmentVariable("DUSKTUNE_SNAPSHOT");
    if (!snapshots.isEmpty())
    {
        QTimer::singleShot(4000, this, [this, snapshots]() {
            for (const QString& entry : snapshots.split(';', Qt::SkipEmptyParts))
            {
                const QString page = entry.section(':', 0, 0);
                const QString file = entry.section(':', 1);
                if (page == QLatin1String("nowplaying"))
                {
                    m_stack->setCurrentIndex(NowPlayingScreen);
                }
                else
                {
                    m_stack->setCurrentIndex(LibraryScreen);
                    const Page shown = static_cast<Page>(page.section('.', 0, 0).toInt());
                    showPage(shown);
                    if (shown == Page::Sound && page.contains('.')) // Sound's own pages: 5.0, 5.1, 5.2
                    {
                        m_soundModes->button(page.section('.', 1).toInt())->click();
                    }
                }
                QElapsedTimer settle;
                settle.start();
                while (settle.elapsed() < 1500)
                {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
                }
                grab().save(file);
            }
            QCoreApplication::exit(0);
        });
    }
}

PlayerWindow::~PlayerWindow()
{
    m_syncLibraryPool.waitForDone(); // it hands the library to Sync
    m_sync.reset(); // its thread hands work to this window
    if (m_scanThread)
    {
        m_scanCancel->store(true); // it stops after the file it's reading
        m_scanThread->wait();
    }
    m_background.clear();
    m_background.waitForDone();
    // The analyzers write into the store, so they go first; disconnected, or "finished" would reach a half-destroyed window.
    m_analyzer->disconnect();
    delete m_analyzer;
    m_genreAnalyzer->disconnect();
    delete m_genreAnalyzer;
    delete m_songData; // saves anything pending
}

void PlayerWindow::saveBeforeExit()
{
    if (m_savedForExit)
    {
        return; // closeEvent and aboutToQuit can both come
    }
    m_savedForExit = true;
    syncBeforeExit();
    mergeSyncedLists(); // what waited for a window that closed just now
    rememberLongTrackPosition();
    m_songData->saveNow();
    m_bookStore->saveNow();
    saveQueueState();
    m_background.clear();
    m_background.waitForDone();
    if (m_savedRevision != m_libraryRevision)
    {
        MusicLibrary::SaveCache(m_library.allTracks()); // keeps tag edits made since the last scan (podcasts too)
    }
    m_syncLibraryPool.waitForDone(); // it may be saving older playlists
    saveSettings();
    m_wallpaperLibrary.save();
}

void PlayerWindow::closeEvent(QCloseEvent* event)
{
    // "Keep playing in the tray": closing only hides the window. Quit is in the tray icon's menu.
    if (m_keepPlayingInTray && !m_quitting && m_tray && m_tray->isVisible())
    {
        hide();
        event->ignore();
        if (!m_trayHintShown)
        {
            m_trayHintShown = true;
            m_tray->showMessage(QStringLiteral("Dusktune"),
                                tr("Dusktune keeps playing here. Right-click the icon to quit."),
                                windowIcon(), 5000);
        }
        return;
    }
    saveBeforeExit();
    QWidget::closeEvent(event);
}

// What a drop can hold: folders to add, and the files Dusktune plays (IsPlayableFile).
void PlayerWindow::dragEnterEvent(QDragEnterEvent* event)
{
    for (const QUrl& url : event->mimeData()->urls())
    {
        const QString path = url.toLocalFile();
        if (!path.isEmpty() && (QFileInfo(path).isDir() || IsPlayableFile(path)))
        {
            event->acceptProposedAction();
            return;
        }
    }
}

void PlayerWindow::dropEvent(QDropEvent* event)
{
    QVector<TrackInfo> tracks;
    QStringList addedFolders;
    for (const QUrl& url : event->mimeData()->urls())
    {
        const QString path = url.toLocalFile();
        if (path.isEmpty())
        {
            continue;
        }
        if (QFileInfo(path).isDir())
        {
            if (m_library.addFolder(path))
            {
                addedFolders << QDir::toNativeSeparators(path);
            }
        }
        else if (IsPlayableFile(path))
        {
            tracks << m_library.findTrackInfo(path);
        }
    }
    event->acceptProposedAction();
    if (!addedFolders.isEmpty())
    {
        refreshFoldersList();
        startLibraryScan(); // reads the new folders' songs in the background
    }
    if (!tracks.isEmpty())
    {
        setQueueAndPlay(tracks, 0, tr("Dropped files"));
    }
    if (!addedFolders.isEmpty())
    {
        showToast(addedFolders.size() == 1 ? tr("Added %1 to the library.").arg(addedFolders.first())
                                           : tr("Added %1 folders to the library.").arg(addedFolders.size()));
    }
}

void PlayerWindow::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::WindowStateChange)
    {
        m_wallpaperWidget->setPaused(isMinimized() || m_stack->currentIndex() != NowPlayingScreen);
        updateVisualizerActive();
    }
    QWidget::changeEvent(event);
}

void PlayerWindow::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (m_sidebar)
    {
        fitSidebarToWindow();
        fitBarsToWindow();
    }
    // Now Playing's title only depends on the cover's width: fitBarsToWindow() sees to it.
    if (!m_miniTitleFullText.isEmpty())
    {
        applyElidedMiniTitle();
    }
}

bool PlayerWindow::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Resize)
    {
        if (watched == m_tracksPage)
        {
            QTimer::singleShot(0, this, &PlayerWindow::layoutTracksOverlays); // once the page's layout has caught up
        }
        else if (m_tracksTable && watched == m_tracksTable->viewport())
        {
            fitTracksColumns();
        }
        else if (m_upNextText && watched == m_upNextText)
        {
            updateUpNextCard(); // its text is cut to the card's width
        }
    }
    if (!m_lyricsList || watched != m_lyricsList->viewport()) // (the library pages get events before Now Playing exists)
    {
        return QWidget::eventFilter(watched, event);
    }
    if (event->type() == QEvent::Resize)
    {
        updateLyricsPadding();
    }

    if (event->type() == QEvent::MouseMove || event->type() == QEvent::Leave)
    {
        QListWidgetItem* item = nullptr;
        if (event->type() == QEvent::MouseMove)
        {
            item = m_lyricsList->itemAt(static_cast<QMouseEvent*>(event)->pos());
        }

        int index = item ? m_lyricsList->row(item) - m_lyricsLead : -1;
        // Plain lyrics have no times to go to, so no hover either.
        const bool hasTimestamp = index >= 0 && index < m_syncedLyrics.size();
        if (!hasTimestamp)
        {
            index = -1;
        }

        if (index != m_hoveredLyricsLineIndex)
        {
            if (QListWidgetItem* old = m_hoveredLyricsLineIndex >= 0 ? m_lyricsList->item(m_hoveredLyricsLineIndex + m_lyricsLead) : nullptr)
            {
                QFont font = old->font();
                font.setUnderline(false);
                old->setFont(font);
            }
            m_hoveredLyricsLineIndex = index;
            if (m_hoveredLyricsLineIndex >= 0)
            {
                QFont font = item->font();
                font.setUnderline(true);
                item->setFont(font);
            }
        }
        m_lyricsList->viewport()->setCursor(hasTimestamp ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
    else if (event->type() == QEvent::MouseButtonRelease)
    {
        auto* mouseEvent = static_cast<QMouseEvent*>(event);
        if (mouseEvent->button() == Qt::LeftButton)
        {
            QListWidgetItem* item = m_lyricsList->itemAt(mouseEvent->pos());
            int index = item ? m_lyricsList->row(item) - m_lyricsLead : -1;
            if (index >= 0 && index < m_syncedLyrics.size())
            {
                seekTo(qMax(0.0f, m_syncedLyrics[index].seconds + m_lyricsOffsetMs / 1000.0f)); // the line's own time, with the offset
                // The next tick moves the seek sliders and the highlight.
            }
        }
    }

    return QWidget::eventFilter(watched, event);
}

void PlayerWindow::setupShortcuts()
{
    // Text fields keep plain Space, Left and Right for themselves; anywhere else these get the keys.

    auto* playPause = new QShortcut(QKeySequence(Qt::Key_Space), this);
    connect(playPause, &QShortcut::activated, this, &PlayerWindow::togglePlayPause);

    auto* nextShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Right), this);
    connect(nextShortcut, &QShortcut::activated, this, [this]() { next(false); });

    auto* prevShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Left), this);
    connect(prevShortcut, &QShortcut::activated, this, &PlayerWindow::previous);

    auto* seekForward = new QShortcut(QKeySequence(Qt::Key_Right), this);
    connect(seekForward, &QShortcut::activated, this, [this]() { seekBySeconds(5.0f); });

    auto* seekBack = new QShortcut(QKeySequence(Qt::Key_Left), this);
    connect(seekBack, &QShortcut::activated, this, [this]() { seekBySeconds(-5.0f); });

    auto* volumeUp = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Up), this);
    connect(volumeUp, &QShortcut::activated, this, [this]() { adjustVolume(5); });

    auto* volumeDown = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Down), this);
    connect(volumeDown, &QShortcut::activated, this, [this]() { adjustVolume(-5); });

    auto* muteShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_M), this);
    connect(muteShortcut, &QShortcut::activated, this, &PlayerWindow::toggleMute);

    auto* shuffleShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_S), this);
    connect(shuffleShortcut, &QShortcut::activated, this, &PlayerWindow::cycleShuffleMode);

    auto* repeatShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), this);
    connect(repeatShortcut, &QShortcut::activated, this, &PlayerWindow::cycleRepeatMode);

    auto* fullScreenShortcut = new QShortcut(QKeySequence(Qt::Key_F11), this);
    connect(fullScreenShortcut, &QShortcut::activated, this, &PlayerWindow::toggleFullScreen);

    auto* searchFocusShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_F), this);
    connect(searchFocusShortcut, &QShortcut::activated, this, &PlayerWindow::focusSearch);

    // Dedicated media keys, where the keyboard has them.
    auto* mediaTogglePlayPause = new QShortcut(QKeySequence(Qt::Key_MediaTogglePlayPause), this);
    connect(mediaTogglePlayPause, &QShortcut::activated, this, &PlayerWindow::togglePlayPause);

    auto* mediaPlay = new QShortcut(QKeySequence(Qt::Key_MediaPlay), this);
    connect(mediaPlay, &QShortcut::activated, this, &PlayerWindow::togglePlayPause);

    auto* mediaStop = new QShortcut(QKeySequence(Qt::Key_MediaStop), this);
    connect(mediaStop, &QShortcut::activated, this, &PlayerWindow::stop);

    auto* mediaNext = new QShortcut(QKeySequence(Qt::Key_MediaNext), this);
    connect(mediaNext, &QShortcut::activated, this, [this]() { next(false); });

    auto* mediaPrev = new QShortcut(QKeySequence(Qt::Key_MediaPrevious), this);
    connect(mediaPrev, &QShortcut::activated, this, &PlayerWindow::previous);
}

void PlayerWindow::showToast(const QString& message)
{
    m_toast->setText(message);
    m_toast->adjustSize();
    // Centered just above the player bar.
    m_toast->move((width() - m_toast->width()) / 2, height() - m_toast->height() - 130);
    m_toast->raise();
    m_toast->show();
    m_toastTimer->start(2500);
}

void PlayerWindow::updatePlayback()
{
    updatePlayPauseIcons(); // catches changes that don't go through play()/pause() (end of queue, media keys...)
    if (syncTick())
    {
        return;
    }

    if (!m_engine.isLoaded() || m_seeking)
    {
        return;
    }
    ++m_tickCount;

    float cursor = m_engine.cursorSeconds();
    float length = m_engine.lengthSeconds();
    const float end = m_queue.isEmpty() ? length : trackEnd(m_queue.currentTrack(), length);
    if (m_windowsMedia)
    {
        m_windowsMedia->setProgress(cursor, length); // the taskbar icon
    }

    if (!m_syncedLyrics.isEmpty())
    {
        updateSyncedLyricsHighlight(cursor - m_lyricsOffsetMs / 1000.0f); // "+" shows the lines later
    }

    m_seekSlider->blockSignals(true); // not the user's seek
    m_seekSlider->setValue(static_cast<int>(cursor));
    m_seekSlider->blockSignals(false);

    if (!m_seeking) // both seek sliders share it
    {
        m_bigSeekSlider->blockSignals(true);
        m_bigSeekSlider->setRange(0, static_cast<int>(length));
        m_bigSeekSlider->setValue(static_cast<int>(cursor));
        m_bigSeekSlider->blockSignals(false);
    }

    const QString elapsedText = FormatDuration(static_cast<int>(cursor));
    const QString durationText = FormatDuration(static_cast<int>(length));
    m_timeLabel->setText(elapsedText);
    m_bigTimeLabel->setText(elapsedText);
    m_durationLabel->setText(durationText);
    m_bigDurationLabel->setText(durationText);
    if (!m_chapters.isEmpty())
    {
        int chapter = -1;
        for (int i = 0; i < m_chapters.size() && m_chapters[i].startSeconds <= cursor + 0.25f; ++i)
        {
            chapter = i;
        }
        if (chapter != m_currentChapter)
        {
            m_currentChapter = chapter;
            updatePlayingFrom();
        }
    }
    if (m_bookDialog && !m_queue.isEmpty())
    {
        m_bookDialog->setPlaying(m_queue.currentTrack().path, cursor);
    }
    if (m_engine.isLive())
    {
        m_durationLabel->setText(tr("LIVE"));
        m_bigDurationLabel->setText(tr("LIVE"));
        if (const QString title = m_engine.streamTitle(); title != m_lastStreamTitle)
        {
            m_lastStreamTitle = title;
            showStreamTitle();
        }
    }

    fitTimeLabels();

    updateSleepTimer(cursor, end);

    const bool playing = m_engine.isPlaying();
    if (playing && m_tickCount % 25 == 0)
    {
        rememberLongTrackPosition(); // every ~5 s, so a crash or power cut loses little
    }
    if (playing && !m_queue.isEmpty())
    {
        countPlayIfDue(cursor, length);
        const QString& path = m_queue.currentTrack().path;
        if (length > 0.0f && cursor >= length - kPodcastPlayedWithinSeconds && isPodcast(path)
            && !m_songData->statsFor(path).played)
        {
            m_songData->setPlayed(path, true); // outros and ads at the end don't need listening to
            refreshPodcasts();
        }
    }
    if (syncFollowTick())
    {
        return;
    }
    // With B close to the end, the song can run out before this sees it pass B.
    if (const bool ended = m_engine.isAtEnd(); m_abState == AbState::Looping && (cursor >= m_abB || ended))
    {
        seekTo(m_abA); // A-B repeat: back to A
        if (ended)
        {
            m_engine.play();
        }
        return;
    }

    if (!m_queue.isEmpty())
    {
        findSongEdges(m_queue.currentTrack());
        if (playing && skipOpeningSilence())
        {
            return;
        }
    }

    if (m_engine.isCrossfading())
    {
        updateCrossfadeProgress(cursor, end);
        return;
    }

    // Glide back to normal speed after a beat-matched crossfade.
    const float pitch = m_engine.activePitch();
    if (pitch != 1.0f)
    {
        const float difference = 1.0f - pitch;
        m_engine.setActivePitch(std::abs(difference) < 0.002f ? 1.0f : pitch + difference * 0.12f);
    }

    if (playing && !m_handOffBlocked && m_queue.repeatMode() != RepeatMode::One && m_sleepMinutes != -1
        && m_abState == AbState::Off && !m_queue.isEmpty() && length > 0.0f)
    {
        prepareHandOff(cursor, end);
        if (m_engine.isCrossfading())
        {
            return;
        }
    }

    // The track ended by itself without a hand-off: end of the queue, Repeat One, a failed preload.
    // m_wasAtEnd: next() runs once, not on every tick after the end.
    bool atEnd = m_engine.isAtEnd() || (playing && end < length && cursor >= end && m_abState != AbState::Looping);
    if (atEnd && !m_wasAtEnd)
    {
        if (m_sleepMinutes == -1)
        {
            // Sleep timer "End of Track": stop here instead of moving on.
            rememberLongTrackPosition();
            pause();
            setSleepTimer(0);
        }
        else
        {
            next(true);
        }
    }
    m_wasAtEnd = atEnd;
}

} // namespace dusktune
