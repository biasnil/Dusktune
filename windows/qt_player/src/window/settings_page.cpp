#include "dusktune/player_window.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/dialogs/duplicates_dialog.hpp"
#include "dusktune/song_analysis.hpp"
#include "dusktune/sync/sync_folder.hpp"
#include "dusktune/title_cleaner.hpp"
#include "dusktune/title_rules.hpp"
#include "dusktune/translations.hpp"
#include "dusktune/update_checker.hpp"
#include "dusktune/widgets/accent_settings.hpp"
#include "dusktune/widgets/clickable_widget.hpp"
#include "dusktune/widgets/settings_card.hpp"
#include "dusktune/widgets/toggle_switch.hpp"
#include "dusktune/widgets/video_background_widget.hpp"
#include "dusktune/widgets/visualizer_style_grid.hpp"
#include "dusktune/widgets/visualizer_widget.hpp"

#include <QComboBox>
#include <QDesktopServices>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>

namespace dusktune {

QWidget* PlayerWindow::buildSettingsTab()
{
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    auto* outer = new QWidget();
    auto* outerLayout = new QHBoxLayout(outer);
    outerLayout->setContentsMargins(0, 0, 12, 24);
    auto* column = new QWidget();
    column->setMaximumWidth(760);
    auto* l = new QVBoxLayout(column);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(0);
    outerLayout->addWidget(column, 1);
    outerLayout->addStretch(0);
    scroll->setWidget(outer);

    addLibrarySettings(l);
    addSyncSettings(l);
    addSmartSettings(l);
    addAppearanceSettings(l);
    addPlaybackSettings(l);
    addWindowsSettings(l);
    addWallpaperSettings(l);
    addVisualizerSettings(l);
    addLyricsSettings(l);
    addDiscordSettings(l);
    addLinkDownloadSettings(l);
    addVisibleTabsSettings(l);
    addAboutSettings(l);

    l->addStretch();
    return scroll;
}

// A whole row, chevron included, that opens a dialog, a page or a link.
// (A QLabel, not a button: a button turns the "&" of "Terms & Conditions" into a shortcut.)
void PlayerWindow::addChevronRow(const SettingsCard& card, const QString& text, const std::function<void()>& onClick)
{
    auto* chevron = new QLabel();
    m_settingsIcons << qMakePair(chevron, theme::Icon::Chevron);
    auto* row = new ClickableWidget();
    row->setMinimumHeight(46);
    connect(row, &ClickableWidget::clicked, this, onClick);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(16, 8, 16, 8);
    rowLayout->addWidget(new QLabel(text), 1);
    rowLayout->addWidget(chevron);
    AddSettingsRow(card, row);
}

void PlayerWindow::addSavedSwitch(const SettingsCard& card, const QString& text, const char* key, bool& value,
                                  const std::function<void()>& changed)
{
    auto* button = new ToggleSwitch();
    button->setChecked(value);
    connect(button, &QAbstractButton::toggled, this, [&value, changed](bool on) {
        value = on;
        if (changed)
        {
            changed();
        }
    });
    AddSettingsRow(card, MakeSettingsRow(text, button));
    m_savedSwitches.append({key, &value, button});
}

void PlayerWindow::addLibrarySettings(QVBoxLayout* page)
{
    SettingsCard library = AddSettingsSection(page, tr("Library"));
    for (const QString& name : {tr("Songs"), tr("Albums"), tr("Artists"), tr("Genres")})
    {
        QLabel* value = MakeValueLabel();
        m_statValueLabels << value;
        AddSettingsRow(library, MakeSettingsRow(name, value));
    }

    {
        m_refreshLibraryButton = new QPushButton(tr("Refresh Library"));
        m_refreshLibraryButton->setObjectName("LinkButton");
        m_refreshLibraryButton->setCursor(Qt::PointingHandCursor);
        connect(m_refreshLibraryButton, &QPushButton::clicked, this, &PlayerWindow::refreshLibrary);
        auto* row = new QWidget();
        row->setMinimumHeight(46);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(16, 8, 16, 8);
        rowLayout->addWidget(m_refreshLibraryButton);
        rowLayout->addStretch();
        AddSettingsRow(library, row);
    }
    addAnalyzeRow(library);
    addDetectGenresRow(library);
    addChevronRow(library, tr("Find Duplicates"), [this]() { openDuplicates(); });
    addChevronRow(library, tr("Find missing covers"), [this]() { openMissingCovers(); });
    AddSettingsFooter(page, tr(
        "Detect Genres listens to 30 seconds of each song on this computer (nothing is uploaded) and suggests a "
        "genre and subgenre, like Electronic · House. Use Fill Genre from analysis in the tag editor to save it "
        "to the song."));
    AddSettingsFooter(page, tr(
        "Analysis finds each song's tempo (BPM), key, and where its sound starts and ends, on this "
        "computer (nothing is uploaded). It unlocks Smart Options. Select a song in Tracks to edit its "
        "tags or change its cover."));
    AddSettingsFooter(page, tr(
        "Find missing covers looks up covers for albums, and for songs without an album, on Apple Music, then Deezer "
        "(no account needed). Your files only change when you click Save."));
}

void PlayerWindow::addAnalyzeRow(const SettingsCard& card)
{
    // "N of M analyzed" under a link-style button, or a progress bar and Stop while it runs.
    auto* row = new QWidget();
    auto* rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(16, 10, 16, 10);
    rowLayout->setSpacing(4);
    auto* top = new QHBoxLayout();
    m_analyzeButton = new QPushButton(tr("Analyze Your Songs' Key and BPM"));
    m_analyzeButton->setObjectName("LinkButton");
    m_analyzeButton->setCursor(Qt::PointingHandCursor);
    connect(m_analyzeButton, &QPushButton::clicked, this, &PlayerWindow::startAnalysis);
    top->addWidget(m_analyzeButton);
    top->addStretch();
    m_analyzeStopButton = new QPushButton(tr("Stop"));
    m_analyzeStopButton->setObjectName("LinkButton");
    m_analyzeStopButton->setCursor(Qt::PointingHandCursor);
    connect(m_analyzeStopButton, &QPushButton::clicked, this, [this]() { m_analyzer->cancel(); });
    top->addWidget(m_analyzeStopButton);
    rowLayout->addLayout(top);
    m_analyzeProgress = new QProgressBar();
    m_analyzeProgress->setTextVisible(false);
    rowLayout->addWidget(m_analyzeProgress);
    m_analyzeStatusLabel = new QLabel();
    m_analyzeStatusLabel->setObjectName("SettingsSubtitle");
    rowLayout->addWidget(m_analyzeStatusLabel);
    AddSettingsRow(card, row);
}

void PlayerWindow::addDetectGenresRow(const SettingsCard& card)
{
    auto* row = new QWidget();
    auto* rowLayout = new QVBoxLayout(row);
    rowLayout->setContentsMargins(16, 10, 16, 10);
    rowLayout->setSpacing(4);
    auto* top = new QHBoxLayout();
    m_genreButton = new QPushButton(tr("Detect Genres"));
    m_genreButton->setObjectName("LinkButton");
    m_genreButton->setCursor(Qt::PointingHandCursor);
    connect(m_genreButton, &QPushButton::clicked, this, &PlayerWindow::startGenreDetection);
    top->addWidget(m_genreButton);
    top->addStretch();
    m_genreStopButton = new QPushButton(tr("Stop"));
    m_genreStopButton->setObjectName("LinkButton");
    m_genreStopButton->setCursor(Qt::PointingHandCursor);
    connect(m_genreStopButton, &QPushButton::clicked, this, [this]() { m_genreAnalyzer->cancel(); });
    top->addWidget(m_genreStopButton);
    rowLayout->addLayout(top);
    m_genreProgress = new QProgressBar();
    m_genreProgress->setTextVisible(false);
    rowLayout->addWidget(m_genreProgress);
    m_genreStatusLabel = new QLabel();
    m_genreStatusLabel->setObjectName("SettingsSubtitle");
    rowLayout->addWidget(m_genreStatusLabel);
    AddSettingsRow(card, row);
}

// The phone's help says Settings > Sync, so there's a way from here too, even with the page hidden from the sidebar.
void PlayerWindow::addSyncSettings(QVBoxLayout* page)
{
    SettingsCard syncCard = AddSettingsSection(page, tr("Sync"));
    addChevronRow(syncCard, tr("Sync with your phone"), [this]() { showPage(Page::Sync); });
}

void PlayerWindow::addSmartSettings(QVBoxLayout* page)
{
    auto iconRow = [this](const SettingsCard& card, const QString& text, theme::Icon icon, QWidget* trailing) {
        QLabel* iconLabel = nullptr;
        QWidget* row = MakeSettingsRow(text, trailing, &iconLabel);
        m_settingsIcons << qMakePair(iconLabel, icon);
        AddSettingsRow(card, row);
        return row;
    };

    SettingsCard smart = AddSettingsSection(page, tr("Smart Options"));
    {
        QLabel* lockIcon = nullptr;
        QLabel* lockText = nullptr;
        m_smartLockRow = MakeSettingsRow(tr("Run \"Analyze Your Songs' Key and BPM\" (above) to unlock these."),
                                         nullptr, &lockIcon, &lockText);
        lockText->setObjectName("SettingsValue");
        m_settingsIcons << qMakePair(lockIcon, theme::Icon::Lock);
        AddSettingsRow(smart, m_smartLockRow);
    }
    m_smartTransitionsSwitch = new ToggleSwitch();
    connect(m_smartTransitionsSwitch, &QAbstractButton::toggled, this, [this](bool on) {
        m_smartTransitions = on;
        if (!m_engine.isCrossfading())
        {
            m_queue.cancelPendingNext(); // trim points are worked out again for what plays next
        }
    });
    iconRow(smart, tr("Smart Transitions"), theme::Icon::Wand, m_smartTransitionsSwitch);

    m_beatMatchSwitch = new ToggleSwitch();
    connect(m_beatMatchSwitch, &QAbstractButton::toggled, this, [this](bool on) { m_beatMatchedCrossfade = on; });
    iconRow(smart, tr("Beat-Matched Crossfades"), theme::Icon::Metronome, m_beatMatchSwitch);

    m_harmonicShuffleSwitch = new ToggleSwitch();
    connect(m_harmonicShuffleSwitch, &QAbstractButton::toggled, this, [this](bool on) {
        m_harmonicShuffle = on;
        updateSmartOrder();
    });
    iconRow(smart, tr("Harmonic Shuffle"), theme::Icon::Dial, m_harmonicShuffleSwitch);
    AddSettingsFooter(page, tr(
        "Smart Transitions: songs from the same album play gapless, crossfades start where a song's ending "
        "actually fades out, and silence at the start and end is skipped. Beat-Matched Crossfades (needs "
        "Crossfade on): the next song's tempo is matched and its beats lined up during the fade, then it "
        "eases back to normal speed. Harmonic Shuffle: Smart shuffle plays songs in compatible keys and "
        "similar tempos next to each other. Songs that haven't been analyzed, or have no steady beat, use "
        "normal transitions."));
}

void PlayerWindow::addAppearanceSettings(QVBoxLayout* page)
{
    SettingsCard appearance = AddSettingsSection(page, tr("Appearance"));
    m_themeCombo = new QComboBox();
    m_themeCombo->addItems({tr("System"), tr("Light"), tr("Dark")});
    m_themeCombo->setMinimumWidth(130);
    connect(m_themeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &PlayerWindow::setThemeMode);
    AddSettingsRow(appearance, MakeSettingsRow(tr("Theme"), m_themeCombo));
    m_accentSettings = new AccentSettings(this);
    m_accentSettings->addRows(appearance);
    connect(m_accentSettings, &AccentSettings::lookChanged, this, &PlayerWindow::applyTheme);

    m_languageCombo = new QComboBox();
    for (const LanguageOption& option : LanguageOptions())
    {
        // Each language under its own name, so it can be found whatever the current one is.
        m_languageCombo->addItem(option.code == QLatin1String("system") ? tr("System default") : option.nativeName,
                                 option.code);
    }
    m_languageCombo->setMinimumWidth(130);
    m_languageCombo->setCurrentIndex(qMax(0, m_languageCombo->findData(SavedLanguage())));
    connect(m_languageCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &PlayerWindow::onLanguageChosen);
    AddSettingsRow(appearance, MakeSettingsRow(tr("Language"), m_languageCombo));
    AddSettingsFooter(page, tr(
        "Windows uses the accent colour from Windows' settings. A chosen colour is made lighter or darker where "
        "needed, so text stays readable."));
    AddSettingsFooter(page, tr(
        "A new language is used after Dusktune restarts. System default follows the Windows display "
        "language, or English if it isn't one of these."));
}

void PlayerWindow::addPlaybackSettings(QVBoxLayout* page)
{
    SettingsCard playback = AddSettingsSection(page, tr("Playback"));
    m_replayGainSwitch = new ToggleSwitch();
    m_replayGainSwitch->setChecked(m_replayGainEnabled);
    connect(m_replayGainSwitch, &QAbstractButton::toggled, this, [this](bool on) {
        if (on != m_replayGainEnabled)
        {
            toggleReplayGain(); // keeps the player bar's ReplayGain pill in step
        }
    });
    AddSettingsRow(playback, MakeSettingsRow(tr("ReplayGain"), m_replayGainSwitch));

    m_crossfadeCheckbox = new ToggleSwitch();
    connect(m_crossfadeCheckbox, &QAbstractButton::toggled, this, [this](bool checked) {
        m_crossfadeEnabled = checked;
        m_crossfadeSlider->setEnabled(checked);
        m_crossfadeLabel->setEnabled(checked);
        if (!checked && m_engine.isCrossfading() && !m_gaplessHandOff)
        {
            abortCrossfade();
            applyVolume();
        }
        updateSmartOptionsUi(); // Beat-Matched Crossfades needs Crossfade on
    });
    AddSettingsRow(playback, MakeSettingsRow(tr("Crossfade"), m_crossfadeCheckbox));

    {
        auto* row = new QWidget();
        auto* rowLayout = new QVBoxLayout(row);
        rowLayout->setContentsMargins(16, 10, 16, 10);
        m_crossfadeLabel = new QLabel(tr("Crossfade length: %1 s").arg(5));
        rowLayout->addWidget(m_crossfadeLabel);
        m_crossfadeSlider = new QSlider(Qt::Horizontal);
        m_crossfadeSlider->setRange(2, 15);
        m_crossfadeSlider->setValue(5);
        m_crossfadeSlider->setFocusPolicy(Qt::NoFocus);
        connect(m_crossfadeSlider, &QSlider::valueChanged, this, [this](int value) {
            m_crossfadeSeconds = value;
            m_crossfadeLabel->setText(tr("Crossfade length: %1 s").arg(value));
        });
        rowLayout->addWidget(m_crossfadeSlider);
        AddSettingsRow(playback, row);
    }

    addSavedSwitch(playback, tr("Fade Out Sleep Timer"), "sleepFadeOut", m_sleepFadeOut, [this]() {
        if (!m_sleepFadeOut && m_sleepVolumeFactor < 1.0f)
        {
            m_sleepVolumeFactor = 1.0f;
            applyVolume();
        }
    });
    addSavedSwitch(playback, tr("Resume Long Tracks"), "rememberLongTrackPosition", m_rememberLongTracks);
    AddSettingsFooter(page, tr(
        "ReplayGain evens out loudness between songs using the gain stored in their tags. With crossfade "
        "off, songs play gapless. The sleep timer is on the Now Playing screen. Resume Long Tracks: "
        "audiobooks and mixes (10 minutes or longer) continue where you stopped."));
}

void PlayerWindow::addWindowsSettings(QVBoxLayout* page)
{
    SettingsCard windowsCard = AddSettingsSection(page, tr("Windows"));
    addSavedSwitch(windowsCard, tr("Keep Playing in the Tray When Closed"), "keepPlayingInTray", m_keepPlayingInTray);
    addSavedSwitch(windowsCard, tr("Notify When a Song Starts"), "songNotifications", m_songNotifications);
    AddSettingsFooter(page, tr(
        "The song, its cover and the play buttons also show in Windows' media controls (the volume overlay "
        "and the lock screen), and the keyboard's media keys work while Dusktune is in the background. "
        "The taskbar preview has Previous / Play / Next. Notifications only show while you're in another app. "
        "With Keep Playing in the Tray on, closing the window keeps the music going; quit from the tray icon."));
}

void PlayerWindow::addWallpaperSettings(QVBoxLayout* page)
{
    SettingsCard wallpaper = AddSettingsSection(page, tr("Video Wallpaper"));
    m_videoWallpaperCheckbox = new ToggleSwitch();
    connect(m_videoWallpaperCheckbox, &QAbstractButton::toggled, this, [this](bool checked) {
        m_videoWallpaperEnabled = checked;
        m_videoWallpaperOpacitySlider->setEnabled(checked);
        if (!m_queue.isEmpty())
        {
            // Right away, not at the next track change.
            updateWallpaperForTrack(m_queue.currentTrack());
        }
    });
    AddSettingsRow(wallpaper, MakeSettingsRow(tr("Show Video Wallpapers"), m_videoWallpaperCheckbox));

    {
        auto* row = new QWidget();
        auto* rowLayout = new QVBoxLayout(row);
        rowLayout->setContentsMargins(16, 10, 16, 10);
        auto* opacityLabel = new QLabel();
        rowLayout->addWidget(opacityLabel);
        m_videoWallpaperOpacitySlider = new QSlider(Qt::Horizontal);
        m_videoWallpaperOpacitySlider->setRange(0, 100);
        m_videoWallpaperOpacitySlider->setValue(m_videoWallpaperOpacityPercent);
        m_videoWallpaperOpacitySlider->setFocusPolicy(Qt::NoFocus);
        opacityLabel->setText(tr("Opacity: %1%").arg(m_videoWallpaperOpacityPercent));
        connect(m_videoWallpaperOpacitySlider, &QSlider::valueChanged, this, [this, opacityLabel](int value) {
            m_videoWallpaperOpacityPercent = value;
            m_wallpaperWidget->setOpacity(value / 100.0);
            opacityLabel->setText(tr("Opacity: %1%").arg(value));
        });
        rowLayout->addWidget(m_videoWallpaperOpacitySlider);
        AddSettingsRow(wallpaper, row);
    }
}

void PlayerWindow::addVisualizerSettings(QVBoxLayout* page)
{
    SettingsCard visualizer = AddSettingsSection(page, tr("Visualizer"));
    {
        // Every style as a live preview; click one to use it.
        m_visualizerStyleGrid = new VisualizerStyleGrid(&m_engine.visualizer());
        connect(m_visualizerStyleGrid, &VisualizerStyleGrid::styleChosen, this, [this](int index) {
            m_visualizerStyle = qBound(0, index, kVisualizerStyleCount - 1);
            m_visualizer->setStyle(static_cast<VisualizerStyle>(m_visualizerStyle));
        });
        auto* row = new QWidget();
        auto* rowLayout = new QVBoxLayout(row);
        rowLayout->setContentsMargins(16, 14, 16, 10);
        rowLayout->addWidget(m_visualizerStyleGrid);
        AddSettingsRow(visualizer, row);
    }
    addChevronRow(visualizer, tr("Custom GIFs and Videos"), [this]() { openVisualizerMediaDialog(); });
    AddSettingsFooter(page, tr(
        "Shows in place of the cover when you click the visualizer button on Now Playing. Colours follow the "
        "song's cover. A GIF or looping video can show instead, for every song or for chosen songs."));
}

void PlayerWindow::addLyricsSettings(QVBoxLayout* page)
{
    SettingsCard lyrics = AddSettingsSection(page, tr("Lyrics Lookup"));
    {
        auto* row = new QWidget();
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(16, 10, 16, 10);
        m_musixmatchApiKeyEdit = new QLineEdit();
        m_musixmatchApiKeyEdit->setEchoMode(QLineEdit::Password);
        m_musixmatchApiKeyEdit->setPlaceholderText(tr("Musixmatch API key (optional)"));
        connect(m_musixmatchApiKeyEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
            m_musixmatchApiKey = text.trimmed();
        });
        rowLayout->addWidget(m_musixmatchApiKeyEdit);
        AddSettingsRow(lyrics, row);
    }
    AddSettingsFooter(page, tr(
        "Lyrics are looked up on LRCLIB (free, no key), then Musixmatch if you add an API key (free-tier "
        "keys only return a snippet), then a same-name .lrc or .txt file next to the song. The key is "
        "stored encrypted for your Windows account."));
}

void PlayerWindow::addDiscordSettings(QVBoxLayout* page)
{
    SettingsCard discord = AddSettingsSection(page, tr("Discord Rich Presence"));
    m_discordPresenceCheckbox = new ToggleSwitch();
    connect(m_discordPresenceCheckbox, &QAbstractButton::toggled, this, [this](bool checked) {
        m_discordPresenceEnabled = checked;
        m_discordPresence.setEnabled(checked);
    });
    AddSettingsRow(discord, MakeSettingsRow(tr("Show what I'm playing on Discord"), m_discordPresenceCheckbox));
    {
        auto* row = new QWidget();
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(16, 10, 16, 10);
        m_discordClientIdEdit = new QLineEdit();
        m_discordClientIdEdit->setPlaceholderText(tr("Discord Application Client ID"));
        connect(m_discordClientIdEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
            m_discordClientId = text.trimmed();
            m_discordPresence.init(m_discordClientId);
        });
        rowLayout->addWidget(m_discordClientIdEdit);
        AddSettingsRow(discord, row);
    }
    AddSettingsFooter(page, tr(
        "Needs a free \"Application\" client ID from discord.com/developers/applications (create one and "
        "copy its Client ID -- nothing needs to be published). Discord's desktop app must be running."));
}

void PlayerWindow::addLinkDownloadSettings(QVBoxLayout* page)
{
    SettingsCard links = AddSettingsSection(page, tr("Download from link"));
    {
        auto* detection = new ToggleSwitch();
        detection->setChecked(SavedTitleRules().enabled);
        AddSettingsRow(links, MakeSettingsRow(tr("Smart title detection"), detection));
        auto* order = new QComboBox();
        order->addItems({tr("Automatic (recommended)"), tr("Artist first: “Artist - Title”"), tr("Title first: “Title - Artist”")});
        order->setCurrentIndex(static_cast<int>(SavedTitleRules().order));
        order->setEnabled(detection->isChecked());
        AddSettingsRow(links, MakeSettingsRow(tr("Which part is the artist"), order));
        connect(detection, &QAbstractButton::toggled, this, [order](bool on) {
            TitleRules rules = SavedTitleRules();
            rules.enabled = on;
            SaveTitleRules(rules);
            order->setEnabled(on);
        });
        connect(order, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [](int index) {
            TitleRules rules = SavedTitleRules();
            rules.order = static_cast<TitleOrder>(index);
            SaveTitleRules(rules);
        });
    }
    addChevronRow(links, tr("Words to drop from titles"), [this]() {
        if (EditTitleDropWords(this))
        {
            showToast(tr("Saved. New downloads leave those words out."));
        }
    });
    AddSettingsFooter(page, tr(
        "Example: “Ed Sheeran - Perfect (Official Music Video)” is saved as Perfect, by Ed Sheeran. Words about the "
        "video go, in brackets or after the name. Remixes, live versions and featured artists stay."));
}

void PlayerWindow::addVisibleTabsSettings(QVBoxLayout* page)
{
    SettingsCard tabs = AddSettingsSection(page, tr("Visible Tabs"));
    for (int i = 0; i < kPageCount; ++i)
    {
        const PageInfo& info = pageInfo(static_cast<Page>(i));
        if (!(info.options & CanHide))
        {
            continue;
        }
        auto* toggle = new ToggleSwitch();
        toggle->setChecked(true);
        m_tabVisibilityCheckboxes << toggle; // saved by saveSettings()
        connect(toggle, &QAbstractButton::toggled, this, [this, page = info.page](bool checked) { setPageVisible(page, checked); });
        AddSettingsRow(tabs, MakeSettingsRow(tr(info.name), toggle));
    }
}

void PlayerWindow::addAboutSettings(QVBoxLayout* page)
{
    SettingsCard about = AddSettingsSection(page, tr("About"));
    {
        // Version: click to check for updates; the result shows underneath.
        auto* row = new QWidget();
        row->setMinimumHeight(46);
        auto* rowLayout = new QVBoxLayout(row);
        rowLayout->setContentsMargins(16, 8, 16, 8);
        rowLayout->setSpacing(2);
        auto* top = new QHBoxLayout();
        m_versionButton = new QPushButton(tr("Version"));
        m_versionButton->setObjectName("RowButton");
        m_versionButton->setCursor(Qt::PointingHandCursor);
        m_versionButton->setToolTip(tr("Check for updates"));
        connect(m_versionButton, &QPushButton::clicked, m_updateChecker, &UpdateChecker::check);
        top->addWidget(m_versionButton, 1);
        auto* versionValue = MakeValueLabel();
        versionValue->setText(app::Version());
        top->addWidget(versionValue);
        rowLayout->addLayout(top);
        auto* status = new QHBoxLayout();
        m_versionStatusLabel = new QLabel();
        m_versionStatusLabel->setObjectName("SettingsSubtitle");
        m_versionStatusLabel->setWordWrap(true);
        status->addWidget(m_versionStatusLabel, 1);
        m_downloadUpdateButton = new QPushButton(tr("Open Download Page"));
        m_downloadUpdateButton->setObjectName("LinkButton");
        m_downloadUpdateButton->setCursor(Qt::PointingHandCursor);
        connect(m_downloadUpdateButton, &QPushButton::clicked, this, [this]() {
            QDesktopServices::openUrl(QUrl(m_updateChecker->releaseUrl()));
        });
        status->addWidget(m_downloadUpdateButton);
        rowLayout->addLayout(status);
        AddSettingsRow(about, row);
    }
    connect(m_updateChecker, &UpdateChecker::stateChanged, this, &PlayerWindow::updateVersionUi);
    connect(m_updateChecker, &UpdateChecker::updateNoticed, this, &PlayerWindow::showUpdateNotice);
    updateVersionUi();

    m_autoUpdateSwitch = new ToggleSwitch();
    m_autoUpdateSwitch->setChecked(m_updateChecker->autoCheckEnabled());
    connect(m_autoUpdateSwitch, &QAbstractButton::toggled, m_updateChecker, &UpdateChecker::setAutoCheckEnabled);
    AddSettingsRow(about, MakeSettingsRow(tr("Check for Updates Automatically"), m_autoUpdateSwitch));

    addChevronRow(about, tr("Report a Problem"), [this]() { reportProblem(); });
    addChevronRow(about, tr("Source Code on GitHub"), []() { QDesktopServices::openUrl(QUrl(QString::fromLatin1(app::kRepoUrl))); });
    addChevronRow(about, tr("Terms & Conditions"), [this]() {
        openTextPage(tr("Terms & Conditions"), ReadLocalizedText(":/about/terms"));
    });
    addChevronRow(about, tr("Privacy"), [this]() {
        openTextPage(tr("Privacy"), ReadLocalizedText(":/about/privacy").replace("{sync folder}", QFileInfo(sync::SyncMusicFolder()).fileName()));
    });
    addChevronRow(about, tr("Acknowledgements"), [this]() {
        openTextPage(tr("Acknowledgements"), acknowledgementsMarkdown());
    });
    AddSettingsFooter(page, tr(
        "Click Version to see if a newer Dusktune for Windows is on GitHub. The automatic check runs at "
        "most once a day. Only the newest version number is read: nothing is downloaded or installed, a "
        "new version opens its download page in your browser."));
}

QLabel* PlayerWindow::sectionHeader(const QString& text)
{
    auto* label = new QLabel(text);
    QFont f = label->font();
    f.setBold(true);
    f.setPointSize(f.pointSize() + 1);
    label->setFont(f);
    return label;
}

void PlayerWindow::updateLibraryStatsUi()
{
    const MusicLibrary::Stats s = m_library.stats([this](const TrackInfo& t) { return m_songData->shownGenre(t); });
    const int values[] = {s.trackCount, s.albumCount, s.artistCount, s.genreCount};
    for (int i = 0; i < m_statValueLabels.size(); ++i)
    {
        m_statValueLabels[i]->setText(QString::number(values[i]));
    }
    updateAnalysisProgressUi();
    updateGenreProgressUi();
}

// Called on every analysis tick, so it doesn't walk the library while analysis runs.
void PlayerWindow::updateAnalysisProgressUi()
{
    const bool running = m_analyzer->isRunning();
    m_analyzeButton->setVisible(!running);
    m_analyzeStopButton->setVisible(running);
    m_analyzeProgress->setVisible(running);
    if (running)
    {
        m_analyzeProgress->setRange(0, qMax(1, m_analyzer->total()));
        m_analyzeProgress->setValue(m_analyzer->done());
        m_analyzeStatusLabel->setText(tr("Analyzing… %1 of %2. You can keep using the app.")
                                          .arg(m_analyzer->done()).arg(m_analyzer->total()));
    }
    else
    {
        const int total = m_library.tracks().size();
        const int analyzed = m_songData->analyzedCount(m_library.tracks());
        m_analyzeButton->setEnabled(total > 0 && !m_scanThread);
        m_analyzeStatusLabel->setText(analyzed == total ? tr("All %1 songs analyzed").arg(total)
                                                        : tr("%1 of %2 songs analyzed").arg(analyzed).arg(total));
    }
}

void PlayerWindow::startGenreDetection()
{
    m_genreAnalyzer->start(m_library.tracks());
    updateGenreProgressUi();
}

void PlayerWindow::updateGenreProgressUi()
{
    const bool running = m_genreAnalyzer->isRunning();
    m_genreButton->setVisible(!running);
    m_genreStopButton->setVisible(running);
    m_genreProgress->setVisible(running);
    if (running)
    {
        m_genreProgress->setRange(0, qMax(1, m_genreAnalyzer->total()));
        m_genreProgress->setValue(m_genreAnalyzer->done());
        m_genreStatusLabel->setText(tr("Detecting genres… %1 of %2")
                                        .arg(m_genreAnalyzer->done()).arg(m_genreAnalyzer->total()));
    }
    else
    {
        const int total = m_library.tracks().size();
        const int detected = m_songData->detectedGenreCount(m_library.tracks());
        m_genreButton->setEnabled(total > 0 && !m_scanThread);
        m_genreStatusLabel->setText(detected == total ? tr("Genres detected for all %1 songs").arg(total)
                                                      : tr("Genres detected for %1 of %2 songs").arg(detected).arg(total));
    }
}

void PlayerWindow::updateSmartOptionsUi()
{
    const bool locked = !m_analysisCompleted;
    SetRowVisible(m_smartLockRow, locked);
    m_smartTransitionsSwitch->setEnabled(!locked);
    m_beatMatchSwitch->setEnabled(!locked && m_crossfadeEnabled);
    m_harmonicShuffleSwitch->setEnabled(!locked);
}

void PlayerWindow::startAnalysis()
{
    m_analyzer->start(m_library.tracks()); // finished(true) right away if everything's already analyzed
    updateAnalysisProgressUi();
}

void PlayerWindow::onAnalysisFinished(bool completed)
{
    if (completed && !m_analysisCompleted)
    {
        m_analysisCompleted = true;
        updateSmartOptionsUi();
    }
    updateLibraryStatsUi();
    updateSmartOrder(); // newly analyzed songs join the harmonic order
    refreshPlaylistsList(); // smart playlists with BPM / Key rules
}

void PlayerWindow::updateSmartOrder()
{
    if (m_analysisCompleted && m_harmonicShuffle)
    {
        // A snapshot, so the order works even while analysis carries on.
        const QHash<QString, SongAnalysis> analysis = m_songData->allAnalysis();
        m_queue.setSmartOrder([analysis](const QVector<TrackInfo>& items, int start) {
            return HarmonicOrder(items, start, analysis);
        });
    }
    else
    {
        m_queue.setSmartOrder({});
    }

    // Changing the order drops the queue's pending pick, so a hand-off in progress is settled first.
    settleHandOff();
    m_queue.reshuffle();
    refreshUpNext();
}

void PlayerWindow::openDuplicates()
{
    DuplicatesDialog dialog(
        m_library.tracks(),
        [this](const QVector<TrackInfo>& group, int index) { setQueueAndPlay(group, index, tr("Duplicates")); },
        [this](const QString&) { refreshLibrary(); },
        this);
    dialog.exec();
}

} // namespace dusktune
