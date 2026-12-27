#include "dusktune/player_window.hpp"

#include "dusktune/audiobooks_page.hpp"
#include "dusktune/dialogs/audiobook_dialog.hpp"
#include "dusktune/link_download.hpp"
#include "dusktune/link_preview.hpp"
#include "dusktune/podcast_directory.hpp"
#include "dusktune/sync/sync_page.hpp"
#include "dusktune/widgets/accent_settings.hpp"
#include "dusktune/widgets/library_views.hpp"
#include "dusktune/widgets/up_next_panel.hpp"
#include "dusktune/widgets/visualizer_style_grid.hpp"
#include "dusktune/widgets/visualizer_widget.hpp"
#include "dusktune/windows_integration.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QGuiApplication>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSlider>
#include <QStyleHints>

namespace dusktune {

// Palettes and the stylesheet are in theme.cpp. Only Qt's Fusion style (main.cpp) follows a custom QPalette everywhere.

void PlayerWindow::setThemeMode(int mode)
{
    m_themeMode = qBound(0, mode, 2);
    if (m_themeCombo->currentIndex() != m_themeMode)
    {
        m_themeCombo->blockSignals(true);
        m_themeCombo->setCurrentIndex(m_themeMode);
        m_themeCombo->blockSignals(false);
    }
    m_accentSettings->setThemeMode(m_themeMode);
    applyTheme();
}

void PlayerWindow::toggleTheme()
{
    // The quick toggle picks an explicit Light/Dark (leaving "System").
    setThemeMode(m_darkMode ? 1 : 2);
}

void PlayerWindow::applyTheme()
{
    m_darkMode = m_themeMode == 2
        || (m_themeMode == 0 && QGuiApplication::styleHints()->colorScheme() != Qt::ColorScheme::Light);
    qApp->setPalette(theme::palette(m_darkMode));
    qApp->setStyleSheet(theme::styleSheet(m_darkMode));
    // A new stylesheet brings Windows' own fonts back for lists, menus, tooltips and message boxes.
    qApp->setFont(qApp->font(), "QAbstractItemView"); // (a combo box's list, already made, misses the next line)
    qApp->setFont(qApp->font());
    refreshIcons();
    refreshPlaylistsList(); // the smart playlists' icons
    emit theme::Notifier::instance()->changed();
}

void PlayerWindow::refreshIcons()
{
    const theme::Tokens& t = theme::tokens(m_darkMode);

    // Nav and tool buttons: quiet, the accent while their page shows.
    for (const PageInfo& info : kPages)
    {
        if (info.place != PagePlace::Playlists) // that one is a caption, no icon
        {
            navButton(info.page)->setIcon(theme::icon(info.icon, t.textSoft, t.accent, QColor(), info.place == PagePlace::Tools ? 17 : 16));
        }
    }
    m_railPlaylistsButton->setIcon(theme::icon(pageInfo(Page::Playlists).icon, t.textSoft, t.accent, QColor(), 16));
    m_railSearchButton->setIcon(theme::icon(theme::Icon::Search, t.textSoft, QColor(), QColor(), 16));
    m_openButton->setIcon(theme::icon(theme::Icon::OpenFile, t.textSoft, QColor(), QColor(), 17));
    m_downloadLinkButton->setIcon(theme::icon(theme::Icon::Download, t.textSoft, QColor(), QColor(), 17));
    m_newPlaylistButton->setIcon(theme::icon(theme::Icon::Plus, t.muted, QColor(), QColor(), 14));
    m_searchIconAction->setIcon(theme::icon(theme::Icon::Search, t.muted, QColor(), QColor(), 15));

    // Player bar: transport in the text color, faded while nothing's loaded.
    const QColor idle = QColor(t.text.red(), t.text.green(), t.text.blue(), 115);
    m_prevButton->setIcon(theme::icon(theme::Icon::Previous, t.text, QColor(), idle, 18));
    m_nextButton->setIcon(theme::icon(theme::Icon::Next, t.text, QColor(), idle, 18));
    m_queueButton->setIcon(theme::icon(theme::Icon::Queue, t.textSoft, t.accent, QColor(), 17));
    m_openNowPlayingButton->setIcon(theme::icon(theme::Icon::FullScreen, t.textSoft, QColor(), QColor(), 16));
    // Now Playing is always dark: its icons are light in both themes.
    const QColor npText(244, 235, 229);
    const QColor npMuted(244, 235, 229, 185);
    const QColor npDisabled(244, 235, 229, 70);
    const QColor npAccent = theme::nowPlayingAccent(m_darkMode);
    m_nowPlayingPage->setStyleSheet(m_nowPlayingStyle + theme::nowPlayingStyleSheet(m_darkMode));
    m_ambientBackground->setStyleSheet(m_darkMode && theme::look().pureBlack ? "background: #000000;" : "background: #0b0a0b;");
    updateAbButton();
    m_bigPrevButton->setIcon(theme::icon(theme::Icon::Previous, npText, QColor(), npDisabled, 26));
    m_bigNextButton->setIcon(theme::icon(theme::Icon::Next, npText, QColor(), npDisabled, 26));
    m_backButton->setIcon(theme::icon(theme::Icon::Back, npText));
    m_podcastBackButton->setIcon(theme::icon(theme::Icon::Back, t.text));
    m_fullscreenButton->setIcon(theme::icon(theme::Icon::FullScreen, npMuted, QColor(), QColor(), 18));
    m_sleepButton->setIcon(theme::icon(theme::Icon::Timer, npMuted, npAccent, QColor(), 18));
    m_visualizerButton->setIcon(theme::icon(theme::Icon::Visualizer, npMuted, npAccent, QColor(), 18));
    m_visualizerStyleGrid->setThemeColors(t.accent, t.border, t.text);
    m_upNextIcon->setPixmap(theme::icon(theme::Icon::Queue, npMuted, QColor(), QColor(), 16).pixmap(16, 16));

    m_tracksDelegate->setColors(t);
    m_alphabetIndex->setColors(t.muted, t.accent);
    m_selectionBar->setCloseIcon(theme::icon(theme::Icon::Close, t.textSoft, QColor(), QColor(), 14));
    m_emptyTile->setPixmap(theme::icon(theme::Icon::Folder, t.accent, QColor(), QColor(), 26).pixmap(26, 26));
    m_emptyAddFolderButton->setIcon(theme::icon(theme::Icon::Plus, t.accentText, QColor(), QColor(), 14));
    m_shuffleAllButton->setIcon(theme::icon(theme::Icon::Shuffle, t.text, QColor(), QColor(), 14));
    m_playAllButton->setIcon(theme::icon(theme::Icon::Play, t.accentText, QColor(), QColor(), 12));
    m_artistShuffleButton->setIcon(theme::icon(theme::Icon::Shuffle, t.text, QColor(), QColor(), 14));
    m_artistPlayButton->setIcon(theme::icon(theme::Icon::Play, t.accentText, QColor(), QColor(), 12));
    m_albumGrid->setColors(t);
    m_artistAlbums->setColors(t);
    m_albumPanel->setColors(t, theme::icon(theme::Icon::Play, t.accentText, QColor(), QColor(), 12),
                            theme::icon(theme::Icon::Shuffle, t.text, QColor(), QColor(), 14),
                            theme::icon(theme::Icon::More, t.textSoft, QColor(), QColor(), 16));
    static_cast<ArtistRowDelegate*>(m_artistsList->itemDelegate())->setColors(t);
    m_mostPlayed->setColors(t);
    m_radioPage->setColors(t);
    m_podcastDirectory->setColors(t);
    m_audiobooksPage->setColors(t);
    if (m_bookDialog)
    {
        m_bookDialog->setColors(t);
    }
    m_chaptersButton->setIcon(theme::icon(theme::Icon::Chapters, npMuted, QColor(), QColor(), 18));
    m_bookmarkButton->setIcon(theme::icon(theme::Icon::Bookmark, npMuted, QColor(), QColor(), 18));
    updateSortLabel();
    updateLoveButton();
    m_upNextPanel->setAccentColor(t.accent);
    m_upNextPanel->setHeaderIcons(theme::icon(theme::Icon::More, t.muted), theme::icon(theme::Icon::Close, t.muted));
    {
        // Grey tile with a note, for tracks without cover art.
        QPixmap tile(80, 80);
        tile.fill(Qt::transparent);
        QPainter p(&tile);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(t.surfaceHi);
        p.drawRoundedRect(QRectF(0, 0, 80, 80), 12, 12);
        p.drawPixmap(20, 20, theme::icon(theme::Icon::Track, t.muted, QColor(), QColor(), 40).pixmap(40, 40).scaled(40, 40));
        p.end();
        tile.setDevicePixelRatio(2.0);
        m_upNextPanel->setPlaceholderCover(tile);
    }

    for (const auto& [label, kind] : m_settingsIcons)
    {
        // Chevrons and the lock are quiet; the Smart Options glyphs use the accent.
        const bool quiet = kind == theme::Icon::Chevron || kind == theme::Icon::Lock;
        const int size = kind == theme::Icon::Chevron ? 16 : 20;
        label->setPixmap(theme::icon(kind, quiet ? t.muted : t.accent, QColor(), QColor(), size).pixmap(size, size));
    }

    if (m_coverPlaceholderShown)
    {
        showCoverPlaceholders();
    }

    updateShuffleRepeatLabels();
    m_shownPlayingState = -1; // repaints the play/pause glyphs in the new colors
    updatePlayPauseIcons();
    updateVolumeIcons();
    if (m_syncSection)
    {
        m_syncSection->refreshIcons(m_darkMode);
    }
    m_playOnButton->setIcon(theme::icon(theme::Icon::PlayOn, t.textSoft, t.accent, QColor(), 17));
    m_bigPlayOnButton->setIcon(theme::icon(theme::Icon::PlayOn, npMuted, npAccent, QColor(), 18));
    syncShowOther();
}

void PlayerWindow::updatePlayPauseIcons()
{
    const int playing = isSounding() ? 1 : 0;
    if (playing && m_previewSounds)
    {
        m_resumeAfterPreview = false;
        m_linkDialog->preview()->stop(); // the music was started again
    }
    if (playing == m_shownPlayingState)
    {
        return; // called every tick: only repaint on a change
    }
    m_shownPlayingState = playing;
    m_visualizer->setPlaying(m_engine.isPlaying()); // the record only turns while music plays
    if (m_windowsMedia)
    {
        m_windowsMedia->setPlaybackState(m_engine.isLoaded() || syncShowsOther(), playing);
    }
    if (m_trayPlayAction)
    {
        m_trayPlayAction->setText(playing ? tr("Pause") : tr("Play"));
    }
    m_visualizerStyleGrid->setPlaying(playing);

    const theme::Tokens& t = theme::tokens(m_darkMode);
    const theme::Icon kind = playing ? theme::Icon::Pause : theme::Icon::Play;
    const QString tip = playing ? tr("Pause (Space)") : tr("Play (Space)");
    m_playButton->setIcon(theme::icon(kind, t.accentText, QColor(), t.muted, 16));
    m_playButton->setToolTip(tip);
    m_bigPlayButton->setIcon(theme::icon(kind, theme::nowPlayingAccentText(m_darkMode), QColor(), t.muted, 24));
    m_bigPlayButton->setToolTip(tip);
}

void PlayerWindow::updateVolumeIcons()
{
    const theme::Tokens& t = theme::tokens(m_darkMode);
    const QIcon icon = theme::icon(m_volumeSlider->value() == 0 ? theme::Icon::VolumeMute : theme::Icon::Volume,
                                   t.textSoft, QColor(), QColor(), 17);
    m_volumeButton->setIcon(icon);
    m_bigVolumeButton->setIcon(theme::icon(m_volumeSlider->value() == 0 ? theme::Icon::VolumeMute : theme::Icon::Volume,
                                           QColor(244, 235, 229, 185), QColor(), QColor(), 18)); // Now Playing: always light
}

} // namespace dusktune
