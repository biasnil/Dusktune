#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/app_files.hpp"
#include "dusktune/audiobooks_page.hpp"
#include "dusktune/ffmpeg_audio.hpp"
#include "dusktune/song_analysis.hpp"
#include "dusktune/track_metadata.hpp"
#include "dusktune/widgets/click_seek_slider.hpp"
#include "dusktune/widgets/clickable_widget.hpp"
#include "dusktune/widgets/library_views.hpp"
#include "dusktune/widgets/video_background_widget.hpp"
#include "dusktune/widgets/visualizer_widget.hpp"
#include "dusktune/windows_integration.hpp"

#include <QAction>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLinearGradient>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QStackedLayout>
#include <QStackedWidget>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace dusktune {

QWidget* PlayerWindow::buildNowPlayingPage()
{
    // Three layers: the ambient background (the blurred cover, or generated art), the video wallpaper, the content.
    // The page is dark in both themes, so everything on it is drawn light.
    auto* page = new QWidget();
    m_ambientBackground = new QLabel();
    m_ambientBackground->setScaledContents(true);
    m_ambientBackground->setStyleSheet("background: #0b0a0b;");
    m_wallpaperWidget = new VideoBackgroundWidget();

    auto* content = new QWidget();
    content->setObjectName("NowPlayingContent");
    content->setAttribute(Qt::WA_StyledBackground); // a plain QWidget only paints a stylesheet background with this
    // Light-on-dark overrides for the shared button and slider styles.
    content->setStyleSheet(
        // A tint over the video wallpaper, darker towards the dock, so the light text always reads.
        "QWidget#NowPlayingContent { background: qlineargradient(x1:0, y1:0, x2:0, y2:1,"
        " stop:0 rgba(15,12,13,89), stop:1 rgba(15,12,13,204)); }"
        "QPushButton#IconButton:hover { background: rgba(255,255,255,28); }"
        "QPushButton#IconButton:pressed { background: rgba(255,255,255,16); }"
        "QPushButton#PillToggle { color: rgba(255,255,255,170); border-color: rgba(255,255,255,70); }"
        "QPushButton#PillToggle:hover { color: white; }"
        "QLabel#NowPlayingTime { color: rgba(255,255,255,150); font-size: 11px; }"
        "QLabel#NowPlayingCaption { color: rgba(244,235,229,150); font-size: 10px; }"
        "QLabel#NowPlayingSource { color: #f4ebe5; font-size: 13px; font-weight: 500; }"
        "QLabel#SourceTag { background: rgba(255,255,255,22); color: rgba(244,235,229,200); border-radius: 6px;"
        " padding: 2px 7px; font-size: 11px; }"
        "QWidget#UpNextCard { background: rgba(244,235,229,20); border-radius: 8px; }"
        "QWidget#UpNextCard:hover { background: rgba(244,235,229,34); }"
        "QSlider::groove:horizontal { background: rgba(244,235,229,46); }"
        "QSlider::add-page:horizontal { background: rgba(244,235,229,46); }"
        "QSlider::sub-page:horizontal { background: #f4ebe5; }"
        "QSlider::handle:horizontal { background: white; }");
    m_nowPlayingPage = content;
    m_nowPlayingStyle = content->styleSheet();
    // Right-click anywhere: Love, Add to Playlist, Edit Tags, Change Cover...
    content->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(content, &QWidget::customContextMenuRequested, this, [this, content](const QPoint& pos) {
        showNowPlayingMenu(content->mapToGlobal(pos));
    });
    auto* pageLayout = new QVBoxLayout(content);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    pageLayout->setSpacing(0);

    addNowPlayingTop(pageLayout);
    pageLayout->addStretch(1);

    QWidget* song = buildNowPlayingSong();
    QWidget* lyrics = buildLyricsPanel();
    auto* mainRow = new QHBoxLayout();
    m_nowPlayingMain = mainRow;
    mainRow->setContentsMargins(80, 0, 80, 0);
    mainRow->setSpacing(72);
    mainRow->addWidget(song, 0, Qt::AlignVCenter);
    mainRow->addWidget(lyrics, 1);
    // The lyrics are exactly as tall as the song's column.
    auto* mainBox = new QWidget();
    mainBox->setLayout(mainRow);
    pageLayout->addWidget(mainBox);
    pageLayout->addStretch(1);

    addNowPlayingDock(pageLayout);

    // StackAll shows every layer, but only the current one gets mouse and keyboard input.
    auto* pageLayers = new QStackedLayout(page);
    pageLayers->setStackingMode(QStackedLayout::StackAll);
    pageLayers->addWidget(m_ambientBackground);
    pageLayers->addWidget(m_wallpaperWidget);
    pageLayers->addWidget(content);
    pageLayers->setCurrentWidget(content);
    // The order on screen, explicitly: adding the first layer made it current and raised it.
    m_wallpaperWidget->stackUnder(content);
    m_ambientBackground->stackUnder(m_wallpaperWidget);

    updatePlayingFrom();
    updateUpNextCard();
    return page;
}

// Back | "PLAYING FROM ALBUM" over its name | bookmark, chapters, Play on, visualizer, sleep timer, full screen.
void PlayerWindow::addNowPlayingTop(QVBoxLayout* page)
{
    auto* topRow = new QHBoxLayout();
    topRow->setContentsMargins(28, 20, 28, 0);
    topRow->setSpacing(4);
    auto* topLeft = new QWidget();
    auto* topRight = new QWidget();
    topLeft->setFixedWidth(5 * 38 + 4 * 4); // as wide as the right side, so the middle is centered
    topRight->setFixedWidth(5 * 38 + 4 * 4);
    auto* topLeftLayout = new QHBoxLayout(topLeft);
    topLeftLayout->setContentsMargins(0, 0, 0, 0);
    m_backButton = MakeIconButton(38, 20, tr("Back to library"));
    connect(m_backButton, &QPushButton::clicked, this, [this]() { m_stack->setCurrentIndex(LibraryScreen); });
    topLeftLayout->addWidget(m_backButton);
    topLeftLayout->addStretch();
    topRow->addWidget(topLeft);

    auto* source = new QVBoxLayout();
    source->setSpacing(2);
    m_playingFromCaption = new QLabel();
    m_playingFromCaption->setObjectName("NowPlayingCaption");
    QFont sourceCaptionFont = m_playingFromCaption->font();
    sourceCaptionFont.setLetterSpacing(QFont::AbsoluteSpacing, 1.4);
    m_playingFromCaption->setFont(sourceCaptionFont);
    m_playingFromCaption->setAlignment(Qt::AlignCenter);
    source->addWidget(m_playingFromCaption);
    m_playingFromName = new QLabel();
    m_playingFromName->setObjectName("NowPlayingSource");
    m_playingFromName->setAlignment(Qt::AlignCenter);
    m_playingFromName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    source->addWidget(m_playingFromName);
    topRow->addLayout(source, 1);

    auto* topRightLayout = new QHBoxLayout(topRight);
    topRightLayout->setContentsMargins(0, 0, 0, 0);
    topRightLayout->setSpacing(4);
    topRightLayout->addStretch();
    // For audiobooks (chapters: any file that has some).
    m_bookmarkButton = MakeIconButton(38, 18, tr("Add bookmark"));
    m_bookmarkButton->setAccessibleName(tr("Add bookmark"));
    m_bookmarkButton->hide();
    connect(m_bookmarkButton, &QPushButton::clicked, this, &PlayerWindow::addBookmark);
    topRightLayout->addWidget(m_bookmarkButton);
    m_chaptersButton = MakeIconButton(38, 18, tr("Chapters"));
    m_chaptersButton->setAccessibleName(tr("Chapters"));
    m_chaptersButton->hide();
    connect(m_chaptersButton, &QPushButton::clicked, this, [this]() {
        if (const Audiobook* book = playingBook())
        {
            openBookDialog(*book);
            return;
        }
        showChaptersMenu();
    });
    topRightLayout->addWidget(m_chaptersButton);
    m_bigPlayOnButton = MakeIconButton(38, 18, tr("Play on"));
    m_bigPlayOnButton->setAccessibleName(m_bigPlayOnButton->toolTip());
    m_bigPlayOnButton->setCheckable(true);
    m_bigPlayOnButton->hide();
    connect(m_bigPlayOnButton, &QPushButton::clicked, this, [this]() { showPlayOnMenu(m_bigPlayOnButton); });
    topRightLayout->addWidget(m_bigPlayOnButton);
    m_visualizerButton = MakeIconButton(38, 18, tr("Visualizer"));
    m_visualizerButton->setCheckable(true); // accent while it's on
    connect(m_visualizerButton, &QPushButton::clicked, this, [this](bool checked) { setVisualizerOn(checked); });
    topRightLayout->addWidget(m_visualizerButton);
    m_sleepButton = MakeIconButton(38, 18, tr("Sleep timer"));
    m_sleepButton->setCheckable(true); // accent while a timer is set
    connect(m_sleepButton, &QPushButton::clicked, this, [this]() {
        m_sleepButton->setChecked(m_sleepMinutes != 0); // the click toggled it; the menu decides
        openSleepTimerMenu();
    });
    topRightLayout->addWidget(m_sleepButton);
    m_fullscreenButton = MakeIconButton(38, 18, tr("Full screen (F11)"));
    connect(m_fullscreenButton, &QPushButton::clicked, this, &PlayerWindow::toggleFullScreen);
    topRightLayout->addWidget(m_fullscreenButton);
    topRow->addWidget(topRight);
    page->addLayout(topRow);
}

void PlayerWindow::showChaptersMenu()
{
    QMenu menu(this);
    for (int i = 0; i < m_chapters.size(); ++i)
    {
        const ChapterMark chapter = m_chapters[i];
        QAction* action = menu.addAction(QStringLiteral("%1   %2").arg(FormatDuration(static_cast<int>(chapter.startSeconds)), chapter.title),
                                         this, [this, chapter]() { seekTo(static_cast<float>(chapter.startSeconds)); });
        action->setCheckable(true);
        action->setChecked(i == m_currentChapter);
    }
    menu.exec(m_chaptersButton->mapToGlobal(QPoint(0, m_chaptersButton->height())));
}

// The cover (or visualizer), title, artist, heart and format line.
QWidget* PlayerWindow::buildNowPlayingSong()
{
    auto* player = new QWidget();
    player->setFixedWidth(kBigCoverSize);
    auto* playerColumn = new QVBoxLayout(player);
    playerColumn->setContentsMargins(0, 0, 0, 0);
    playerColumn->setSpacing(0);

    m_bigCoverArtLabel = new QLabel();
    m_bigCoverArtLabel->setFixedSize(kBigCoverSize, kBigCoverSize);
    m_bigCoverArtLabel->setScaledContents(true); // a kBigCoverSize pixmap, smaller in a low window
    m_bigCoverArtLabel->setStyleSheet("background: transparent;");
    // The visualizer takes the cover's place while it's on.
    m_visualizer = new VisualizerWidget(&m_engine.visualizer());
    m_visualizer->setFixedSize(kBigCoverSize, kBigCoverSize);
    m_coverStack = new QStackedWidget();
    m_coverStack->setFixedSize(kBigCoverSize, kBigCoverSize);
    m_coverStack->setStyleSheet("background: transparent;");
    m_coverStack->addWidget(m_bigCoverArtLabel); // 0
    m_coverStack->addWidget(m_visualizer);       // 1
    auto* coverShadow = new QGraphicsDropShadowEffect(m_coverStack);
    coverShadow->setBlurRadius(48);
    coverShadow->setOffset(0, 18);
    coverShadow->setColor(QColor(0, 0, 0, 140));
    m_coverStack->setGraphicsEffect(coverShadow);
    playerColumn->addWidget(m_coverStack);
    playerColumn->addSpacing(22);

    // Title (scrolling when it's too long) and artist, the heart beside them.
    auto* titleRow = new QHBoxLayout();
    titleRow->setSpacing(8);
    auto* titleColumn = new QVBoxLayout();
    titleColumn->setSpacing(2);

    m_bigTitleLabel = new QLabel(tr("No file loaded"));
    QFont titleFont = font();
    titleFont.setPixelSize(24);
    titleFont.setWeight(QFont::Medium);
    m_bigTitleLabel->setFont(titleFont);
    m_bigTitleLabel->setWordWrap(false); // too long: cut or scrolled, never wrapped
    m_bigTitleLabel->setStyleSheet("background: transparent; color: #f4ebe5;");
    m_bigTitleLabel->adjustSize(); // needs the real font first

    // A QLabel can't scroll text wider than its room; a QScrollArea can. The marquee timer moves it, not the user.
    m_bigTitleScrollArea = new QScrollArea();
    m_bigTitleScrollArea->setWidget(m_bigTitleLabel);
    m_bigTitleScrollArea->setWidgetResizable(false);
    m_bigTitleScrollArea->setFrameShape(QFrame::NoFrame);
    m_bigTitleScrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_bigTitleScrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_bigTitleScrollArea->setFixedHeight(m_bigTitleLabel->sizeHint().height());
    m_bigTitleScrollArea->setStyleSheet("background: transparent; border: none;");
    // A QScrollArea's stylesheet doesn't reach its viewport, which has an opaque background of its own.
    m_bigTitleScrollArea->viewport()->setStyleSheet("background: transparent;");
    m_bigTitleScrollArea->viewport()->setAutoFillBackground(false);
    // Ignored: a long title doesn't count toward the page's minimum width.
    m_bigTitleScrollArea->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    titleColumn->addWidget(m_bigTitleScrollArea);
    setupTitleMarquee();

    // The height is reserved: m_stack takes the largest minimum of its pages, so a label filling up
    // would grow the window while the library shows.
    m_bigSubtitleLabel = new ElidedLabel();
    QFont subtitleFont = font();
    subtitleFont.setPixelSize(14);
    m_bigSubtitleLabel->setFont(subtitleFont);
    m_bigSubtitleLabel->setStyleSheet("background: transparent; color: rgba(244,235,229,190);");
    m_bigSubtitleLabel->setMinimumHeight(m_bigSubtitleLabel->fontMetrics().height());
    m_bigSubtitleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    titleColumn->addWidget(m_bigSubtitleLabel);
    titleRow->addLayout(titleColumn, 1);

    m_loveButton = MakeIconButton(36, 22, tr("Love"));
    m_loveButton->setAccessibleName(tr("Love"));
    m_loveButton->setEnabled(false);
    connect(m_loveButton, &QPushButton::clicked, this, &PlayerWindow::toggleLoved);
    titleRow->addWidget(m_loveButton, 0, Qt::AlignVCenter);
    playerColumn->addLayout(titleRow);

    // FLAC · 44.1 kHz · 16-bit · Electronic · 112 BPM · A minor
    m_bigFormatLabel = new ElidedLabel();
    m_bigFormatLabel->setStyleSheet("background: transparent; color: rgba(244,235,229,150); font-size: 11px;");
    m_bigFormatLabel->setMinimumHeight(m_bigFormatLabel->fontMetrics().height());
    m_bigFormatLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    playerColumn->addSpacing(8);
    playerColumn->addWidget(m_bigFormatLabel);
    return player;
}

// Paused with the cut title (phase 0), scrolling to its end (1), paused there (2), then again from the start.
void PlayerWindow::setupTitleMarquee()
{
    m_titleMarqueeTimer = new QTimer(this);
    connect(m_titleMarqueeTimer, &QTimer::timeout, this, [this]() {
        if (!m_titleMarqueeNeeded)
        {
            return;
        }

        QScrollBar* bar = m_bigTitleScrollArea->horizontalScrollBar();

        if (m_titleMarqueePhase != 1) // paused, either at the start or the end
        {
            if (--m_titleMarqueeTicksRemaining > 0)
            {
                return;
            }

            if (m_titleMarqueePhase == 0)
            {
                // The uncut text, so there's something to scroll to.
                m_bigTitleLabel->setText(m_titleMarqueeFullText);
                m_bigTitleLabel->adjustSize();
                m_titleMarqueePhase = 1;
            }
            else
            {
                bar->setValue(0);
                applyElidedTitleText();
                m_titleMarqueePhase = 0;
                m_titleMarqueeTicksRemaining = 30; // 1.5 s at 50 ms a tick
            }
            return;
        }

        int next = bar->value() + 1;
        if (next >= bar->maximum())
        {
            bar->setValue(bar->maximum());
            m_titleMarqueePhase = 2;
            m_titleMarqueeTicksRemaining = 24; // 1.2 s
        }
        else
        {
            bar->setValue(next);
        }
    });
    m_titleMarqueeTimer->start(50);
}

// Progress, then volume | transport | A-B and Up Next.
void PlayerWindow::addNowPlayingDock(QVBoxLayout* page)
{
    auto* dock = new QVBoxLayout();
    m_nowPlayingDock = dock;
    dock->setContentsMargins(80, 14, 80, 22);
    dock->setSpacing(12);
    addNowPlayingSeekBar(dock);

    auto* controls = new QHBoxLayout();
    controls->setSpacing(0);
    controls->addWidget(buildNowPlayingVolume(), 1);

    auto* transportRow = new QHBoxLayout();
    transportRow->setSpacing(26);
    m_nowPlayingTransport = transportRow;
    m_bigShuffleButton = MakeIconButton(40, 20, tr("Shuffle: Off"));
    m_bigShuffleButton->setCheckable(true);
    m_bigPrevButton = MakeIconButton(44, 26, tr("Previous"));
    m_bigPlayButton = MakeIconButton(60, 24, tr("Play"));
    m_bigPlayButton->setObjectName("BigPlayButton");
    m_bigNextButton = MakeIconButton(44, 26, tr("Next"));
    m_bigRepeatButton = MakeIconButton(40, 20, tr("Repeat: Off"));
    m_bigRepeatButton->setCheckable(true);
    for (QPushButton* button : {m_bigShuffleButton, m_bigPrevButton, m_bigPlayButton, m_bigNextButton, m_bigRepeatButton})
    {
        button->setAccessibleName(button->toolTip());
        transportRow->addWidget(button);
    }
    controls->addLayout(transportRow);

    auto* dockRight = new QWidget();
    auto* dockRightLayout = new QHBoxLayout(dockRight);
    dockRightLayout->setContentsMargins(0, 0, 0, 0);
    dockRightLayout->setSpacing(12);
    dockRightLayout->addStretch(1);
    m_abButton = new QPushButton(QStringLiteral("A–B"));
    m_abButton->setObjectName("PillToggle");
    m_abButton->setCheckable(true); // the accent fill while it loops
    m_abButton->setFocusPolicy(Qt::NoFocus);
    m_abButton->setCursor(Qt::PointingHandCursor);
    connect(m_abButton, &QPushButton::clicked, this, &PlayerWindow::cycleAbRepeat);
    dockRightLayout->addWidget(m_abButton);
    dockRightLayout->addWidget(buildUpNextCard(), 1000); // 250 wide wherever there's room
    controls->addWidget(dockRight, 1);
    dock->addLayout(controls);
    page->addLayout(dock);

    connect(m_bigShuffleButton, &QPushButton::clicked, this, &PlayerWindow::cycleShuffleMode);
    connect(m_bigPrevButton, &QPushButton::clicked, this, &PlayerWindow::previous);
    connect(m_bigPlayButton, &QPushButton::clicked, this, &PlayerWindow::togglePlayPause);
    connect(m_bigNextButton, &QPushButton::clicked, this, [this]() { next(false); });
    connect(m_bigRepeatButton, &QPushButton::clicked, this, &PlayerWindow::cycleRepeatMode);

    connect(m_bigVolumeSlider, &QSlider::valueChanged, this, [this](int value) {
        m_volumeSlider->setValue(value); // its own connection calls applyVolume()
    });
    connect(m_volumeSlider, &QSlider::valueChanged, this, [this](int value) {
        m_bigVolumeSlider->blockSignals(true); // not back into the lambda above
        m_bigVolumeSlider->setValue(value);
        m_bigVolumeSlider->blockSignals(false);
    });
}

void PlayerWindow::addNowPlayingSeekBar(QVBoxLayout* dock)
{
    auto* seekRow = new QHBoxLayout();
    seekRow->setSpacing(12);
    QFont timeFont = font();
    timeFont.setFeature(QFont::Tag("tnum"), 1);
    m_bigTimeLabel = new QLabel("0:00");
    m_bigTimeLabel->setObjectName("NowPlayingTime");
    m_bigTimeLabel->setFont(timeFont);
    m_bigTimeLabel->setFixedWidth(40);
    seekRow->addWidget(m_bigTimeLabel);
    m_bigSeekSlider = new ClickSeekSlider(Qt::Horizontal);
    m_bigSeekSlider->setRange(0, 0);
    m_bigSeekSlider->setAccessibleName(tr("Seek"));
    connect(m_bigSeekSlider, &QSlider::sliderPressed, this, [this]() { m_seeking = true; });
    connect(m_bigSeekSlider, &QSlider::sliderReleased, this, [this]() {
        m_seekSlider->setValue(m_bigSeekSlider->value());
        seekToSliderValue();
    });
    seekRow->addWidget(m_bigSeekSlider, 1);
    m_bigDurationLabel = new QLabel("0:00");
    m_bigDurationLabel->setObjectName("NowPlayingTime");
    m_bigDurationLabel->setFont(timeFont);
    m_bigDurationLabel->setFixedWidth(40);
    m_bigDurationLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    seekRow->addWidget(m_bigDurationLabel);
    dock->addLayout(seekRow);
}

QWidget* PlayerWindow::buildNowPlayingVolume()
{
    auto* dockLeft = new QWidget();
    auto* dockLeftLayout = new QHBoxLayout(dockLeft);
    dockLeftLayout->setContentsMargins(0, 0, 0, 0);
    dockLeftLayout->setSpacing(6);
    m_bigVolumeButton = MakeIconButton(32, 18, tr("Mute (Ctrl+M)"));
    m_bigVolumeButton->setAccessibleName(tr("Mute"));
    connect(m_bigVolumeButton, &QPushButton::clicked, this, &PlayerWindow::toggleMute);
    dockLeftLayout->addWidget(m_bigVolumeButton);
    // Mirrors m_volumeSlider, which stays the one applyVolume() reads.
    m_bigVolumeSlider = new ClickSeekSlider(Qt::Horizontal);
    m_bigVolumeSlider->setRange(0, 200);
    m_bigVolumeSlider->setValue(m_volumeSlider->value());
    m_bigVolumeSlider->setFixedWidth(120);
    m_bigVolumeSlider->setFocusPolicy(Qt::NoFocus);
    m_bigVolumeSlider->setAccessibleName(tr("Volume"));
    dockLeftLayout->addWidget(m_bigVolumeSlider);
    dockLeftLayout->addSpacing(8);
    m_bigReplayGainButton = new QPushButton(tr("ReplayGain"));
    m_bigReplayGainButton->setObjectName("PillToggle");
    m_bigReplayGainButton->setCheckable(true);
    m_bigReplayGainButton->setChecked(m_replayGainEnabled);
    m_bigReplayGainButton->setFocusPolicy(Qt::NoFocus);
    m_bigReplayGainButton->setCursor(Qt::PointingHandCursor);
    m_bigReplayGainButton->setToolTip(m_replayGainButton->toolTip());
    connect(m_bigReplayGainButton, &QPushButton::clicked, this, &PlayerWindow::toggleReplayGain);
    dockLeftLayout->addWidget(m_bigReplayGainButton);
    dockLeftLayout->addStretch();
    return dockLeft;
}

QWidget* PlayerWindow::buildUpNextCard()
{
    m_upNextCard = new ClickableWidget();
    m_upNextCard->setObjectName("UpNextCard");
    m_upNextCard->setAttribute(Qt::WA_StyledBackground);
    m_upNextCard->setMaximumWidth(250);
    m_upNextCard->setCursor(Qt::PointingHandCursor);
    m_upNextCard->setToolTip(tr("Up Next"));
    m_upNextCard->setAccessibleName(tr("Up Next"));
    auto* cardLayout = new QHBoxLayout(m_upNextCard);
    cardLayout->setContentsMargins(6, 6, 12, 6);
    cardLayout->setSpacing(10);
    m_upNextCover = new QLabel();
    m_upNextCover->setFixedSize(32, 32);
    m_upNextCover->setStyleSheet("background: transparent;");
    cardLayout->addWidget(m_upNextCover);
    auto* cardText = new QVBoxLayout();
    cardText->setSpacing(0);
    auto* upNextCaption = new QLabel(tr("UP NEXT"));
    QFont upNextCaptionFont = upNextCaption->font();
    upNextCaptionFont.setPixelSize(10);
    upNextCaptionFont.setLetterSpacing(QFont::AbsoluteSpacing, 1);
    upNextCaption->setFont(upNextCaptionFont);
    upNextCaption->setStyleSheet("background: transparent; color: rgba(244,235,229,150);");
    cardText->addWidget(upNextCaption);
    m_upNextText = new QLabel();
    m_upNextText->setTextFormat(Qt::PlainText);
    QFont upNextFont = font();
    upNextFont.setPixelSize(12);
    m_upNextText->setFont(upNextFont);
    m_upNextText->setStyleSheet("background: transparent; color: #f4ebe5;");
    m_upNextText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_upNextText->installEventFilter(this);
    cardText->addWidget(m_upNextText);
    cardLayout->addLayout(cardText, 1);
    m_upNextIcon = new QLabel();
    m_upNextIcon->setFixedSize(16, 16);
    m_upNextIcon->setStyleSheet("background: transparent;");
    cardLayout->addWidget(m_upNextIcon);
    connect(m_upNextCard, &ClickableWidget::clicked, this, [this]() {
        m_stack->setCurrentIndex(LibraryScreen); // the queue lives on the library page
        setUpNextVisible(true);
    });
    connect(m_covers, &CoverCache::loaded, this, &PlayerWindow::updateUpNextCard);
    return m_upNextCard;
}

void PlayerWindow::toggleFullScreen()
{
    if (isFullScreen())
    {
        showNormal();
    }
    else
    {
        showFullScreen();
    }
}

void PlayerWindow::showNowPlayingMenu(const QPoint& globalPos)
{
    if (m_queue.isEmpty() || !m_engine.isLoaded() || syncShowsOther())
    {
        return;
    }
    const TrackInfo track = m_queue.currentTrack();
    const QString path = track.path;

    QMenu menu(this);
    const bool loved = m_songData->isLoved(path);
    menu.addAction(MenuIcon(loved ? theme::Icon::HeartFilled : theme::Icon::Heart, m_darkMode),
                   loved ? tr("Remove from Loved") : tr("Love"), this, &PlayerWindow::toggleLoved);
    addToPlaylistMenu(menu, {track});
    menu.addSeparator();
    menu.addAction(tr("Edit Tags..."), this, [this, path]() { openManualTagDialog(path); });
    menu.addAction(tr("Change Cover..."), this, [this, path]() { openChangeCoverDialog(path); });
    menu.addAction(tr("Edit This Song..."), this, [this, path]() { openSongEditor(path); })->setEnabled(!IsStreamUrl(path));
    menu.addAction(tr("Show in Folder"), this, [path]() { ShowInFileManager(path); });
    menu.addSeparator();
    QAction* visualizer = menu.addAction(MenuIcon(theme::Icon::Visualizer, m_darkMode), tr("Visualizer"));
    visualizer->setCheckable(true);
    visualizer->setChecked(m_visualizerOn);
    connect(visualizer, &QAction::toggled, this, [this](bool on) { setVisualizerOn(on); });
    if (!m_syncedLyrics.isEmpty())
    {
        QMenu* timing = menu.addMenu(tr("Lyrics timing"));
        timing->addAction(tr("Show 0.5 s Earlier"), this, [this]() { setLyricsOffset(m_lyricsOffsetMs - 500); });
        timing->addAction(tr("Show 0.5 s Later"), this, [this]() { setLyricsOffset(m_lyricsOffsetMs + 500); });
        QAction* reset = timing->addAction(tr("Reset Timing"), this, [this]() { setLyricsOffset(0); });
        reset->setEnabled(m_lyricsOffsetMs != 0);
    }
    menu.exec(globalPos);
}

void PlayerWindow::updateNowPlayingUi(const TrackInfo& info)
{
    m_lyricsOffsetMs = m_songData->statsFor(info.path).lyricsOffsetMs;
    m_miniTitleFullText = info.title;
    applyElidedMiniTitle();
    // "Artist · Album" goes under both titles; the format line is on Now Playing and in the bar's tooltip.
    QStringList subtitleParts;
    if (!info.artist.isEmpty())
    {
        subtitleParts << info.artist;
    }
    if (!info.album.isEmpty())
    {
        subtitleParts << info.album;
    }
    const QString subtitle = subtitleParts.join(QStringLiteral(" · "));
    m_formatLabel->setText(subtitle.isEmpty() ? FormatAudioInfo(info) : subtitle);
    m_formatLabel->setToolTip(FormatAudioInfo(info));

    resetTitleMarquee(info.title);
    m_bigSubtitleLabel->setText(subtitle);
    // FLAC · 44.1 kHz · Stereo · Electronic · 112 BPM · A minor
    QStringList format;
    const QString audio = FormatAudioInfo(info);
    if (!audio.isEmpty())
    {
        format << audio.split(QStringLiteral("  •  "));
    }
    if (const QString genre = m_songData->shownGenre(info); !genre.isEmpty())
    {
        format << genre;
    }
    if (const SongAnalysis* analysis = m_songData->analysisFor(info))
    {
        if (analysis->hasBpm())
        {
            format << tr("%1 BPM").arg(qRound(analysis->bpm));
        }
        if (analysis->keyIndex >= 0)
        {
            static const char* const kPitchNames[] = {"C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"};
            format << QString::fromUtf8(kPitchNames[analysis->keyIndex % 12]) + ' '
                          + (analysis->keyIndex >= 12 ? tr("minor") : tr("major"));
        }
    }
    m_bigFormatLabel->setText(format.join(QStringLiteral(" · ")));

    // Library TrackInfos don't carry cover art (memory), so it's read for this one track.
    const QByteArray coverArt = info.coverArt.isEmpty() && !IsStreamUrl(info.path) ? ReadCoverArt(info.path) : info.coverArt;
    if (!coverArt.isEmpty())
    {
        QPixmap miniCover = theme::roundedPixmap(ScaledCoverArt(coverArt, m_coverArtLabel->size()), 6);
        QPixmap bigCover = theme::roundedPixmap(ScaledCoverArt(coverArt, QSize(kBigCoverSize, kBigCoverSize)), 14);
        if (!miniCover.isNull() && !bigCover.isNull())
        {
            m_coverArtLabel->setPixmap(miniCover);
            m_bigCoverArtLabel->setPixmap(bigCover);
            m_coverPlaceholderShown = false;
        }
        else
        {
            showCoverPlaceholders();
        }
    }
    else
    {
        showCoverPlaceholders();
    }

    updateVisualizerForTrack(info, coverArt);

    updateAmbientBackground(coverArt, info.title);
    if (m_windowsMedia) // (the song restored at start comes before it exists: setupWindowsIntegration() sends it)
    {
        m_windowsMedia->setTrack(info.title.isEmpty() ? QFileInfo(info.path).completeBaseName() : info.title,
                                 info.artist, info.album, coverArt);
    }
    if (m_tray)
    {
        m_tray->setToolTip(info.artist.isEmpty() ? info.title : info.title + QStringLiteral(" — ") + info.artist);
    }
    if (info.path != m_lastNotifiedPath) // a tag edit re-shows the same song: no second notification
    {
        m_lastNotifiedPath = info.path;
        notifySongStarted(info, coverArt);
    }

    m_chapters = IsFfmpegAudioFile(info.path) || IsInAudiobooks(info.path) ? ReadChapters(info.path) : QVector<ChapterMark>();
    m_currentChapter = -1;
    updateBookUi();
    if (IsStreamUrl(info.path))
    {
        setLyricsPlaceholder(tr("Live radio has no lyrics."));
    }
    else if (!IsInAudiobooks(info.path)) // (updateBookUi says what a book is instead)
    {
        fetchLyricsFor(info);
    }
    updateWallpaperForTrack(info);

    // Uses the real cursor: after a crossfade the new track is already some seconds in.
    updateDiscordPresence();
    refreshUpNext();
    updateLoveButton();
    updatePlayingFrom();
    updatePlayingMarks();
    if (IsStreamUrl(info.path))
    {
        m_bigFormatLabel->setText(tr("Live") + QStringLiteral(" · ") + m_currentStation.details());
        showStreamTitle();
    }
    if (isPodcast(info.path))
    {
        refreshPodcasts(); // the episode that's playing, in bold; the last one's time left
    }
    syncShowOther();
}

void PlayerWindow::updatePlayingFrom()
{
    if (!m_playingFromCaption || syncPlayingFrom())
    {
        return;
    }
    // The queue's context is only a name; what kind of name it is shows from the playing song.
    QString caption = tr("PLAYING FROM");
    if (!m_queue.isEmpty() && IsStreamUrl(m_queue.currentTrack().path))
    {
        caption = tr("LIVE RADIO");
    }
    else if (m_currentChapter >= 0 && m_currentChapter < m_chapters.size())
    {
        // An audiobook: where in it we are.
        QString where = tr("CHAPTER %1 OF %2").arg(m_currentChapter + 1).arg(m_chapters.size());
        if (const Audiobook* book = playingBook(); book && book->parts.size() > 1)
        {
            where = tr("PART %1 OF %2").arg(book->partIndex(m_queue.currentTrack().path) + 1).arg(book->parts.size())
                + QStringLiteral(" · ") + where;
        }
        m_playingFromCaption->setText(where);
        m_playingFromName->setText(m_chapters[m_currentChapter].title);
        m_playingFromName->setVisible(true);
        return;
    }
    else if (const Audiobook* book = playingBook())
    {
        m_playingFromCaption->setText(book->parts.size() == 1 ? tr("AUDIOBOOK")
            : tr("PART %1 OF %2").arg(book->partIndex(m_queue.currentTrack().path) + 1).arg(book->parts.size()));
        m_playingFromName->setText(book->title);
        m_playingFromName->setVisible(true);
        return;
    }
    else if (m_queueContext.isEmpty())
    {
        caption = tr("NOW PLAYING");
    }
    else if (!m_queue.isEmpty())
    {
        const TrackInfo& track = m_queue.currentTrack();
        if (m_queueContext == track.album)
        {
            caption = tr("PLAYING FROM ALBUM");
        }
        else if (m_queueContext == track.artist)
        {
            caption = tr("PLAYING FROM ARTIST");
        }
        else
        {
            for (const PlaylistData& playlist : m_library.playlists())
            {
                if (playlist.name == m_queueContext)
                {
                    caption = tr("PLAYING FROM PLAYLIST");
                    break;
                }
            }
        }
    }
    m_playingFromCaption->setText(caption);
    m_playingFromName->setText(m_queueContext);
    m_playingFromName->setVisible(!m_queueContext.isEmpty());
}

void PlayerWindow::updateUpNextCard()
{
    if (!m_upNextCard)
    {
        return;
    }
    // What plays after this one: Playing Next first, then the list.
    std::optional<TrackInfo> next;
    QString text = tr("Nothing queued");
    if (!m_queue.manualQueue().isEmpty())
    {
        next = m_queue.manualQueue().first().track;
    }
    else if (!m_queue.isEmpty())
    {
        if (std::optional<QVector<int>> upcoming = m_queue.upcoming(1))
        {
            if (!upcoming->isEmpty())
            {
                next = m_queue.items()[upcoming->first()];
            }
        }
        else
        {
            text = tr("Shuffling"); // a random pick: not known until it plays
        }
    }
    if (next)
    {
        const QString title = next->title.isEmpty() ? QFileInfo(next->path).completeBaseName() : next->title;
        text = next->artist.isEmpty() ? title : title + QStringLiteral(" · ") + next->artist;
        m_upNextCover->setPixmap(m_covers->cover(next->path, 32, 4, title));
    }
    else
    {
        m_upNextCover->setPixmap(m_covers->cover(QString(), 32, 4, QString(), theme::Icon::Queue));
    }
    m_upNextText->setToolTip(theme::plainToolTip(text));
    const int width = m_upNextCard->width() - 6 - 32 - 10 - 10 - 16 - 12;
    m_upNextText->setText(m_upNextText->fontMetrics().elidedText(text, Qt::ElideRight, qMax(40, width)));
}

void PlayerWindow::updateAmbientBackground(const QByteArray& coverArt, const QString& seed)
{
    // The cover shrunk to a few pixels and scaled back up is a smooth blur of
    // its colours; darkened so light text always reads on it.
    QImage source;
    if (coverArt.isEmpty() || !source.loadFromData(coverArt))
    {
        source = theme::generatedArt(seed, 32, 0).toImage();
    }
    const QImage tiny = source.scaled(12, 8, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QImage blurred = tiny.scaled(192, 108, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                         .scaled(960, 540, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                         .convertToFormat(QImage::Format_RGB32);
    QPainter p(&blurred);
    p.fillRect(blurred.rect(), QColor(0, 0, 0, 120));
    QLinearGradient shade(0, 0, 0, blurred.height());
    shade.setColorAt(0.0, QColor(0, 0, 0, 40));
    shade.setColorAt(1.0, QColor(0, 0, 0, 150));
    p.fillRect(blurred.rect(), shade);
    p.end();
    m_ambientBackground->setPixmap(QPixmap::fromImage(blurred));
}

void PlayerWindow::showCoverPlaceholders()
{
    // Generated art, its colour from the title: every song without a cover looks a little different.
    const QString seed = m_queue.isEmpty() ? QString() : m_queue.currentTrack().title;
    m_coverArtLabel->setAlignment(Qt::AlignCenter);
    m_bigCoverArtLabel->setAlignment(Qt::AlignCenter);
    const bool radio = !m_queue.isEmpty() && IsStreamUrl(m_queue.currentTrack().path);
    const theme::Icon mark = radio ? theme::Icon::Radio : theme::Icon::Track;
    m_coverArtLabel->setPixmap(theme::generatedArt(seed, m_coverArtLabel->width(), 6, mark));
    m_bigCoverArtLabel->setPixmap(theme::generatedArt(seed, kBigCoverSize, 14, mark));
    m_coverPlaceholderShown = true;
}

void PlayerWindow::resetTitleMarquee(const QString& title)
{
    m_titleMarqueeFullText = title;
    m_titleMarqueePhase = 0;
    m_titleMarqueeTicksRemaining = 30; // 1.5 s before it scrolls
    m_bigTitleScrollArea->horizontalScrollBar()->setValue(0);

    int availableWidth = m_bigTitleScrollArea->viewport()->width();
    if (availableWidth <= 0)
    {
        availableWidth = m_bigTitleScrollArea->width(); // the page hasn't been shown yet
    }

    QFontMetrics metrics(m_bigTitleLabel->font());
    m_titleMarqueeNeeded = metrics.horizontalAdvance(title) > availableWidth;

    if (m_titleMarqueeNeeded)
    {
        applyElidedTitleText();
    }
    else
    {
        m_bigTitleLabel->setText(title);
        m_bigTitleLabel->adjustSize();
    }
}

void PlayerWindow::applyElidedTitleText()
{
    int availableWidth = m_bigTitleScrollArea->viewport()->width();
    QFontMetrics metrics(m_bigTitleLabel->font());
    m_bigTitleLabel->setText(metrics.elidedText(m_titleMarqueeFullText, Qt::ElideRight, availableWidth));
    m_bigTitleLabel->adjustSize();
}

} // namespace dusktune
