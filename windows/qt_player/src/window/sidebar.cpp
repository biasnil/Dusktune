#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QStackedWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <utility>

// Sidebar and search
namespace dusktune {

QWidget* PlayerWindow::buildSidebar()
{
    auto* sidebar = new QFrame();
    sidebar->setObjectName("Sidebar");
    sidebar->setFixedWidth(216); // 72 when compact
    m_sidebar = sidebar;

    auto* l = new QVBoxLayout(sidebar);
    m_sidebarLayout = l;
    l->setContentsMargins(12, 22, 12, 12);
    l->setSpacing(2);

    auto* brand = new QLabel(QString::fromUtf8("✦  DUSKTUNE"));
    brand->setObjectName("BrandLabel");
    QFont brandFont = brand->font();
    brandFont.setLetterSpacing(QFont::AbsoluteSpacing, 3);
    brand->setFont(brandFont);
    brand->setContentsMargins(10, 0, 0, 0);
    l->addWidget(brand);
    m_brandLabel = brand;

    addSidebarSearch(l);
    m_libraryCaption = MakeCaption(tr("LIBRARY"));
    m_libraryCaption->setContentsMargins(10, 0, 0, 6);
    l->addWidget(m_libraryCaption);

    // Every page has a button: the library pages here, Playlists as its caption, the tools in the bottom row.
    m_navButtons.fill(nullptr, kPageCount);
    m_navCounts.fill(nullptr, kPageCount);
    auto* group = new QButtonGroup(sidebar);
    group->setExclusive(true);
    addLibraryButtons(l, group);
    addSidebarPlaylists(l, group);
    addToolRow(l, group);

    connect(group, &QButtonGroup::idClicked, this, [this](int index) { showPage(static_cast<Page>(index)); });
    return sidebar;
}

// The search box (made with the window: it filters Tracks), or in the
// compact sidebar a button that goes to it on the Tracks page.
void PlayerWindow::addSidebarSearch(QVBoxLayout* sidebar)
{
    auto* searchSlot = new QWidget();
    m_searchSlot = new QVBoxLayout(searchSlot);
    m_searchSlot->setContentsMargins(0, 18, 0, 16);
    m_searchSlot->setSpacing(0);
    m_searchSlot->addWidget(m_searchBar);
    m_railSearchButton = new QPushButton();
    m_railSearchButton->setObjectName("NavButton");
    m_railSearchButton->setToolTip(tr("Search library"));
    m_railSearchButton->setAccessibleName(tr("Search library"));
    m_railSearchButton->setIconSize(QSize(16, 16));
    m_railSearchButton->setCursor(Qt::PointingHandCursor);
    m_railSearchButton->setFocusPolicy(Qt::NoFocus);
    m_railSearchButton->hide();
    connect(m_railSearchButton, &QPushButton::clicked, this, &PlayerWindow::focusSearch);
    m_searchSlot->addWidget(m_railSearchButton);
    sidebar->addWidget(searchSlot);
}

void PlayerWindow::addLibraryButtons(QVBoxLayout* sidebar, QButtonGroup* group)
{
    for (const PageInfo& info : kPages)
    {
        if (info.place != PagePlace::Library)
        {
            continue;
        }
        const int index = static_cast<int>(info.page);
        const QString name = tr(info.name);
        auto* button = new QPushButton(QStringLiteral("  ") + name);
        button->setObjectName("NavButton");
        button->setToolTip(name); // the only label once the sidebar is compact
        button->setAccessibleName(name);
        button->setCheckable(true);
        button->setIconSize(QSize(16, 16));
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        // The count, right-aligned inside the button while it's checked.
        auto* count = new QLabel();
        count->setObjectName("NavCount");
        count->setAttribute(Qt::WA_TransparentForMouseEvents);
        count->hide();
        auto* countLayout = new QHBoxLayout(button);
        countLayout->setContentsMargins(0, 0, 10, 0);
        countLayout->addStretch();
        countLayout->addWidget(count);
        group->addButton(button, index);
        m_navButtons[index] = button;
        m_navCounts[index] = count;
        sidebar->addWidget(button);
    }
}

void PlayerWindow::addSidebarPlaylists(QVBoxLayout* sidebar, QButtonGroup* group)
{
    m_playlistsSection = new QWidget(); // caption + list, hidden in the compact sidebar
    auto* playlistsLayout = new QVBoxLayout(m_playlistsSection);
    playlistsLayout->setContentsMargins(0, 20, 0, 0);
    playlistsLayout->setSpacing(6);
    auto* playlistsHeader = new QHBoxLayout();
    playlistsHeader->setContentsMargins(10, 0, 4, 0);
    // The caption opens the Playlists page (the smart playlists, every playlist as a card).
    auto* playlistsButton = new QPushButton(tr("PLAYLISTS"));
    playlistsButton->setObjectName("CaptionButton");
    QFont captionFont = playlistsButton->font();
    captionFont.setLetterSpacing(QFont::AbsoluteSpacing, 1.2);
    playlistsButton->setFont(captionFont);
    playlistsButton->setCheckable(true);
    playlistsButton->setCursor(Qt::PointingHandCursor);
    playlistsButton->setFocusPolicy(Qt::NoFocus);
    playlistsButton->setToolTip(tr("All playlists"));
    group->addButton(playlistsButton, static_cast<int>(Page::Playlists));
    m_navButtons[static_cast<int>(Page::Playlists)] = playlistsButton;
    playlistsHeader->addWidget(playlistsButton);
    playlistsHeader->addStretch();
    m_newPlaylistButton = MakeIconButton(22, 14, tr("New playlist"));
    m_newPlaylistButton->setAccessibleName(tr("New playlist"));
    connect(m_newPlaylistButton, &QPushButton::clicked, this, [this]() { showNewPlaylistMenu(m_newPlaylistButton); });
    playlistsHeader->addWidget(m_newPlaylistButton);
    playlistsLayout->addLayout(playlistsHeader);

    m_sidebarPlaylistsList = new QListWidget();
    m_sidebarPlaylistsList->setObjectName("SidebarList");
    m_sidebarPlaylistsList->setSelectionMode(QAbstractItemView::NoSelection);
    m_sidebarPlaylistsList->setFocusPolicy(Qt::NoFocus);
    m_sidebarPlaylistsList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_sidebarPlaylistsList->setCursor(Qt::PointingHandCursor);
    m_sidebarPlaylistsList->setIconSize(QSize(20, 20));
    m_sidebarPlaylistsList->setMinimumHeight(32); // one row: with more, a window made 620 px low at once would stop before that
    connect(m_sidebarPlaylistsList, &QListWidget::itemClicked, this, &PlayerWindow::activatePlaylistItem);
    enableTracksMenu(m_sidebarPlaylistsList, /*playlistRows=*/true);

    playlistsLayout->addWidget(m_sidebarPlaylistsList, 1);
    sidebar->addWidget(m_playlistsSection, 1);

    // Stands in for the caption, which is hidden with its section when compact.
    // The caption stays the group's button for the page; this one mirrors it.
    m_railPlaylistsButton = new QPushButton();
    m_railPlaylistsButton->setObjectName("NavButton");
    m_railPlaylistsButton->setToolTip(tr(pageInfo(Page::Playlists).name));
    m_railPlaylistsButton->setAccessibleName(tr(pageInfo(Page::Playlists).name));
    m_railPlaylistsButton->setCheckable(true);
    m_railPlaylistsButton->setIconSize(QSize(16, 16));
    m_railPlaylistsButton->setCursor(Qt::PointingHandCursor);
    m_railPlaylistsButton->setFocusPolicy(Qt::NoFocus);
    m_railPlaylistsButton->hide();
    connect(playlistsButton, &QPushButton::toggled, m_railPlaylistsButton, &QPushButton::setChecked);
    connect(m_railPlaylistsButton, &QPushButton::clicked, this, [this]() {
        showPage(Page::Playlists);
        m_railPlaylistsButton->setChecked(true); // the click unchecks it when the page already shows
    });
    sidebar->addWidget(m_railPlaylistsButton);
    sidebar->addStretch(0); // takes the playlists' room while they're hidden (compact)
    m_sidebarSpacerIndex = sidebar->count() - 1;
}

// The tools, pinned at the bottom: the Tools pages, then Download from link and Open File.
void PlayerWindow::addToolRow(QVBoxLayout* sidebar, QButtonGroup* group)
{
    m_toolRow = new QFrame();
    m_toolRow->setObjectName("ToolRow");
    m_toolRowLayout = new QBoxLayout(QBoxLayout::LeftToRight, m_toolRow);
    m_toolRowLayout->setContentsMargins(0, 10, 0, 0);
    m_toolRowLayout->setSpacing(0);
    auto makeTool = [](const QString& name) {
        auto* button = new QPushButton();
        button->setObjectName("ToolButton");
        button->setFixedSize(36, 34);
        button->setIconSize(QSize(17, 17));
        button->setToolTip(name);
        button->setAccessibleName(name);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        return button;
    };
    for (const PageInfo& info : kPages)
    {
        if (info.place != PagePlace::Tools)
        {
            continue;
        }
        const int index = static_cast<int>(info.page);
        QPushButton* button = makeTool(tr(info.name));
        button->setCheckable(true);
        group->addButton(button, index);
        m_navButtons[index] = button;
        m_toolRowLayout->addWidget(button, 0, Qt::AlignHCenter);
    }
    m_toolRowLayout->addStretch();
    m_downloadLinkButton = makeTool(tr("Download from link..."));
    connect(m_downloadLinkButton, &QPushButton::clicked, this, &PlayerWindow::openLinkDownload);
    m_toolRowLayout->addWidget(m_downloadLinkButton, 0, Qt::AlignHCenter);
    m_openButton = makeTool(tr("Open File..."));
    connect(m_openButton, &QPushButton::clicked, this, &PlayerWindow::openFile);
    m_toolRowLayout->addWidget(m_openButton, 0, Qt::AlignHCenter);
    sidebar->addWidget(m_toolRow);
}

// As an icon rail the window fits small screens: a 1366x768 laptop at 125% scaling is ~1090 px wide.
void PlayerWindow::setSidebarCompact(bool compact)
{
    if (compact == m_sidebarCompact)
    {
        return;
    }
    m_sidebarCompact = compact;
    QVector<QPushButton*> tools;
    for (const PageInfo& info : kPages)
    {
        if (info.place == PagePlace::Library)
        {
            navButton(info.page)->setText(compact ? QString() : QStringLiteral("  ") + tr(info.name));
        }
        else if (info.place == PagePlace::Tools)
        {
            tools << navButton(info.page);
        }
    }
    tools << m_downloadLinkButton << m_openButton;
    m_brandLabel->setText(compact ? QString::fromUtf8("✦") : QString::fromUtf8("✦  DUSKTUNE"));
    m_brandLabel->setAlignment(compact ? Qt::AlignHCenter : Qt::AlignLeft);
    m_brandLabel->setContentsMargins(compact ? 3 : 10, 0, 0, 0); // 3: the letter spacing after the star, so it's centered

    // What goes is hidden before anything new is shown: showing a widget lays the
    // window out right away, and with both in the sidebar it would grow to fit them.
    if (compact)
    {
        m_libraryCaption->hide();
        m_playlistsSection->hide();
    }
    else
    {
        m_railSearchButton->hide();
        m_railPlaylistsButton->hide();
    }
    // Every icon on the rail's center line, and low enough buttons for all of them to fit a 620 px window.
    m_sidebar->setStyleSheet(compact ? QStringLiteral("QPushButton#NavButton { text-align: center; padding: 0; min-height: 30px; max-height: 30px; }")
                                     : QString());
    for (QPushButton* button : std::as_const(tools))
    {
        button->setFixedSize(compact ? 47 : 36, compact ? 32 : 34); // 47: the rail inside its margins and border
    }
    m_toolRowLayout->setDirection(compact ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    m_toolRowLayout->setContentsMargins(0, compact ? 6 : 10, 0, 0);
    m_searchSlot->setContentsMargins(0, compact ? 8 : 18, 0, compact ? 0 : 16);
    m_sidebarLayout->setContentsMargins(12, compact ? 14 : 22, 12, compact ? 6 : 12);
    m_sidebarLayout->setStretch(m_sidebarSpacerIndex, compact ? 1 : 0);
    m_sidebar->setFixedWidth(compact ? 72 : 216);

    // What's typed keeps filtering, so the search box moves to Tracks' header rather than hides.
    const bool searching = m_searchBar->hasFocus();
    if (compact)
    {
        m_tracksSearchSlot->addWidget(m_searchBar, 1);
    }
    else
    {
        m_searchSlot->insertWidget(0, m_searchBar);
    }
    m_searchBar->setMinimumWidth(compact ? 90 : 0);
    m_searchBar->setMaximumWidth(compact ? 260 : QWIDGETSIZE_MAX);
    m_searchBar->show();
    if (searching && m_searchBar->isVisible()) // hidden with Tracks, it would still take the keys: Space must pause
    {
        m_searchBar->setFocus();
    }
    if (compact)
    {
        m_railSearchButton->show();
        m_railPlaylistsButton->setVisible(m_tabs->isTabVisible(static_cast<int>(Page::Playlists)));
    }
    else
    {
        m_libraryCaption->show();
        m_playlistsSection->show();
    }
    updateNavCounts();
}

// Up Next takes room beside the page: the sidebar gives up its labels before the window has to grow.
void PlayerWindow::fitSidebarToWindow()
{
    setSidebarCompact(width() < 1100 || height() < 640 || (m_upNextOpen && width() < 1340));
}

void PlayerWindow::focusSearch()
{
    m_stack->setCurrentIndex(LibraryScreen); // Now Playing has no search box
    if (m_sidebarCompact)
    {
        showPage(Page::Tracks); // where the box is
    }
    m_searchBar->setFocus();
    m_searchBar->selectAll();
}

void PlayerWindow::applySearchFilter(const QString& text)
{
    // The search box is on every page; what it finds is in Tracks.
    if (!text.trimmed().isEmpty() && currentPage() != Page::Tracks)
    {
        showPage(Page::Tracks);
    }
    applyTracksFilter();
}

void PlayerWindow::updateNavCounts()
{
    if (m_navCounts.isEmpty())
    {
        return; // the sidebar isn't built yet
    }
    for (const PageInfo& info : kPages)
    {
        if (QLabel* label = m_navCounts[static_cast<int>(info.page)]; label && info.count)
        {
            const int count = info.count(*this);
            label->setText(QLocale().toString(count));
            label->setVisible(!m_sidebarCompact && navButton(info.page)->isChecked() && count > 0);
        }
    }
}

} // namespace dusktune
