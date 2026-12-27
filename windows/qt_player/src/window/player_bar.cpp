#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/widgets/click_seek_slider.hpp"
#include "dusktune/widgets/clickable_widget.hpp"
#include "dusktune/widgets/visualizer_widget.hpp"

#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace dusktune {

namespace {

constexpr int kLowCoverSize = 300; // Now Playing's cover in a low window
constexpr int kBarSideWidth = 300; // the player bar's left and right blocks

} // namespace

QWidget* PlayerWindow::buildPlayerBar()
{
    auto* bar = new QFrame();
    bar->setObjectName("PlayerBar");
    bar->setFixedHeight(76);
    auto* outerLayout = new QHBoxLayout(bar);
    outerLayout->setContentsMargins(20, 0, 20, 0);
    outerLayout->setSpacing(20);

    // Both sides have the same width, which centers the transport. fitBarsToWindow() narrows them.
    outerLayout->addWidget(buildBarSong());
    addBarTransport(outerLayout);
    outerLayout->addWidget(buildBarTools());

    for (QPushButton* button : {m_shuffleButton, m_prevButton, m_playButton, m_nextButton, m_repeatButton,
                                m_queueButton, m_volumeButton, m_openNowPlayingButton, m_miniLoveButton})
    {
        button->setAccessibleName(button->toolTip());
    }

    setControlsEnabled(false);

    connect(m_playButton, &QPushButton::clicked, this, &PlayerWindow::togglePlayPause);
    connect(m_prevButton, &QPushButton::clicked, this, &PlayerWindow::previous);
    connect(m_nextButton, &QPushButton::clicked, this, [this]() { next(false); });
    connect(m_shuffleButton, &QPushButton::clicked, this, &PlayerWindow::cycleShuffleMode);
    connect(m_repeatButton, &QPushButton::clicked, this, &PlayerWindow::cycleRepeatMode);
    connect(m_replayGainButton, &QPushButton::clicked, this, &PlayerWindow::toggleReplayGain);

    connect(m_seekSlider, &QSlider::sliderPressed, this, [this]() { m_seeking = true; });
    connect(m_seekSlider, &QSlider::sliderReleased, this, &PlayerWindow::seekToSliderValue);

    connect(m_volumeSlider, &QSlider::valueChanged, this, &PlayerWindow::applyVolume);
    connect(m_volumeSlider, &QSlider::valueChanged, this, &PlayerWindow::updateVolumeIcons);

    return bar;
}

// Cover, title over "Artist · Album" (a click opens Now Playing), the heart.
QWidget* PlayerWindow::buildBarSong()
{
    auto* left = new QWidget();
    left->setFixedWidth(kBarSideWidth);
    m_barLeft = left;
    auto* leftLayout = new QHBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(12);
    auto* clickableInfo = new ClickableWidget();
    clickableInfo->setCursor(Qt::PointingHandCursor);
    clickableInfo->setToolTip(tr("Open Now Playing"));
    connect(clickableInfo, &ClickableWidget::clicked, this, [this]() { m_stack->setCurrentIndex(NowPlayingScreen); });
    auto* infoLayout = new QHBoxLayout(clickableInfo);
    infoLayout->setContentsMargins(0, 0, 0, 0);
    infoLayout->setSpacing(12);

    m_coverArtLabel = new QLabel();
    m_coverArtLabel->setObjectName("CoverArt");
    m_coverArtLabel->setFixedSize(48, 48);
    m_coverArtLabel->setScaledContents(false); // already cropped to size (see ScaledCoverArt)
    infoLayout->addWidget(m_coverArtLabel);

    auto* infoTextLayout = new QVBoxLayout();
    infoTextLayout->setSpacing(1);
    infoTextLayout->addStretch();
    m_titleLabel = new QLabel(tr("No file loaded"));
    m_titleLabel->setObjectName("MiniTitle");
    m_titleLabel->setMinimumWidth(0);
    m_titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // a long title doesn't widen the bar
    infoTextLayout->addWidget(m_titleLabel);
    m_formatLabel = new ElidedLabel(tr("Pick a song to start"));
    m_formatLabel->setObjectName("MiniSubtitle");
    m_formatLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_formatLabel->setMinimumHeight(m_formatLabel->fontMetrics().height());
    infoTextLayout->addWidget(m_formatLabel);
    m_playingOnLabel = new QLabel();
    m_playingOnLabel->setObjectName("MiniPlayingOn");
    m_playingOnLabel->setTextFormat(Qt::PlainText);
    m_playingOnLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_playingOnLabel->hide();
    infoTextLayout->addWidget(m_playingOnLabel);
    infoTextLayout->addStretch();
    infoLayout->addLayout(infoTextLayout, 1);
    leftLayout->addWidget(clickableInfo, 1);

    m_miniLoveButton = MakeIconButton(28, 16, tr("Love"));
    m_miniLoveButton->setEnabled(false);
    connect(m_miniLoveButton, &QPushButton::clicked, this, &PlayerWindow::toggleLoved);
    leftLayout->addWidget(m_miniLoveButton);
    return left;
}

// Transport buttons over the seek bar.
void PlayerWindow::addBarTransport(QHBoxLayout* bar)
{
    auto* layout = new QVBoxLayout();
    layout->setSpacing(6);
    layout->addStretch();
    bar->addLayout(layout, 1); // the middle takes the rest

    auto* transportRow = new QHBoxLayout();
    transportRow->setSpacing(16);
    m_shuffleButton = MakeIconButton(28, 16, tr("Shuffle: Off"));
    m_shuffleButton->setCheckable(true);
    m_prevButton = MakeIconButton(30, 18, tr("Previous"));
    m_playButton = MakeIconButton(36, 16, tr("Play"));
    m_playButton->setObjectName("PlayButton");
    m_nextButton = MakeIconButton(30, 18, tr("Next"));
    m_repeatButton = MakeIconButton(28, 16, tr("Repeat: Off"));
    m_repeatButton->setCheckable(true);
    transportRow->addStretch();
    for (QPushButton* button : {m_shuffleButton, m_prevButton, m_playButton, m_nextButton, m_repeatButton})
    {
        transportRow->addWidget(button);
    }
    transportRow->addStretch();
    layout->addLayout(transportRow);

    auto* seek = new QWidget();
    seek->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* seekRow = new QHBoxLayout(seek);
    seekRow->setContentsMargins(0, 0, 0, 0);
    seekRow->setSpacing(10);
    QFont timeFont = font();
    timeFont.setFeature(QFont::Tag("tnum"), 1); // digits all one width: the times don't jitter
    m_timeLabel = new QLabel("0:00");
    m_timeLabel->setObjectName("TimeLabel");
    m_timeLabel->setFont(timeFont);
    m_timeLabel->setFixedWidth(36);
    m_timeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    seekRow->addWidget(m_timeLabel);
    m_seekSlider = new ClickSeekSlider(Qt::Horizontal);
    m_seekSlider->setRange(0, 0);
    m_seekSlider->setAccessibleName(tr("Seek"));
    seekRow->addWidget(m_seekSlider, 1);
    m_durationLabel = new QLabel("0:00");
    m_durationLabel->setObjectName("TimeLabel");
    m_durationLabel->setFont(timeFont);
    m_durationLabel->setFixedWidth(36);
    seekRow->addWidget(m_durationLabel);
    layout->addWidget(seek); // no alignment: it takes the whole middle, however wide the window is
    layout->addStretch();
}

// ReplayGain, Up Next, volume, Now Playing.
QWidget* PlayerWindow::buildBarTools()
{
    auto* right = new QWidget();
    right->setFixedWidth(kBarSideWidth);
    m_barRight = right;
    auto* rightLayout = new QHBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(10);
    rightLayout->addStretch();

    m_replayGainButton = new QPushButton(tr("ReplayGain"));
    m_replayGainButton->setObjectName("PillToggle");
    m_replayGainButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed); // never squeezed
    m_replayGainButton->setCheckable(true);
    m_replayGainButton->setChecked(true);
    m_replayGainButton->setFocusPolicy(Qt::NoFocus);
    m_replayGainButton->setCursor(Qt::PointingHandCursor);
    m_replayGainButton->setToolTip(tr("Normalize loudness using each track's ReplayGain tag"));
    rightLayout->addWidget(m_replayGainButton);

    m_queueButton = MakeIconButton(28, 17, tr("Up Next"));
    m_queueButton->setCheckable(true); // accent while the panel is open
    connect(m_queueButton, &QPushButton::clicked, this, [this](bool checked) { setUpNextVisible(checked); });
    rightLayout->addWidget(m_queueButton);

    m_playOnButton = MakeIconButton(28, 17, tr("Play on"));
    m_playOnButton->setAccessibleName(m_playOnButton->toolTip());
    m_playOnButton->setCheckable(true); // accent while the phone plays
    m_playOnButton->hide();
    connect(m_playOnButton, &QPushButton::clicked, this, [this]() { showPlayOnMenu(m_playOnButton); });
    rightLayout->addWidget(m_playOnButton);

    m_volumeButton = MakeIconButton(28, 17, tr("Mute (Ctrl+M)"));
    connect(m_volumeButton, &QPushButton::clicked, this, &PlayerWindow::toggleMute);
    rightLayout->addWidget(m_volumeButton);

    // Above 100 is a boost: a gain over 1.0.
    m_volumeSlider = new ClickSeekSlider(Qt::Horizontal);
    m_volumeSlider->setRange(0, 200);
    m_volumeSlider->setValue(100);
    m_volumeSlider->setFixedWidth(76);
    m_volumeSlider->setFocusPolicy(Qt::NoFocus);
    m_volumeSlider->setToolTip(tr("Volume (Ctrl+Up / Ctrl+Down)"));
    m_volumeSlider->setAccessibleName(tr("Volume"));
    rightLayout->addWidget(m_volumeSlider);

    m_openNowPlayingButton = MakeIconButton(28, 16, tr("Open Now Playing"));
    connect(m_openNowPlayingButton, &QPushButton::clicked, this, [this]() { m_stack->setCurrentIndex(NowPlayingScreen); });
    rightLayout->addWidget(m_openNowPlayingButton);
    return right;
}

// A small window gets less spacing and narrower sides, so the seek bar stays usable
// and opening Now Playing never makes the window bigger.
void PlayerWindow::fitBarsToWindow()
{
    const bool narrow = width() < 1100;
    const bool low = height() < 640;
    const bool playOn = !m_playOnButton->isHidden();
    if (narrow == m_barsNarrow && low == m_barsLow && playOn == m_barsPlayOn)
    {
        return;
    }
    m_barsPlayOn = playOn;
    m_barsNarrow = narrow;
    m_barsLow = low;

    m_barRight->layout()->setSpacing(narrow ? 4 : 10);
    // Both sides the same width, which is what centers the transport.
    const int side = narrow || playOn ? qMax(narrow ? 240 : kBarSideWidth, m_barRight->layout()->minimumSize().width()) : kBarSideWidth;
    m_barLeft->setFixedWidth(side);
    m_barRight->setFixedWidth(side);

    const int margin = narrow ? 28 : 80; // 28 lines up with the top row's buttons
    m_nowPlayingMain->setContentsMargins(margin, 0, margin, 0);
    m_nowPlayingMain->setSpacing(narrow ? 48 : 72);
    m_nowPlayingDock->setContentsMargins(margin, low ? 6 : 14, margin, low ? 10 : 22);
    m_nowPlayingDock->setSpacing(low ? 6 : 12);
    m_nowPlayingTransport->setSpacing(narrow ? 16 : 26);
    m_bigVolumeSlider->setFixedWidth(narrow ? 80 : 120);
    const int cover = low ? kLowCoverSize : kBigCoverSize; // the cover and the lyrics stay clear of the top row
    for (QWidget* widget : {static_cast<QWidget*>(m_bigCoverArtLabel), static_cast<QWidget*>(m_visualizer), static_cast<QWidget*>(m_coverStack)})
    {
        widget->setFixedSize(cover, cover);
    }
    m_coverStack->parentWidget()->setFixedWidth(cover);
    updateAbButton(); // its times only show where there's room

    // A hidden page's layouts keep their old minimum until they're activated, and
    // the window would grow to that when the page opens.
    for (QWidget* start : {m_coverStack->parentWidget(), m_bigVolumeSlider->parentWidget(), m_abButton->parentWidget(), m_barRight})
    {
        for (QWidget* widget = start; widget && widget != m_stack; widget = widget->parentWidget())
        {
            if (widget->layout())
            {
                widget->layout()->activate();
            }
        }
    }
    if (!m_titleMarqueeFullText.isEmpty())
    {
        resetTitleMarquee(m_titleMarqueeFullText); // its room changed with the cover's width
    }
}

// Room for "1:02:03". Both sides stay equal and digits are one width, so nothing moves as the seconds tick.
void PlayerWindow::fitTimeLabels()
{
    const auto fit = [](QLabel* elapsed, QLabel* total, int minimum) {
        // The font's own numbers: a label's sizeHint() never goes below a width set earlier.
        const int width = qMax(minimum, 1 + qMax(elapsed->fontMetrics().horizontalAdvance(elapsed->text()),
                                                 total->fontMetrics().horizontalAdvance(total->text())));
        if (elapsed->width() != width || total->width() != width)
        {
            elapsed->setFixedWidth(width);
            total->setFixedWidth(width);
        }
    };
    fit(m_timeLabel, m_durationLabel, 36);
    fit(m_bigTimeLabel, m_bigDurationLabel, 40);
}

void PlayerWindow::applyElidedMiniTitle()
{
    int availableWidth = m_titleLabel->width();
    if (availableWidth <= 0)
    {
        return; // not laid out yet; the resize handler comes later
    }

    QFontMetrics metrics(m_titleLabel->font());
    m_titleLabel->setText(metrics.elidedText(m_miniTitleFullText, Qt::ElideRight, availableWidth));
}

} // namespace dusktune
