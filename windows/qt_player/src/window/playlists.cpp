#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/dialogs/create_playlist_dialog.hpp"
#include "dusktune/dialogs/playlist_edit_dialog.hpp"
#include "dusktune/dialogs/smart_playlist_dialog.hpp"
#include "dusktune/dialogs/track_list_dialog.hpp"
#include "dusktune/m3u.hpp"
#include "dusktune/track_metadata.hpp"
#include "dusktune/warnings.hpp"
#include "dusktune/widgets/card_list_widget.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStandardPaths>
#include <QUuid>
#include <QVBoxLayout>

// Playlists, smart playlists, .m3u
namespace dusktune {

namespace {

constexpr int kNewCardRole = Qt::UserRole + 3; // the Playlists tab's "+ New" cards

// Up to four different covers as a 2x2 mosaic, fewer: just the first; null without any. For a worker thread.
QImage PlaylistMosaic(const QStringList& paths, int px)
{
    QVector<QByteArray> covers;
    for (const QString& path : paths)
    {
        const QByteArray cover = ReadCoverArt(path);
        if (!cover.isEmpty() && !covers.contains(cover))
        {
            covers << cover;
        }
        if (covers.size() == 4)
        {
            break;
        }
    }
    if (covers.isEmpty())
    {
        return QImage();
    }
    QImage mosaic(px, px, QImage::Format_ARGB32_Premultiplied);
    mosaic.fill(Qt::transparent);
    QPainter p(&mosaic);
    const int count = covers.size() < 4 ? 1 : 4;
    const int side = count == 1 ? px : px / 2;
    for (int i = 0; i < count; ++i)
    {
        const QImage cover = QImage::fromData(covers[i]);
        if (!cover.isNull())
        {
            const QImage scaled = cover.scaled(side, side, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            p.drawImage(QPoint((i % 2) * side, (i / 2) * side), scaled,
                        QRect((scaled.width() - side) / 2, (scaled.height() - side) / 2, side, side));
        }
    }
    return mosaic;
}

} // namespace

QWidget* PlayerWindow::buildPlaylistsTab()
{
    // The user's own playlists as cards, then the smart ones, on one scrolling page.
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* page = new QWidget();
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(0, 0, 8, 16);

    auto heading = [](const QString& text) {
        auto* label = new QLabel(text);
        label->setObjectName("SectionHeading");
        return label;
    };

    l->addWidget(heading(tr("Your Playlists")));
    m_playlistsList = new CardListWidget(QSize(150, 150), QSize(176, 214));
    l->addWidget(m_playlistsList);
    l->addSpacing(12);
    l->addWidget(heading(tr("Smart Playlists")));
    m_smartPlaylistsList = new CardListWidget(QSize(72, 72), QSize(140, 150));
    l->addWidget(m_smartPlaylistsList);
    l->addStretch();

    for (QListWidget* list : {m_playlistsList, m_smartPlaylistsList})
    {
        connect(list, &QListWidget::itemDoubleClicked, this, &PlayerWindow::activatePlaylistItem);
        // The "New" cards open their menu on a single click.
        connect(list, &QListWidget::itemClicked, this, [this, list](QListWidgetItem* item) {
            if (!item->data(kNewCardRole).toBool())
            {
                return;
            }
            list->clearSelection();
            if (list == m_smartPlaylistsList)
            {
                editSmartPlaylist(QString());
            }
            else
            {
                showNewPlaylistMenu(list->viewport(), list->visualItemRect(item).bottomLeft());
            }
        });
        enableTracksMenu(list, /*playlistRows=*/true);
    }

    scroll->setWidget(page);
    return scroll;
}

void PlayerWindow::refreshPlaylistsList()
{
    // Rows: Qt::UserRole = the regular playlist's index (-1 for a smart one),
    // kSmartIdRole = the smart playlist's id, kNewCardRole = a "+ New" card.
    const theme::Tokens& t = theme::tokens(m_darkMode);
    auto countText = [this](int count) { return count == 1 ? tr("1 song") : tr("%1 songs").arg(count); };
    // The "+ New" card's picture: an outlined square with a plus.
    auto newCardIcon = [&t](int size) {
        constexpr qreal kDpr = 2.0;
        QPixmap pixmap(qRound(size * kDpr), qRound(size * kDpr));
        pixmap.setDevicePixelRatio(kDpr);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(t.border, 1.5, Qt::DashLine));
        p.setBrush(t.surface);
        p.drawRoundedRect(QRectF(1, 1, size - 2, size - 2), 12, 12);
        const int plus = size / 3;
        p.drawPixmap((size - plus) / 2, (size - plus) / 2, theme::icon(theme::Icon::Plus, t.muted).pixmap(plus, plus));
        return QIcon(pixmap);
    };

    syncLibraryChanged();
    m_playlistsList->clear();
    m_smartPlaylistsList->clear();
    m_sidebarPlaylistsList->clear();

    // The user's own playlists.
    const QVector<PlaylistData>& playlists = m_library.playlists();
    for (int i = 0; i < playlists.size(); ++i)
    {
        const PlaylistData& pl = playlists[i];
        auto* item = new QListWidgetItem(QIcon(playlistArt(pl, 150)), pl.name + '\n' + countText(pl.trackPaths.size()));
        item->setData(Qt::UserRole, i);
        item->setToolTip(theme::plainToolTip(pl.name));
        m_playlistsList->addCard(item);

        auto* sidebarItem = new QListWidgetItem(QIcon(theme::roundedPixmap(playlistArt(pl, 20), 4)), pl.name);
        sidebarItem->setData(Qt::UserRole, i);
        sidebarItem->setToolTip(countText(pl.trackPaths.size()));
        m_sidebarPlaylistsList->addItem(sidebarItem);
    }
    auto* newPlaylist = new QListWidgetItem(newCardIcon(150), tr("New Playlist"));
    newPlaylist->setData(Qt::UserRole, -1);
    newPlaylist->setData(kNewCardRole, true);
    m_playlistsList->addCard(newPlaylist);

    // Smart playlists: the built-in ones (Playlists tab only), then the user's (both lists).
    QVector<const SmartPlaylist*> smart;
    for (const SmartPlaylist& p : BuiltInSmartPlaylists())
    {
        smart << &p;
    }
    for (const SmartPlaylist& p : m_smartPlaylists)
    {
        smart << &p;
    }
    for (const SmartPlaylist* p : smart)
    {
        const int count = smartPlaylistTracks(*p).size();
        // The built-in ones each have their own picture and colour; the user's are coloured by id.
        theme::Icon mark = theme::Icon::SmartPlaylist;
        int hue = -1;
        if (p->id == QLatin1String("builtin:loved")) { mark = theme::Icon::HeartFilled; hue = 345; }
        else if (p->id == QLatin1String("builtin:most-played")) { mark = theme::Icon::Equalizer; hue = 25; }
        else if (p->id == QLatin1String("builtin:recently-played")) { mark = theme::Icon::Timer; hue = 205; }
        else if (p->id == QLatin1String("builtin:recently-added")) { mark = theme::Icon::Plus; hue = 150; }
        else if (p->id == QLatin1String("builtin:never-played")) { mark = theme::Icon::Play; hue = 270; }
        auto* item = new QListWidgetItem(QIcon(theme::generatedArt(p->id, 72, 14, mark, hue)),
                                         p->displayName() + '\n' + countText(count));
        item->setData(Qt::UserRole, -1);
        item->setData(kSmartIdRole, p->id);
        item->setToolTip(p->displayName());
        m_smartPlaylistsList->addCard(item);
        if (!p->builtIn)
        {
            auto* sidebarItem = new QListWidgetItem(QIcon(theme::generatedArt(p->id, 20, 4, mark, hue)), p->displayName());
            sidebarItem->setData(Qt::UserRole, -1);
            sidebarItem->setData(kSmartIdRole, p->id);
            sidebarItem->setToolTip(countText(count));
            m_sidebarPlaylistsList->addItem(sidebarItem);
        }
    }
    auto* newSmart = new QListWidgetItem(newCardIcon(72), tr("New Smart Playlist"));
    newSmart->setData(Qt::UserRole, -1);
    newSmart->setData(kNewCardRole, true);
    m_smartPlaylistsList->addCard(newSmart);
}

QPixmap PlayerWindow::playlistArt(const PlaylistData& playlist, int size)
{
    const QString key = QString::number(size) + '|' + playlist.name + '|' + playlist.trackPaths.mid(0, 12).join('|');
    if (auto it = m_playlistArtCache.constFind(key); it != m_playlistArtCache.constEnd())
    {
        return it.value();
    }
    // Reading covers is slow: done in the background, and the lists are redrawn once they're all in.
    const QPixmap placeholder = theme::generatedArt(playlist.name, size, 12, theme::Icon::Playlist);
    if (m_playlistArtPending.contains(key))
    {
        return placeholder;
    }
    m_playlistArtPending.insert(key);
    constexpr qreal kDpr = 2.0;
    const int px = qRound(size * kDpr);
    m_background.start([this, key, px, placeholder, paths = playlist.trackPaths.mid(0, 12)]() { // the first 12 files, not a long playlist's every one
        const QImage mosaic = PlaylistMosaic(paths, px);
        QMetaObject::invokeMethod(this, [this, key, mosaic, placeholder]() {
            QPixmap art = placeholder;
            if (!mosaic.isNull())
            {
                art = theme::roundedPixmap(QPixmap::fromImage(mosaic), 12 * kDpr);
                art.setDevicePixelRatio(kDpr);
            }
            m_playlistArtCache.insert(key, art);
            m_playlistArtPending.remove(key);
            if (m_playlistArtPending.isEmpty())
            {
                updatePlaylistIcons();
            }
        }, Qt::QueuedConnection);
    });
    return placeholder;
}

// Only the pictures: the lists may be scrolled, or have a menu open.
void PlayerWindow::updatePlaylistIcons()
{
    const QVector<PlaylistData>& playlists = m_library.playlists();
    for (QListWidget* list : {static_cast<QListWidget*>(m_playlistsList), static_cast<QListWidget*>(m_sidebarPlaylistsList)})
    {
        for (int i = 0; i < list->count(); ++i)
        {
            QListWidgetItem* item = list->item(i);
            const int index = item->data(Qt::UserRole).toInt();
            if (index >= 0 && index < playlists.size() && item->data(kSmartIdRole).toString().isEmpty())
            {
                item->setIcon(list == m_playlistsList ? QIcon(playlistArt(playlists[index], 150))
                                                      : QIcon(theme::roundedPixmap(playlistArt(playlists[index], 20), 4)));
            }
        }
    }
}

void PlayerWindow::activatePlaylistItem(QListWidgetItem* item)
{
    if (item->data(kNewCardRole).toBool())
    {
        return; // handled on the single click
    }
    const QString smartId = item->data(kSmartIdRole).toString();
    if (!smartId.isEmpty())
    {
        openSmartPlaylist(smartId);
    }
    else
    {
        openPlaylistTracks(item->data(Qt::UserRole).toInt());
    }
}

void PlayerWindow::showNewPlaylistMenu(QWidget* anchor, QPoint at)
{
    QMenu menu(this);
    menu.addAction(tr("New Playlist..."), this, &PlayerWindow::openCreatePlaylistDialog);
    menu.addAction(MenuIcon(theme::Icon::SmartPlaylist, m_darkMode), tr("New Smart Playlist..."), this,
                   [this]() { editSmartPlaylist(QString()); });
    menu.addSeparator();
    menu.addAction(tr("Import .m3u Playlist..."), this, &PlayerWindow::importM3u);
    menu.exec(anchor->mapToGlobal(at.x() >= 0 ? at : QPoint(0, anchor->height())));
}

void PlayerWindow::openCreatePlaylistDialog()
{
    CreatePlaylistDialog dialog(m_library.tracks(), this);
    if (dialog.exec() == QDialog::Accepted)
    {
        PlaylistData playlist;
        playlist.name = dialog.resultName();
        playlist.trackPaths = dialog.resultTrackPaths();
        m_library.addPlaylist(playlist);
        refreshPlaylistsList();
    }
}

void PlayerWindow::openPlaylistTracks(int playlistIndex)
{
    QVector<PlaylistData>& playlists = m_library.playlists();
    if (playlistIndex < 0 || playlistIndex >= playlists.size())
    {
        return;
    }

    PlaylistEditDialog dialog(playlists[playlistIndex], m_library.tracks(), this);
    dialog.exec();

    bool deleted = dialog.wasDeleted();
    QString chosenPath = dialog.chosenPath();
    QStringList queuePaths = playlists[playlistIndex].trackPaths; // read before any removal below

    if (deleted)
    {
        m_library.removePlaylistAt(playlistIndex);
    }
    refreshPlaylistsList();

    if (!deleted && !chosenPath.isEmpty())
    {
        QVector<TrackInfo> queue = m_library.buildQueueFromPaths(queuePaths);
        int idx = 0;
        for (int i = 0; i < queue.size(); ++i)
        {
            if (queue[i].path == chosenPath)
            {
                idx = i;
                break;
            }
        }
        setQueueAndPlay(queue, idx, playlists[playlistIndex].name);
    }
}

void PlayerWindow::deletePlaylistAt(int index)
{
    if (index < 0 || index >= m_library.playlists().size())
    {
        return;
    }
    const QString name = m_library.playlists()[index].name;
    if (!ErrorReporter::confirm(this, tr("Delete playlist"), tr("Delete \"%1\"? This can't be undone.").arg(name)))
    {
        return;
    }
    m_library.removePlaylistAt(index);
    refreshPlaylistsList();
    showToast(tr("Deleted “%1”.").arg(name));
}

// Smart playlists

const SmartPlaylist* PlayerWindow::smartPlaylist(const QString& id) const
{
    for (const SmartPlaylist& p : BuiltInSmartPlaylists())
    {
        if (p.id == id)
        {
            return &p;
        }
    }
    for (const SmartPlaylist& p : m_smartPlaylists)
    {
        if (p.id == id)
        {
            return &p;
        }
    }
    return nullptr;
}

QVector<TrackInfo> PlayerWindow::smartPlaylistTracks(const SmartPlaylist& playlist) const
{
    return playlist.tracks(m_library.tracks(), m_songData->allStats(),
                           [this](const TrackInfo& t) { return m_songData->analysisFor(t); },
                           [this](const TrackInfo& t) { return m_songData->shownGenre(t); },
                           QDateTime::currentMSecsSinceEpoch());
}

void PlayerWindow::openSmartPlaylist(const QString& id)
{
    const SmartPlaylist* playlist = smartPlaylist(id);
    if (!playlist)
    {
        return;
    }
    const QVector<TrackInfo> tracks = smartPlaylistTracks(*playlist);
    const QString name = playlist->displayName();
    TrackListDialog dialog(name, tracks, this,
                           playlist->builtIn ? tr("Songs appear here as you play and love them.")
                                             : tr("No songs match the rules yet."));
    if (dialog.exec() == QDialog::Accepted && !dialog.chosenPath().isEmpty())
    {
        int index = 0;
        for (int i = 0; i < tracks.size(); ++i)
        {
            if (tracks[i].path == dialog.chosenPath())
            {
                index = i;
                break;
            }
        }
        setQueueAndPlay(tracks, index, name);
    }
}

void PlayerWindow::editSmartPlaylist(const QString& id)
{
    SmartPlaylist initial;
    if (!id.isEmpty())
    {
        const SmartPlaylist* existing = smartPlaylist(id);
        if (!existing || existing->builtIn)
        {
            return;
        }
        initial = *existing;
    }
    SmartPlaylistDialog dialog(initial, [this](const SmartPlaylist& p) { return smartPlaylistTracks(p).size(); }, this);
    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }
    SmartPlaylist result = dialog.result();
    if (result.id.isEmpty())
    {
        result.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_smartPlaylists << result;
    }
    else
    {
        for (SmartPlaylist& p : m_smartPlaylists)
        {
            if (p.id == result.id)
            {
                p = result;
            }
        }
    }
    SaveSmartPlaylists(m_smartPlaylists);
    refreshPlaylistsList();
}

void PlayerWindow::deleteSmartPlaylist(const QString& id)
{
    const SmartPlaylist* playlist = smartPlaylist(id);
    if (!playlist || playlist->builtIn
        || !ErrorReporter::confirm(this, tr("Delete playlist"),
                                   tr("Delete \"%1\"? This can't be undone.").arg(playlist->displayName())))
    {
        return;
    }
    m_smartPlaylists.removeIf([&id](const SmartPlaylist& p) { return p.id == id; });
    SaveSmartPlaylists(m_smartPlaylists);
    refreshPlaylistsList();
}

// .m3u

void PlayerWindow::importM3u()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Import .m3u Playlist"), QString(),
                                                      tr("Playlists") + " (*.m3u *.m3u8)");
    if (path.isEmpty())
    {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        ErrorReporter::warn(this, tr("Import .m3u Playlist"), tr("The playlist file couldn't be opened."));
        return;
    }
    const QVector<M3uEntry> entries = ParseM3u(DecodeM3u(file.readAll()));
    const QStringList matched = MatchM3u(entries, m_library.tracks(), QFileInfo(path).absolutePath());
    if (matched.isEmpty())
    {
        ErrorReporter::info(this, tr("Import .m3u Playlist"), tr("No songs found in that playlist."));
        return;
    }
    PlaylistData playlist;
    playlist.name = QFileInfo(path).completeBaseName().trimmed();
    if (playlist.name.isEmpty())
    {
        playlist.name = tr("Imported Playlist");
    }
    playlist.trackPaths = matched;
    m_library.addPlaylist(playlist);
    refreshPlaylistsList();
    showToast(tr("%1: %2 of %3 songs found").arg(playlist.name).arg(matched.size()).arg(entries.size()));
}

void PlayerWindow::exportM3u(const QString& name, const QVector<TrackInfo>& tracks)
{
    QString fileName = name;
    fileName.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|])")), QStringLiteral("_"));
    const QString path = QFileDialog::getSaveFileName(this, tr("Export .m3u Playlist"),
        QDir(QStandardPaths::writableLocation(QStandardPaths::MusicLocation)).filePath(fileName + ".m3u8"),
        tr("Playlists") + " (*.m3u8 *.m3u)");
    if (path.isEmpty())
    {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(WriteM3u(tracks).toUtf8()) < 0)
    {
        ErrorReporter::warn(this, tr("Export .m3u Playlist"), tr("Couldn't save the playlist file."));
        return;
    }
    showToast(tr("Saved %1 as .m3u8.").arg(name));
}

} // namespace dusktune
