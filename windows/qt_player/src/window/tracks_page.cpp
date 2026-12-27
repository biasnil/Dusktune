#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/widgets/clickable_widget.hpp"
#include "dusktune/widgets/library_views.hpp"
#include "dusktune/widgets/tracks_table.hpp"

#include <QAction>
#include <QButtonGroup>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace dusktune {

namespace {

// What a Tracks row is filed under for the A-Z index, in the sort column.
QString TracksSortText(const TracksTable* table, int row, int column)
{
    using namespace tracks_column;
    return table->tracks()->textAt(row, column == Number ? Artist : column);
}

bool SortsByText(int column)
{
    using namespace tracks_column;
    return column == Number || column == Title || column == Album || column == Genre || column == Artist;
}

} // namespace

QWidget* PlayerWindow::buildTracksTab()
{
    auto* page = new QWidget();
    m_tracksPage = page;
    page->installEventFilter(this); // keeps the floating selection bar and A-Z index in place
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(28, 24, 28, 0);
    l->setSpacing(0);

    addTracksHeader(l);
    addScanBar(l);
    addTracksFilters(l);

    buildTracksTable();
    QWidget* empty = buildEmptyLibrary();
    m_tracksStack = new QStackedWidget();
    m_tracksStack->addWidget(m_tracksTable); // 0
    m_tracksStack->addWidget(empty);         // 1
    l->addWidget(m_tracksStack, 1);
    addTracksOverlays(page);

    m_genreFilterButton->setText(tr("Genre") + QString::fromUtf8("  ▾"));
    m_yearFilterButton->setText(tr("Year") + QString::fromUtf8("  ▾"));
    return page;
}

// Title and counts; Shuffle all / Play.
void PlayerWindow::addTracksHeader(QVBoxLayout* page)
{
    auto* header = new QHBoxLayout();
    header->setSpacing(8);
    header->addLayout(PageTitleBlock(tr("Tracks"), &m_tracksSubtitle));
    header->addStretch();
    m_tracksSearchSlot = new QHBoxLayout(); // the search box, while the sidebar is too narrow for it
    m_tracksSearchSlot->addStretch();
    header->addLayout(m_tracksSearchSlot, 1);
    m_shuffleAllButton = MakeTextButton(tr("Shuffle all"));
    connect(m_shuffleAllButton, &QPushButton::clicked, this, [this]() { shuffleTracks(visibleTracks(), tr("Tracks")); });
    header->addWidget(m_shuffleAllButton, 0, Qt::AlignVCenter);
    m_playAllButton = MakeTextButton(tr("Play"), "PrimaryButton");
    connect(m_playAllButton, &QPushButton::clicked, this, [this]() { setQueueAndPlay(visibleTracks(), 0, tr("Tracks")); });
    header->addWidget(m_playAllButton, 0, Qt::AlignVCenter);
    page->addLayout(header);
}

// Only shown while a scan is running.
void PlayerWindow::addScanBar(QVBoxLayout* page)
{
    m_scanBar = new QWidget();
    auto* scanLayout = new QHBoxLayout(m_scanBar);
    scanLayout->setContentsMargins(0, 14, 0, 0);
    scanLayout->setSpacing(12);
    m_scanLabel = new QLabel(tr("Loading library…"));
    m_scanLabel->setObjectName("ScanLabel");
    scanLayout->addWidget(m_scanLabel);
    m_scanProgress = new QProgressBar();
    m_scanProgress->setTextVisible(false);
    scanLayout->addWidget(m_scanProgress, 1);
    m_scanPercentLabel = new QLabel();
    m_scanPercentLabel->setObjectName("ScanLabel");
    scanLayout->addWidget(m_scanPercentLabel);
    m_scanBar->hide();
    page->addWidget(m_scanBar);
}

// All / Loved / Never played / Recently added | Genre, Year; the order on the right.
void PlayerWindow::addTracksFilters(QVBoxLayout* page)
{
    m_filterRow = new QWidget();
    auto* filters = new QHBoxLayout(m_filterRow);
    filters->setContentsMargins(0, 18, 0, 10);
    filters->setSpacing(6);
    m_filterGroup = new QButtonGroup(this);
    m_filterGroup->setExclusive(true);
    const QStringList filterNames = {tr("All"), tr("Loved"), tr("Never played"), tr("Recently added")};
    for (int i = 0; i < filterNames.size(); ++i)
    {
        QPushButton* pill = MakeTextButton(filterNames[i], "FilterPill");
        pill->setCheckable(true);
        pill->setChecked(i == 0);
        m_filterGroup->addButton(pill, i);
        filters->addWidget(pill);
    }
    connect(m_filterGroup, &QButtonGroup::idClicked, this, [this](int id) {
        m_tracksFilter = static_cast<TracksFilter>(id);
        applyTracksFilter();
    });
    auto* divider = new QFrame();
    divider->setObjectName("VDivider");
    divider->setFixedHeight(16);
    filters->addSpacing(4);
    filters->addWidget(divider);
    filters->addSpacing(4);
    m_genreFilterButton = MakeTextButton(QString(), "FilterPill");
    m_genreFilterButton->setCheckable(true); // filled while a genre is picked
    connect(m_genreFilterButton, &QPushButton::clicked, this, [this]() { showTracksValueFilterMenu(true); });
    filters->addWidget(m_genreFilterButton);
    m_yearFilterButton = MakeTextButton(QString(), "FilterPill");
    m_yearFilterButton->setCheckable(true);
    connect(m_yearFilterButton, &QPushButton::clicked, this, [this]() { showTracksValueFilterMenu(false); });
    filters->addWidget(m_yearFilterButton);
    filters->addStretch();
    auto* sortArea = new ClickableWidget();
    sortArea->setCursor(Qt::PointingHandCursor);
    sortArea->setToolTip(tr("Change the order"));
    auto* sortLayout = new QHBoxLayout(sortArea);
    sortLayout->setContentsMargins(0, 0, 0, 0);
    m_sortLabel = new QLabel();
    m_sortLabel->setObjectName("PageSubtitle");
    m_sortLabel->setTextFormat(Qt::RichText);
    sortLayout->addWidget(m_sortLabel);
    connect(sortArea, &ClickableWidget::clicked, this, [this, sortArea]() {
        showTracksSortMenu(sortArea->mapToGlobal(QPoint(0, sortArea->height() + 4)));
    });
    filters->addWidget(sortArea);
    page->addWidget(m_filterRow);
}

// # | Title (cover, title over artist) | Album | Genre | Year | Plays | Time | heart.
void PlayerWindow::buildTracksTable()
{
    using namespace tracks_column;
    m_tracksTable = new TracksTable();
    m_tracksTable->setObjectName("TracksTable");
    const QStringList headers = {QStringLiteral("#"), tr("Title"), tr("Album"), tr("Genre"), tr("Year"),
                                 tr("Plays"), tr("Time"), QString(), tr("Artist"), tr("Added")};
    QStringList captions;
    for (const QString& header : headers)
    {
        captions << header.toUpper();
    }
    m_tracksTable->tracks()->setHeaders(captions);
    {
        QHeaderView* tableHeader = m_tracksTable->horizontalHeader();
        tableHeader->setSectionResizeMode(QHeaderView::Fixed); // fitTracksColumns() sizes them
        tableHeader->setStretchLastSection(false);
        tableHeader->setMinimumSectionSize(20);
        tableHeader->setFixedHeight(32);
        tableHeader->setHighlightSections(false);
        tableHeader->setSectionHidden(Artist, true); // there to sort by
        tableHeader->setSectionHidden(Added, true);
        QFont headerFont = tableHeader->font();
        headerFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.8);
        tableHeader->setFont(headerFont);
    }
    m_tracksTable->verticalHeader()->hide();
    m_tracksTable->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    m_tracksTable->verticalHeader()->setDefaultSectionSize(46);
    m_tracksTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tracksTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tracksTable->setSelectionMode(QAbstractItemView::ExtendedSelection); // Ctrl/Shift-click several to queue them
    m_tracksTable->setShowGrid(false); // the delegate draws the row lines
    m_tracksTable->setWordWrap(false);
    m_tracksTable->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tracksTable->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_tracksTable->tracks()->isLoved = [this](const QString& path) { return m_songData->isLoved(path); };
    m_tracksTable->tracks()->playCount = [this](const QString& path) { return m_songData->statsFor(path).playCount; };
    m_tracksTable->setSortingEnabled(true);
    m_tracksTable->sortByColumn(Artist, Qt::AscendingOrder);
    m_tracksDelegate = new TracksTableDelegate(m_tracksTable, m_covers);
    m_tracksDelegate->isLoved = [this](const QString& path) { return m_songData->isLoved(path); };
    m_tracksDelegate->playCount = [this](const QString& path) { return m_songData->statsFor(path).playCount; };
    m_tracksTable->setItemDelegate(m_tracksDelegate);
    connect(m_covers, &CoverCache::loaded, m_tracksTable->viewport(), qOverload<>(&QWidget::update));
    m_tracksTable->viewport()->installEventFilter(this); // its width sets the columns'
    connect(m_tracksTable->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this, [this](int column) {
        if (column == tracks_column::Number)
        {
            QTimer::singleShot(0, this, [this]() { sortTracksBy(tracks_column::Artist); }); // "#" means the usual order
            return;
        }
        updateSortLabel();
        updateAlphabetIndex();
    });

    connect(m_tracksTable, &QTableView::doubleClicked, this, [this](const QModelIndex& index) { playTracksTableRow(index.row()); });
    m_tracksTable->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tracksTable, &QTableView::customContextMenuRequested, this, &PlayerWindow::showTrackContextMenu);
    connect(m_tracksTable->selectionModel(), &QItemSelectionModel::selectionChanged, this, &PlayerWindow::updateSelectionBar);
    connect(m_tracksTable->verticalScrollBar(), &QScrollBar::valueChanged, this, &PlayerWindow::updateAlphabetIndex);
    new QShortcut(QKeySequence(Qt::Key_Escape), m_tracksTable, [this]() { m_tracksTable->clearSelection(); },
                  Qt::WidgetShortcut);
}

// How to add some songs, while there are none.
QWidget* PlayerWindow::buildEmptyLibrary()
{
    auto* empty = new QWidget();
    auto* emptyOuter = new QVBoxLayout(empty);
    emptyOuter->setContentsMargins(0, 0, 0, 80); // a little above the middle
    emptyOuter->addStretch(1);
    auto* block = new QWidget();
    block->setMaximumWidth(440);
    auto* b = new QVBoxLayout(block);
    b->setContentsMargins(0, 0, 0, 0);
    b->setSpacing(14);
    m_emptyTile = new QLabel();
    m_emptyTile->setObjectName("EmptyTile");
    m_emptyTile->setFixedSize(60, 60);
    m_emptyTile->setAlignment(Qt::AlignCenter);
    b->addWidget(m_emptyTile);
    auto* emptyTitle = new QLabel(tr("Your library is empty"));
    emptyTitle->setObjectName("EmptyTitle");
    b->addWidget(emptyTitle);
    auto* emptyBody = new QLabel(QStringLiteral("<p style=\"line-height:160%\">%1</p>").arg(
        tr("Add a folder of music and Dusktune reads its tags into Tracks, Albums and Artists. "
           "You can also drop music files or folders onto this window.").toHtmlEscaped()));
    emptyBody->setObjectName("EmptyBody");
    emptyBody->setWordWrap(true);
    b->addWidget(emptyBody);
    auto* emptyButtons = new QHBoxLayout();
    emptyButtons->setSpacing(8);
    m_emptyAddFolderButton = MakeTextButton(tr("Add Folder..."), "PrimaryButton");
    connect(m_emptyAddFolderButton, &QPushButton::clicked, this, &PlayerWindow::addFolder);
    emptyButtons->addWidget(m_emptyAddFolderButton);
    m_emptyOpenFileButton = MakeTextButton(tr("Open File..."));
    connect(m_emptyOpenFileButton, &QPushButton::clicked, this, &PlayerWindow::openFile);
    emptyButtons->addWidget(m_emptyOpenFileButton);
    emptyButtons->addStretch();
    b->addLayout(emptyButtons);
    auto* podcastHint = new QLabel(tr("Podcasts go in their own folder: tick Podcast for it in Folders."));
    podcastHint->setObjectName("PageSubtitle");
    podcastHint->setWordWrap(true);
    b->addWidget(podcastHint);
    emptyOuter->addWidget(block);
    emptyOuter->addStretch(1);
    return empty;
}

// The A-Z index and, while rows are selected, the action bar.
void PlayerWindow::addTracksOverlays(QWidget* page)
{
    m_alphabetIndex = new AlphabetIndex(page);
    connect(m_alphabetIndex, &AlphabetIndex::letterClicked, this, &PlayerWindow::jumpToLetter);
    m_selectionBar = new SelectionActionBar(page);
    m_selectionBar->hide();
    connect(m_selectionBar, &SelectionActionBar::playNextClicked, this, [this]() { playNextTracks(selectedTracks()); });
    connect(m_selectionBar, &SelectionActionBar::addToQueueClicked, this, [this]() { addTracksToQueue(selectedTracks()); });
    connect(m_selectionBar, &SelectionActionBar::addToPlaylistClicked, this, [this](const QPoint& globalPos) {
        QMenu menu(this);
        addToPlaylistMenu(menu, selectedTracks()); // adds "Add to Playlist >": its submenu is the one to show
        if (QMenu* playlists = menu.actions().isEmpty() ? nullptr : menu.actions().first()->menu())
        {
            playlists->exec(globalPos);
        }
    });
    connect(m_selectionBar, &SelectionActionBar::editTagsClicked, this, [this]() { openManualTagDialog(); });
    connect(m_selectionBar, &SelectionActionBar::changeCoverClicked, this, [this]() { openChangeCoverDialog(); });
    connect(m_selectionBar, &SelectionActionBar::clearClicked, this, [this]() { m_tracksTable->clearSelection(); });
}

void PlayerWindow::refreshTracksTable()
{
    QVector<TracksModel::Row> rows;
    rows.reserve(m_library.tracks().size());
    for (const TrackInfo& t : m_library.tracks())
    {
        TracksModel::Row row;
        row.track = t;
        row.title = t.title.isEmpty() ? QFileInfo(t.path).completeBaseName() : t.title;
        // The file's genre, or the detected one if it's empty or a YouTube category like "Music".
        row.genre = m_songData->shownGenre(t);
        if (!row.genre.isEmpty() && row.genre != t.genre)
        {
            row.genreTip = t.genre.trimmed().isEmpty() ? tr("Detected by Dusktune (the file has no genre)")
                                                       : tr("Detected by Dusktune (the file says \"%1\")").arg(t.genre);
        }
        rows << row;
    }
    m_tracksTable->tracks()->setRows(rows);
    fitTracksColumns();

    applyTracksFilter(); // "Recently added" and the like depend on the songs
    updateSortLabel();
    updateTracksHeader();
    updateNavCounts();
}

void PlayerWindow::fitTracksColumns()
{
    using namespace tracks_column;
    const int width = m_tracksTable->viewport()->width();
    if (width < 300)
    {
        return;
    }
    // The fixed columns, each with its share of the 12 px gaps (and the 10 px
    // at the table's two ends) included; Title and Album split the rest 2.3 : 1.5.
    const int fixed[][2] = {{Number, 46}, {Genre, 116}, {Year, 56}, {Plays, 56}, {Time, 72}, {Loved, 40}};
    QHeaderView* header = m_tracksTable->horizontalHeader();
    QFont captionFont = header->font(); // as the stylesheet draws the captions
    captionFont.setPixelSize(10);
    captionFont.setWeight(QFont::Medium);
    const QFontMetrics captionMetrics(captionFont);
    int used = 0;
    for (const auto& column : fixed)
    {
        // A longer translated caption widens its column.
        const QString caption = m_tracksTable->tracks()->headerData(column[0], Qt::Horizontal, Qt::DisplayRole).toString();
        const int columnWidth = qMax(column[1], captionMetrics.horizontalAdvance(caption) + 14);
        header->resizeSection(column[0], columnWidth);
        used += columnWidth;
    }
    const int rest = qMax(160, width - used);
    const int title = rest * 23 / 38;
    header->resizeSection(Title, title);
    header->resizeSection(Album, rest - title);
}

void PlayerWindow::applyTracksFilter()
{
    TracksModel::Filter filter;
    filter.text = m_searchBar->text();
    filter.genre = m_genreFilter;
    filter.year = m_yearFilter;
    // The filter pills are the built-in smart playlists of the same names.
    QString smartId;
    switch (m_tracksFilter)
    {
        case TracksFilter::All:           break;
        case TracksFilter::Loved:         smartId = QStringLiteral("builtin:loved"); break;
        case TracksFilter::NeverPlayed:   smartId = QStringLiteral("builtin:never-played"); break;
        case TracksFilter::RecentlyAdded: smartId = QStringLiteral("builtin:recently-added"); break;
    }
    if (const SmartPlaylist* playlist = smartId.isEmpty() ? nullptr : smartPlaylist(smartId))
    {
        filter.onlyPaths.emplace();
        for (const TrackInfo& t : smartPlaylistTracks(*playlist))
        {
            filter.onlyPaths->insert(t.path);
        }
    }
    m_tracksTable->tracks()->setFilter(filter);
    updateAlphabetIndex();
    updateSelectionBar(); // songs filtered out aren't selected any more
}

void PlayerWindow::updateTracksHeader()
{
    const QVector<TrackInfo>& tracks = m_library.tracks();
    const bool scanning = m_scanThread != nullptr;
    if (tracks.isEmpty())
    {
        m_tracksSubtitle->setText(scanning ? tr("Reading tags…") : tr("No songs yet"));
    }
    else
    {
        double seconds = 0.0;
        for (const TrackInfo& t : tracks)
        {
            seconds += t.durationSeconds;
        }
        const QString count = tracks.size() == 1 ? tr("1 song") : tr("%1 songs").arg(QLocale().toString(tracks.size()));
        m_tracksSubtitle->setText(count + QStringLiteral(" · ") + FormatLongDuration(seconds));
    }
    // While the first scan reads tags: the table's header over placeholder rows.
    const bool empty = tracks.isEmpty() && !scanning;
    m_tracksStack->setCurrentIndex(empty ? 1 : 0);
    m_filterRow->setVisible(!tracks.isEmpty());
    m_shuffleAllButton->setVisible(!tracks.isEmpty());
    m_playAllButton->setVisible(!tracks.isEmpty());
    m_tracksDelegate->setSkeleton(scanning && tracks.isEmpty());
    updateAlphabetIndex();
}

void PlayerWindow::updateSelectionBar()
{
    const int count = m_tracksTable->selectionModel()->selectedRows().size();
    if (count == 0)
    {
        m_selectionBar->hide();
        return;
    }
    m_selectionBar->setCount(count);
    m_selectionBar->show();
    layoutTracksOverlays();
}

void PlayerWindow::layoutTracksOverlays()
{
    if (!m_tracksPage || !m_selectionBar)
    {
        return;
    }
    // The A-Z strip just inside the page's right edge, from under the table header.
    const QRect stack = m_tracksStack->geometry();
    m_alphabetIndex->move(m_tracksPage->width() - 6 - m_alphabetIndex->width(), stack.top() + 32 + 6);
    updateAlphabetIndex();
    if (m_selectionBar->isVisible())
    {
        m_selectionBar->adjustSize();
        // Against the page's left edge when it's too narrow for the bar (Up Next open).
        const int left = qBound(8, m_tracksPage->width() - m_selectionBar->width() - 8, 28);
        m_selectionBar->move(left, m_tracksPage->height() - m_selectionBar->height() - 14);
        m_selectionBar->raise();
    }
}

void PlayerWindow::sortTracksBy(int column)
{
    using namespace tracks_column;
    // Counts and dates read best biggest / newest first.
    const bool descending = column == Plays || column == Added || column == Loved;
    m_tracksTable->sortByColumn(column, descending ? Qt::DescendingOrder : Qt::AscendingOrder);
    // (No sortIndicatorChanged when it was already sorted this way.)
    updateSortLabel();
    updateAlphabetIndex();
}

void PlayerWindow::updateSortLabel()
{
    using namespace tracks_column;
    QString name;
    switch (m_tracksTable->horizontalHeader()->sortIndicatorSection())
    {
        case Title:  name = tr("Title"); break;
        case Album:  name = tr("Album"); break;
        case Genre:  name = tr("Genre"); break;
        case Year:   name = tr("Year"); break;
        case Plays:  name = tr("Plays"); break;
        case Time:   name = tr("Length"); break;
        case Loved:  name = tr("Loved"); break;
        case Added:  name = tr("Recently added"); break;
        default:     name = tr("Artist"); break;
    }
    const QColor value = theme::tokens(m_darkMode).textStrong;
    m_sortLabel->setText(tr("Sorted by %1").arg(
        QStringLiteral("<span style=\"color:%1\">%2</span>").arg(value.name(), name.toHtmlEscaped())));
}

void PlayerWindow::showTracksSortMenu(const QPoint& globalPos)
{
    using namespace tracks_column;
    const QList<QPair<QString, int>> options = {
        {tr("Artist"), Artist}, {tr("Title"), Title},       {tr("Album"), Album},
        {tr("Genre"), Genre},   {tr("Year"), Year},         {tr("Most played"), Plays},
        {tr("Recently added"), Added}, {tr("Length"), Time},
    };
    int current = m_tracksTable->horizontalHeader()->sortIndicatorSection();
    if (current == Number)
    {
        current = Artist;
    }
    QMenu menu(this);
    for (const auto& [name, column] : options)
    {
        QAction* action = menu.addAction(name, this, [this, column = column]() { sortTracksBy(column); });
        action->setCheckable(true);
        action->setChecked(column == current);
    }
    menu.exec(globalPos);
}

void PlayerWindow::showTracksValueFilterMenu(bool genre)
{
    using namespace tracks_column;
    QPushButton* button = genre ? m_genreFilterButton : m_yearFilterButton;
    QStringList values = m_tracksTable->tracks()->values(genre ? Genre : Year).values();
    if (genre)
    {
        std::sort(values.begin(), values.end(), [](const QString& a, const QString& b) { return QString::localeAwareCompare(a, b) < 0; });
    }
    else
    {
        std::sort(values.begin(), values.end(), [](const QString& a, const QString& b) { return a.toInt() > b.toInt(); });
    }

    auto choose = [this, genre](const QString& value) {
        if (genre)
        {
            m_genreFilter = value;
        }
        else
        {
            m_yearFilter = value.toInt();
        }
        applyTracksFilter();
    };
    const QString current = genre ? m_genreFilter : (m_yearFilter > 0 ? QString::number(m_yearFilter) : QString());
    QMenu menu(this);
    QAction* all = menu.addAction(genre ? tr("All genres") : tr("All years"), this, [choose]() { choose(QString()); });
    all->setCheckable(true);
    all->setChecked(current.isEmpty());
    menu.addSeparator();
    for (const QString& value : values)
    {
        QAction* action = menu.addAction(value, this, [choose, value]() { choose(value); });
        action->setCheckable(true);
        action->setChecked(value == current);
    }
    menu.exec(button->mapToGlobal(QPoint(0, button->height() + 4)));

    // The button shows the choice, filled while there is one.
    m_genreFilterButton->setText((m_genreFilter.isEmpty() ? tr("Genre") : m_genreFilter) + QString::fromUtf8("  ▾"));
    m_genreFilterButton->setChecked(!m_genreFilter.isEmpty());
    m_yearFilterButton->setText((m_yearFilter > 0 ? QString::number(m_yearFilter) : tr("Year")) + QString::fromUtf8("  ▾"));
    m_yearFilterButton->setChecked(m_yearFilter > 0);
}

void PlayerWindow::updateAlphabetIndex()
{
    if (!m_alphabetIndex)
    {
        return;
    }
    const int column = m_tracksTable->horizontalHeader()->sortIndicatorSection();
    // Letters only mean something while the list is in alphabetical order.
    const bool show = SortsByText(column) && !m_library.tracks().isEmpty() && m_tracksStack->currentIndex() == 0
        && m_tracksStack->height() > m_alphabetIndex->height() + 60;
    m_alphabetIndex->setVisible(show);
    if (!show)
    {
        return;
    }
    const int row = m_tracksTable->rowAt(0);
    if (row >= 0)
    {
        m_alphabetIndex->setCurrent(AlphabetIndex::letterOf(TracksSortText(m_tracksTable, row, column)));
    }
}

void PlayerWindow::jumpToLetter(QChar letter)
{
    const int column = m_tracksTable->horizontalHeader()->sortIndicatorSection();
    const bool descending = m_tracksTable->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder;
    int target = -1;
    int nearest = -1; // nothing under that letter: the first one past it
    for (int row = 0; row < m_tracksTable->rowCount() && target < 0; ++row)
    {
        const QChar rowLetter = AlphabetIndex::letterOf(TracksSortText(m_tracksTable, row, column));
        if (rowLetter == letter)
        {
            target = row;
        }
        else if (nearest < 0 && (descending ? rowLetter < letter : rowLetter > letter))
        {
            nearest = row;
        }
    }
    if (target < 0)
    {
        target = nearest;
    }
    if (target >= 0)
    {
        m_tracksTable->scrollTo(m_tracksTable->model()->index(target, tracks_column::Title), QAbstractItemView::PositionAtTop);
    }
}

QString PlayerWindow::tracksRowPath(int row) const
{
    return m_tracksTable->tracks()->pathAt(row);
}

QVector<TrackInfo> PlayerWindow::visibleTracks() const
{
    QVector<TrackInfo> tracks;
    tracks.reserve(m_tracksTable->rowCount());
    for (int row = 0; row < m_tracksTable->rowCount(); ++row)
    {
        tracks << m_library.findTrackInfo(tracksRowPath(row));
    }
    return tracks;
}

QVector<TrackInfo> PlayerWindow::selectedTracks() const
{
    QVector<int> rows;
    for (const QModelIndex& index : m_tracksTable->selectionModel()->selectedRows())
    {
        rows << index.row();
    }
    std::sort(rows.begin(), rows.end()); // rows are already in on-screen (sorted) order
    QVector<TrackInfo> tracks;
    for (int row : rows)
    {
        tracks << m_library.findTrackInfo(tracksRowPath(row));
    }
    return tracks;
}

QString PlayerWindow::selectedTrackPath() const
{
    return tracksRowPath(m_tracksTable->currentIndex().row());
}

void PlayerWindow::playTracksTableRow(int row)
{
    // Every row as shown and sorted, so Next/Previous follow what's on screen.
    setQueueAndPlay(visibleTracks(), row, tr("Tracks"));
}

void PlayerWindow::shuffleTracks(const QVector<TrackInfo>& tracks, const QString& context)
{
    if (tracks.isEmpty())
    {
        return;
    }
    if (syncSendsButtons())
    {
        // The shuffle button is the phone's now, which plays a sent list as it comes.
        QVector<TrackInfo> mixed = tracks;
        std::shuffle(mixed.begin(), mixed.end(), *QRandomGenerator::global());
        setQueueAndPlay(mixed, 0, context);
        return;
    }
    m_queue.setInOrder(false); // the book playing gives way
    if (m_queue.shuffleMode() == ShuffleMode::Off)
    {
        cycleShuffleMode(); // Off -> Random
    }
    setQueueAndPlay(tracks, static_cast<int>(QRandomGenerator::global()->bounded(static_cast<int>(tracks.size()))), context);
}

} // namespace dusktune
