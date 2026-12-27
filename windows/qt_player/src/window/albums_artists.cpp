#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/audiobooks_page.hpp"
#include "dusktune/dialogs/track_list_dialog.hpp"
#include "dusktune/ffmpeg_audio.hpp"
#include "dusktune/widgets/library_views.hpp"

#include <QAction>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace dusktune {

QWidget* PlayerWindow::buildAlbumsTab()
{
    auto* page = new QWidget();
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(28, 24, 28, 0);
    l->setSpacing(0);

    auto* header = new QHBoxLayout();
    header->addLayout(PageTitleBlock(tr("Albums"), &m_albumsSubtitle));
    header->addStretch();
    m_albumSortButton = MakeTextButton(QString(), "SortPill");
    connect(m_albumSortButton, &QPushButton::clicked, this, &PlayerWindow::showAlbumsSortMenu);
    header->addWidget(m_albumSortButton, 0, Qt::AlignVCenter);
    l->addLayout(header);
    l->addSpacing(20);

    // Covers in five columns; a click opens the album in a panel under its row.
    m_albumGrid = new AlbumGrid(m_covers, 5);
    m_albumPanel = new AlbumPanel(m_covers);
    m_albumGrid->setPanel(m_albumPanel);
    m_albumsScroll = MakePageScroll(m_albumGrid);
    l->addWidget(m_albumsScroll, 1);

    auto albumTracks = [this](int index) {
        return index >= 0 && index < m_albums.size() ? m_library.buildQueueFromPaths(m_albums[index].paths)
                                                     : QVector<TrackInfo>();
    };
    connect(m_albumGrid, &AlbumGrid::cardClicked, this, [this](int index) {
        openAlbum(index == m_albumGrid->openIndex() ? -1 : index); // a second click closes it
    });
    connect(m_albumGrid, &AlbumGrid::cardDoubleClicked, this, [this, albumTracks](int index) {
        setQueueAndPlay(albumTracks(index), 0, m_albums.value(index).name);
    });
    connect(m_albumGrid, &AlbumGrid::cardMenuRequested, this, [this](int index, const QPoint& globalPos) {
        showTracksMenu(globalPos, m_albums.value(index).paths, m_albums.value(index).name);
    });
    connect(m_albumPanel, &AlbumPanel::playClicked, this, [this, albumTracks]() {
        const int index = m_albumGrid->openIndex();
        setQueueAndPlay(albumTracks(index), 0, m_albums.value(index).name);
    });
    connect(m_albumPanel, &AlbumPanel::shuffleClicked, this, [this, albumTracks]() {
        const int index = m_albumGrid->openIndex();
        shuffleTracks(albumTracks(index), m_albums.value(index).name);
    });
    connect(m_albumPanel, &AlbumPanel::moreClicked, this, [this](const QPoint& globalPos) {
        const int index = m_albumGrid->openIndex();
        showTracksMenu(globalPos, m_albums.value(index).paths, m_albums.value(index).name);
    });
    connect(m_albumPanel, &AlbumPanel::trackActivated, this, [this, albumTracks](int track) {
        const int index = m_albumGrid->openIndex();
        setQueueAndPlay(albumTracks(index), track, m_albums.value(index).name);
    });
    new QShortcut(QKeySequence(Qt::Key_Escape), page, [this]() { openAlbum(-1); }, Qt::WidgetWithChildrenShortcut);
    return page;
}

QWidget* PlayerWindow::buildArtistsTab()
{
    auto* page = new QWidget();
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);

    auto* listPane = new QFrame();
    listPane->setObjectName("ArtistListPane");
    listPane->setFixedWidth(264);
    auto* listLayout = new QVBoxLayout(listPane);
    listLayout->setContentsMargins(16, 24, 12, 0);
    listLayout->setSpacing(0);
    listLayout->addLayout(PageTitleBlock(tr("Artists"), &m_artistsSubtitle));
    listLayout->addSpacing(14);
    m_artistsList = new QListWidget();
    m_artistsList->setObjectName("ArtistList");
    m_artistsList->setItemDelegate(new ArtistRowDelegate(m_covers, m_artistsList));
    m_artistsList->setUniformItemSizes(true);
    m_artistsList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_artistsList->setMouseTracking(true);
    m_artistsList->setCursor(Qt::PointingHandCursor);
    connect(m_covers, &CoverCache::loaded, m_artistsList->viewport(), qOverload<>(&QWidget::update));
    connect(m_artistsList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (item)
        {
            showArtist(item->data(kGroupNameRole).toString());
        }
    });
    connect(m_artistsList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        setQueueAndPlay(m_library.buildQueueFromPaths(item->data(Qt::UserRole).toStringList()), 0,
                        item->data(kGroupNameRole).toString());
    });
    enableTracksMenu(m_artistsList, /*playlistRows=*/false);
    listLayout->addWidget(m_artistsList, 1);
    row->addWidget(listPane);

    // The selected artist: avatar and totals, most played, albums.
    auto* detail = new QWidget();
    auto* d = new QVBoxLayout(detail);
    d->setContentsMargins(32, 28, 32, 24);
    d->setSpacing(0);
    auto* hero = new QHBoxLayout();
    hero->setSpacing(22);
    m_artistAvatar = new QLabel();
    m_artistAvatar->setFixedSize(112, 112);
    auto* avatarShadow = new QGraphicsDropShadowEffect(m_artistAvatar);
    avatarShadow->setBlurRadius(32);
    avatarShadow->setOffset(0, 12);
    avatarShadow->setColor(QColor(0, 0, 0, 115));
    m_artistAvatar->setGraphicsEffect(avatarShadow);
    hero->addWidget(m_artistAvatar);
    auto* heroText = new QVBoxLayout();
    heroText->setSpacing(4);
    heroText->addStretch();
    m_artistName = new QLabel();
    m_artistName->setObjectName("ArtistName");
    m_artistName->setTextFormat(Qt::PlainText); // tags, whatever they hold
    m_artistName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    heroText->addWidget(m_artistName);
    m_artistMeta = new QLabel();
    m_artistMeta->setObjectName("ArtistMeta");
    m_artistMeta->setTextFormat(Qt::PlainText);
    m_artistMeta->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    heroText->addWidget(m_artistMeta);
    heroText->addSpacing(12);
    auto* heroButtons = new QHBoxLayout();
    heroButtons->setSpacing(8);
    m_artistPlayButton = MakeTextButton(tr("Play all"), "PrimaryButton");
    m_artistShuffleButton = MakeTextButton(tr("Shuffle"));
    heroButtons->addWidget(m_artistPlayButton);
    heroButtons->addWidget(m_artistShuffleButton);
    heroButtons->addStretch();
    heroText->addLayout(heroButtons);
    heroText->addStretch();
    hero->addLayout(heroText, 1);
    d->addLayout(hero);

    d->addSpacing(30);
    m_mostPlayedCaption = MakeCaption(tr("MOST PLAYED"));
    d->addWidget(m_mostPlayedCaption);
    d->addSpacing(6);
    m_mostPlayed = new MostPlayedList(m_covers);
    d->addWidget(m_mostPlayed);
    d->addSpacing(28);
    d->addWidget(MakeCaption(tr("ALBUMS")));
    d->addSpacing(12);
    m_artistAlbums = new AlbumGrid(m_covers, 4);
    d->addWidget(m_artistAlbums);
    d->addStretch(1);
    row->addWidget(MakePageScroll(detail), 1);

    auto artistTracks = [this]() { return m_library.buildQueueFromPaths(m_artistPaths.value(m_selectedArtist)); };
    connect(m_artistPlayButton, &QPushButton::clicked, this, [this, artistTracks]() {
        setQueueAndPlay(artistTracks(), 0, m_selectedArtist);
    });
    connect(m_artistShuffleButton, &QPushButton::clicked, this, [this, artistTracks]() {
        shuffleTracks(artistTracks(), m_selectedArtist);
    });
    connect(m_mostPlayed, &MostPlayedList::trackActivated, this, [this](int index) {
        setQueueAndPlay(m_artistTopTracks, index, m_selectedArtist);
    });
    connect(m_mostPlayed, &MostPlayedList::trackMenuRequested, this, [this](int index, const QPoint& globalPos) {
        const TrackInfo track = m_artistTopTracks.value(index);
        showTracksMenu(globalPos, {track.path}, track.title, [this, path = track.path](QMenu& menu) {
            menu.addAction(tr("Edit This Song..."), this, [this, path]() { openSongEditor(path); });
        });
    });
    // An album card opens that album on the Albums page.
    connect(m_artistAlbums, &AlbumGrid::cardClicked, this, [this](int index) {
        const QString name = m_artistAlbumInfos.value(index).name;
        for (int i = 0; i < m_albums.size(); ++i)
        {
            if (m_albums[i].name == name)
            {
                showPage(Page::Albums);
                openAlbum(i);
                return;
            }
        }
    });
    connect(m_artistAlbums, &AlbumGrid::cardDoubleClicked, this, [this](int index) {
        const AlbumInfo album = m_artistAlbumInfos.value(index);
        setQueueAndPlay(m_library.buildQueueFromPaths(album.paths), 0, album.name);
    });
    connect(m_artistAlbums, &AlbumGrid::cardMenuRequested, this, [this](int index, const QPoint& globalPos) {
        showTracksMenu(globalPos, m_artistAlbumInfos.value(index).paths, m_artistAlbumInfos.value(index).name);
    });
    return page;
}

void PlayerWindow::refreshAlbumsAndArtists()
{
    // Albums
    const QString openName = m_albums.value(m_albumGrid->openIndex()).name;
    m_albums.clear();
    const QMap<QString, QStringList> groups = m_library.albumGroups();
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it)
    {
        AlbumInfo album;
        album.name = it.key();
        album.paths = it.value();
        std::sort(album.paths.begin(), album.paths.end()); // file order, usually track order
        QHash<QString, int> artists;
        for (const QString& path : album.paths)
        {
            const TrackInfo t = m_library.findTrackInfo(path);
            ++artists[t.artist];
            album.year = qMax(album.year, static_cast<int>(t.year));
            album.addedMs = qMax(album.addedMs, t.addedMs);
            album.seconds += t.durationSeconds;
        }
        int most = 0;
        for (auto a = artists.constBegin(); a != artists.constEnd(); ++a)
        {
            if (a.value() > most)
            {
                most = a.value();
                album.artist = a.key();
            }
        }
        m_albums << album;
    }
    std::stable_sort(m_albums.begin(), m_albums.end(), [this](const AlbumInfo& a, const AlbumInfo& b) {
        switch (m_albumSort)
        {
            case 1: return QString::localeAwareCompare(a.name, b.name) < 0;
            case 2:
            {
                const int byArtist = QString::localeAwareCompare(a.artist, b.artist);
                return byArtist != 0 ? byArtist < 0 : a.year < b.year;
            }
            case 3: return a.year > b.year;
            default: return a.addedMs > b.addedMs;
        }
    });
    QVector<AlbumCard> cards;
    int reopen = -1;
    for (int i = 0; i < m_albums.size(); ++i)
    {
        const AlbumInfo& album = m_albums[i];
        QStringList subtitle;
        if (!album.artist.isEmpty())
        {
            subtitle << album.artist;
        }
        if (album.year > 0)
        {
            subtitle << QString::number(album.year);
        }
        cards << AlbumCard{album.name, subtitle.join(QStringLiteral(" · ")), album.paths.value(0)};
        if (!openName.isEmpty() && album.name == openName)
        {
            reopen = i;
        }
    }
    m_albumGrid->setOpenIndex(-1);
    m_albumGrid->setAlbums(cards);
    if (reopen >= 0)
    {
        openAlbum(reopen); // still there after a rescan or a re-sort: keep it open
    }
    m_albumsSubtitle->setText(m_albums.size() == 1 ? tr("1 album") : tr("%1 albums").arg(QLocale().toString(m_albums.size())));
    const QStringList sortNames = {tr("Recently added"), tr("Title"), tr("Artist"), tr("Year")};
    m_albumSortButton->setText(tr("Sort") + QStringLiteral("   ") + sortNames.value(m_albumSort) + QString::fromUtf8("  ▾"));

    // Artists
    m_artistPaths = m_library.artistGroups();
    const QString selected = m_selectedArtist;
    QListWidgetItem* toSelect = nullptr;
    m_artistsList->blockSignals(true);
    m_artistsList->clear();
    for (auto it = m_artistPaths.constBegin(); it != m_artistPaths.constEnd(); ++it)
    {
        QSet<QString> albumNames;
        for (const QString& path : it.value())
        {
            albumNames.insert(m_library.findTrackInfo(path).album);
        }
        const int albums = albumNames.size();
        const int songs = it.value().size();
        auto* item = new QListWidgetItem(it.key());
        item->setData(Qt::UserRole, it.value());
        item->setData(kGroupNameRole, it.key());
        item->setData(kArtistMetaRole, (albums == 1 ? tr("1 album") : tr("%1 albums").arg(albums)) + QStringLiteral(" · ")
                                           + (songs == 1 ? tr("1 song") : tr("%1 songs").arg(songs)));
        item->setToolTip(theme::plainToolTip(it.key()));
        m_artistsList->addItem(item);
        if (it.key() == selected)
        {
            toSelect = item;
        }
    }
    if (!toSelect && m_artistsList->count() > 0)
    {
        toSelect = m_artistsList->item(0);
    }
    m_artistsList->setCurrentItem(toSelect);
    m_artistsList->blockSignals(false);
    showArtist(toSelect ? toSelect->data(kGroupNameRole).toString() : QString());
    m_artistsSubtitle->setText(m_artistPaths.size() == 1 ? tr("1 artist")
                                                         : tr("%1 artists").arg(QLocale().toString(m_artistPaths.size())));
    updateNavCounts();
}

void PlayerWindow::openAlbum(int index)
{
    if (index >= 0 && index < m_albums.size())
    {
        const AlbumInfo& album = m_albums[index];
        QStringList details;
        if (!album.artist.isEmpty())
        {
            details << album.artist;
        }
        if (album.year > 0)
        {
            details << QString::number(album.year);
        }
        const int count = album.paths.size();
        details << (count == 1 ? tr("1 song") : tr("%1 songs").arg(count)) + QStringLiteral(", ")
                       + tr("%1 min").arg(qRound(album.seconds / 60.0));
        m_albumPanel->setAlbum(album.name, details.join(QStringLiteral(" · ")), m_library.buildQueueFromPaths(album.paths));
    }
    m_albumGrid->setOpenIndex(index);
    if (m_albumGrid->openIndex() >= 0)
    {
        m_albumGrid->setFocus(); // Esc closes it
        QTimer::singleShot(0, this, [this]() { m_albumsScroll->ensureWidgetVisible(m_albumPanel, 0, 24); });
    }
}

void PlayerWindow::showAlbumsSortMenu()
{
    const QStringList names = {tr("Recently added"), tr("Title"), tr("Artist"), tr("Year")};
    QMenu menu(this);
    for (int i = 0; i < names.size(); ++i)
    {
        QAction* action = menu.addAction(names[i], this, [this, i]() {
            m_albumSort = i;
            refreshAlbumsAndArtists();
        });
        action->setCheckable(true);
        action->setChecked(i == m_albumSort);
    }
    menu.exec(m_albumSortButton->mapToGlobal(QPoint(0, m_albumSortButton->height() + 4)));
}

void PlayerWindow::showArtist(const QString& name)
{
    m_selectedArtist = name;
    const QVector<TrackInfo> tracks = m_library.buildQueueFromPaths(m_artistPaths.value(name));
    QMap<QString, AlbumInfo> albums;
    QHash<QString, int> genres;
    double seconds = 0.0;
    for (const TrackInfo& t : tracks)
    {
        seconds += t.durationSeconds;
        AlbumInfo& album = albums[t.album];
        album.name = t.album;
        album.year = qMax(album.year, static_cast<int>(t.year));
        album.paths << t.path;
        const QString genre = m_songData->shownGenre(t);
        if (!genre.isEmpty())
        {
            ++genres[genre];
        }
    }
    m_artistAlbumInfos = albums.values();
    std::stable_sort(m_artistAlbumInfos.begin(), m_artistAlbumInfos.end(),
                     [](const AlbumInfo& a, const AlbumInfo& b) { return a.year > b.year; }); // newest first

    // Its two most common genres.
    QVector<QPair<int, QString>> genreCounts;
    for (auto it = genres.constBegin(); it != genres.constEnd(); ++it)
    {
        genreCounts << qMakePair(it.value(), it.key());
    }
    std::sort(genreCounts.begin(), genreCounts.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    QStringList topGenres;
    for (int i = 0; i < qMin(2, static_cast<int>(genreCounts.size())); ++i)
    {
        topGenres << genreCounts[i].second;
    }

    m_artistName->setText(name.isEmpty() ? tr("Unknown Artist") : name);
    m_artistName->setToolTip(theme::plainToolTip(name));
    QStringList meta;
    meta << (albums.size() == 1 ? tr("1 album") : tr("%1 albums").arg(albums.size()))
         << (tracks.size() == 1 ? tr("1 song") : tr("%1 songs").arg(tracks.size()))
         << FormatLongDuration(seconds);
    if (!topGenres.isEmpty())
    {
        meta << topGenres.join(QStringLiteral(", "));
    }
    m_artistMeta->setText(tracks.isEmpty() ? QString() : meta.join(QStringLiteral(" · ")));
    m_artistAvatar->setPixmap(m_covers->cover(QString(), 112, 56, name, theme::Icon::Artist));
    m_artistPlayButton->setEnabled(!tracks.isEmpty());
    m_artistShuffleButton->setEnabled(!tracks.isEmpty());

    // Most played: the top five that have been played at all.
    QVector<RankedTrack> ranked;
    for (const TrackInfo& t : tracks)
    {
        const int plays = m_songData->statsFor(t.path).playCount;
        if (plays > 0)
        {
            ranked << RankedTrack{t, plays};
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const RankedTrack& a, const RankedTrack& b) { return a.plays > b.plays; });
    ranked.resize(qMin(5, static_cast<int>(ranked.size())));
    m_artistTopTracks.clear();
    for (const RankedTrack& r : ranked)
    {
        m_artistTopTracks << r.track;
    }
    m_mostPlayed->setTracks(ranked);
    m_mostPlayed->setVisible(!ranked.isEmpty());
    m_mostPlayedCaption->setVisible(!ranked.isEmpty());

    QVector<AlbumCard> cards;
    for (const AlbumInfo& album : m_artistAlbumInfos)
    {
        cards << AlbumCard{album.name.isEmpty() ? tr("Unknown Album") : album.name,
                           album.year > 0 ? QString::number(album.year) : QString(), album.paths.value(0)};
    }
    m_artistAlbums->setAlbums(cards);
    updatePlayingMarks();
}

void PlayerWindow::openGroupTracks(const QString& title, const QStringList& paths)
{
    QVector<TrackInfo> subset = m_library.buildQueueFromPaths(paths);

    TrackListDialog dialog(title, subset, this);
    if (dialog.exec() == QDialog::Accepted && !dialog.chosenPath().isEmpty())
    {
        int idx = 0;
        for (int i = 0; i < subset.size(); ++i)
        {
            if (subset[i].path == dialog.chosenPath())
            {
                idx = i;
                break;
            }
        }
        setQueueAndPlay(subset, idx, title);
    }
}

void PlayerWindow::updatePlayingMarks()
{
    const QString path = shownPath();
    if (m_tracksDelegate)
    {
        m_tracksDelegate->setPlayingPath(path);
    }
    if (m_albumPanel)
    {
        m_albumPanel->setPlayingPath(path);
    }
    if (m_mostPlayed)
    {
        m_mostPlayed->setPlayingPath(path);
    }
    if (m_radioPage)
    {
        m_radioPage->setPlayingUrl(IsStreamUrl(path) ? path : QString());
    }
    if (m_audiobooksPage)
    {
        m_audiobooksPage->setPlayingPath(path);
    }
}

} // namespace dusktune
