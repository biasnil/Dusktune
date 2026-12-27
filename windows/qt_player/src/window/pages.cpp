#include "dusktune/player_window.hpp"

#include "dusktune/audiobooks_page.hpp"

#include <QLabel>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <iterator>

// The list of pages, and switching between them
namespace dusktune {

// To add a page: a value at the end of Page (player_window.hpp), a line here where it belongs in
// the sidebar, and its build function.
constexpr PlayerWindow::PageInfo PlayerWindow::kPages[kPageCount] = {
    {Page::Tracks, QT_TR_NOOP("Tracks"), theme::Icon::Track, PagePlace::Library, CanHide, &PlayerWindow::buildTracksTab,
     [](const PlayerWindow& w) { return static_cast<int>(w.m_library.tracks().size()); },
     [](PlayerWindow& w) { QTimer::singleShot(0, &w, &PlayerWindow::layoutTracksOverlays); }},
    {Page::Albums, QT_TR_NOOP("Albums"), theme::Icon::Album, PagePlace::Library, CanHide, &PlayerWindow::buildAlbumsTab,
     [](const PlayerWindow& w) { return static_cast<int>(w.m_albums.size()); }, nullptr},
    {Page::Artists, QT_TR_NOOP("Artists"), theme::Icon::Artist, PagePlace::Library, CanHide, &PlayerWindow::buildArtistsTab,
     [](const PlayerWindow& w) { return static_cast<int>(w.m_artistPaths.size()); }, nullptr},
    {Page::Podcasts, QT_TR_NOOP("Podcasts"), theme::Icon::Podcast, PagePlace::Library, CanHide | Titled, &PlayerWindow::buildPodcastsTab,
     [](const PlayerWindow& w) { return static_cast<int>(w.m_library.podcasts().size()); },
     [](PlayerWindow& w) { w.podcastsShown(); }},
    {Page::Radio, QT_TR_NOOP("Radio"), theme::Icon::Radio, PagePlace::Library, CanHide, &PlayerWindow::buildRadioTab,
     nullptr, [](PlayerWindow& w) { w.m_radioPage->activate(); }}, // nothing is fetched before the tab is first opened
    {Page::Audiobooks, QT_TR_NOOP("Audiobooks"), theme::Icon::Book, PagePlace::Library, CanHide, &PlayerWindow::buildAudiobooksTab,
     nullptr, [](PlayerWindow& w) { w.m_audiobooksPage->activate(); }},
    {Page::Sync, QT_TR_NOOP("Sync"), theme::Icon::Sync, PagePlace::Library, CanHide | Titled, &PlayerWindow::buildSyncTab, nullptr, nullptr},

    {Page::Playlists, QT_TR_NOOP("Playlists"), theme::Icon::Playlist, PagePlace::Playlists, CanHide | Titled, &PlayerWindow::buildPlaylistsTab, nullptr, nullptr},

    {Page::Folders, QT_TR_NOOP("Folders"), theme::Icon::Folder, PagePlace::Tools, CanHide | Titled, &PlayerWindow::buildFoldersTab, nullptr, nullptr},
    {Page::Sound, QT_TR_NOOP("Sound"), theme::Icon::Equalizer, PagePlace::Tools, Titled, &PlayerWindow::buildSoundTab, nullptr, nullptr},
    {Page::Wallpapers, QT_TR_NOOP("Wallpapers"), theme::Icon::Wallpaper, PagePlace::Tools, Titled, &PlayerWindow::buildWallpapersTab, nullptr, nullptr},
    {Page::Settings, QT_TR_NOOP("Settings"), theme::Icon::Settings, PagePlace::Tools, Titled, &PlayerWindow::buildSettingsTab, nullptr, nullptr},
};

const PlayerWindow::PageInfo& PlayerWindow::pageInfo(Page page)
{
    const auto* info = std::find_if(std::begin(kPages), std::end(kPages), [page](const PageInfo& i) { return i.page == page; });
    Q_ASSERT(info != std::end(kPages));
    return *info;
}

// In Page's order, not the sidebar's.
void PlayerWindow::buildPages()
{
    static_assert(kPages[kPageCount - 1].name, "a value in Page has no line in kPages");
    for (int i = 0; i < kPageCount; ++i)
    {
        const PageInfo& info = pageInfo(static_cast<Page>(i));
        const QString name = tr(info.name);
        QWidget* page = (this->*info.build)();
        m_tabs->addTab(info.options & Titled ? wrapPage(name, page) : page, name);
    }
}

QWidget* PlayerWindow::wrapPage(const QString& title, QWidget* content)
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(28, 24, 28, 0);
    layout->setSpacing(14);
    auto* titleLabel = new QLabel(title);
    titleLabel->setObjectName("PageTitle");
    layout->addWidget(titleLabel);
    if (content->layout())
    {
        content->layout()->setContentsMargins(0, 0, 0, 16); // the page has the side margins now
    }
    layout->addWidget(content, 1);
    return page;
}

PlayerWindow::Page PlayerWindow::currentPage() const
{
    return static_cast<Page>(m_tabs->currentIndex());
}

void PlayerWindow::showPage(Page page)
{
    m_tabs->setCurrentIndex(static_cast<int>(page));
}

void PlayerWindow::setPageVisible(Page page, bool visible)
{
    m_tabs->setTabVisible(static_cast<int>(page), visible); // also moves the current tab off a hidden one
    navButton(page)->setVisible(visible);
    if (page == Page::Playlists)
    {
        m_railPlaylistsButton->setVisible(visible && m_sidebarCompact);
    }
}

void PlayerWindow::onTabChanged(int index)
{
    if (QPushButton* button = m_navButtons.value(index))
    {
        button->setChecked(true);
    }
    updateNavCounts();
    if (index >= 0)
    {
        if (const PageInfo& info = pageInfo(static_cast<Page>(index)); info.shown)
        {
            info.shown(*this);
        }
    }
}

} // namespace dusktune
