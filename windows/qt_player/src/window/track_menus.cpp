#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/app_files.hpp"
#include "dusktune/widgets/tracks_table.hpp"

#include <QAction>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>

// Right-click menus of songs, albums, artists and playlists
namespace dusktune {

void PlayerWindow::showTrackContextMenu(const QPoint& pos)
{
    const QModelIndex clicked = m_tracksTable->indexAt(pos);
    if (!clicked.isValid())
    {
        return;
    }
    // Right-clicking outside the selection acts on just that row, like Explorer.
    if (!m_tracksTable->selectionModel()->isRowSelected(clicked.row(), QModelIndex()))
    {
        m_tracksTable->selectRow(clicked.row());
    }
    m_tracksTable->selectionModel()->setCurrentIndex(clicked, QItemSelectionModel::NoUpdate);

    const QVector<TrackInfo> tracks = selectedTracks();
    const bool single = tracks.size() == 1;

    QMenu menu(this);
    menu.addAction(MenuIcon(theme::Icon::Play, m_darkMode), single ? tr("Play") : tr("Play %1 Songs").arg(tracks.size()),
                   this, [this, tracks, single, row = clicked.row()]() {
        if (single)
        {
            playTracksTableRow(row); // the whole visible list from here, like double-click
        }
        else
        {
            setQueueAndPlay(tracks, 0, tr("Selection"));
        }
    });
    menu.addAction(MenuIcon(theme::Icon::Next, m_darkMode), tr("Play Next"),
                   this, [this, tracks]() { playNextTracks(tracks); });
    menu.addAction(MenuIcon(theme::Icon::Queue, m_darkMode), tr("Add to Queue"),
                   this, [this, tracks]() { addTracksToQueue(tracks); });
    addToPlaylistMenu(menu, tracks);
    if (single)
    {
        const QString path = tracks.first().path;
        menu.addSeparator();
        menu.addAction(tr("Edit Tags..."), this, [this, path]() { openManualTagDialog(path); });
        menu.addAction(tr("Change Cover..."), this, [this, path]() { openChangeCoverDialog(path); });
        menu.addAction(tr("Edit This Song..."), this, [this, path]() { openSongEditor(path); });
        menu.addAction(tr("Show in Folder"), this, [path]() { ShowInFileManager(path); });
    }
    menu.exec(m_tracksTable->viewport()->mapToGlobal(pos));
}

// Album and artist rows carry their tracks' paths, playlist rows (`playlistRows`) their playlist index.
void PlayerWindow::enableTracksMenu(QListWidget* list, bool playlistRows)
{
    list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(list, &QListWidget::customContextMenuRequested, this, [this, list, playlistRows](const QPoint& pos) {
        QListWidgetItem* item = list->itemAt(pos);
        if (!item)
        {
            return;
        }
        const QPoint globalPos = list->viewport()->mapToGlobal(pos);
        if (!playlistRows)
        {
            showTracksMenu(globalPos, item->data(Qt::UserRole).toStringList(), item->data(kGroupNameRole).toString());
            return;
        }
        const QString smartId = item->data(kSmartIdRole).toString();
        if (!smartId.isEmpty())
        {
            const SmartPlaylist* playlist = smartPlaylist(smartId);
            if (!playlist)
            {
                return;
            }
            const QVector<TrackInfo> tracks = smartPlaylistTracks(*playlist);
            QStringList paths;
            for (const TrackInfo& t : tracks)
            {
                paths << t.path;
            }
            const QString name = playlist->displayName();
            const bool builtIn = playlist->builtIn;
            showTracksMenu(globalPos, paths, name, [this, smartId, name, tracks, builtIn](QMenu& menu) {
                QAction* exportAction = menu.addAction(tr("Export .m3u Playlist..."), this,
                                                       [this, name, tracks]() { exportM3u(name, tracks); });
                exportAction->setEnabled(!tracks.isEmpty());
                if (!builtIn)
                {
                    menu.addAction(tr("Edit Rules..."), this, [this, smartId]() { editSmartPlaylist(smartId); });
                    menu.addAction(tr("Delete Playlist"), this, [this, smartId]() { deleteSmartPlaylist(smartId); });
                }
            });
            return;
        }
        const int index = item->data(Qt::UserRole).toInt();
        if (index >= 0 && index < m_library.playlists().size())
        {
            const PlaylistData& playlist = m_library.playlists()[index];
            const QString name = playlist.name;
            const QStringList paths = playlist.trackPaths;
            showTracksMenu(globalPos, paths, name, [this, name, paths, index](QMenu& menu) {
                QAction* exportAction = menu.addAction(tr("Export .m3u Playlist..."), this, [this, name, paths]() {
                    exportM3u(name, m_library.buildQueueFromPaths(paths));
                });
                exportAction->setEnabled(!paths.isEmpty());
                menu.addAction(tr("Edit Playlist..."), this, [this, index]() { openPlaylistTracks(index); });
                menu.addAction(tr("Delete Playlist"), this, [this, index]() { deletePlaylistAt(index); });
            });
        }
    });
}

void PlayerWindow::showTracksMenu(const QPoint& globalPos, const QStringList& paths, const QString& name,
                                  const std::function<void(QMenu&)>& extra)
{
    if (paths.isEmpty() && !extra)
    {
        return;
    }
    const QVector<TrackInfo> tracks = m_library.buildQueueFromPaths(paths);

    QMenu menu(this);
    QList<QAction*> playActions;
    playActions << menu.addAction(MenuIcon(theme::Icon::Play, m_darkMode), tr("Play"),
                                  this, [this, tracks, name]() { setQueueAndPlay(tracks, 0, name); });
    playActions << menu.addAction(MenuIcon(theme::Icon::Shuffle, m_darkMode), tr("Shuffle"),
                                  this, [this, tracks, name]() { shuffleTracks(tracks, name); });
    menu.addSeparator();
    playActions << menu.addAction(MenuIcon(theme::Icon::Next, m_darkMode), tr("Play Next"),
                                  this, [this, tracks]() { playNextTracks(tracks); });
    playActions << menu.addAction(MenuIcon(theme::Icon::Queue, m_darkMode), tr("Add to Queue"),
                                  this, [this, tracks]() { addTracksToQueue(tracks); });
    for (QAction* action : playActions)
    {
        action->setEnabled(!tracks.isEmpty()); // an empty smart playlist still offers its own actions
    }
    if (extra)
    {
        menu.addSeparator();
        extra(menu);
    }
    menu.exec(globalPos);
}

void PlayerWindow::addToPlaylistMenu(QMenu& menu, const QVector<TrackInfo>& tracks)
{
    QMenu* sub = menu.addMenu(MenuIcon(theme::Icon::Playlist, m_darkMode), tr("Add to Playlist"));
    sub->setEnabled(!tracks.isEmpty());
    QStringList paths;
    for (const TrackInfo& t : tracks)
    {
        paths << t.path;
    }
    auto addTo = [this, paths](int index) {
        if (index < 0 || index >= m_library.playlists().size())
        {
            return;
        }
        PlaylistData& playlist = m_library.playlists()[index];
        int added = 0;
        for (const QString& path : paths)
        {
            if (!playlist.trackPaths.contains(path)) // already in it: not twice
            {
                playlist.trackPaths << path;
                ++added;
            }
        }
        const QString name = playlist.name;
        refreshPlaylistsList();
        showToast(added == 0 ? tr("Already in “%1”.").arg(name)
                  : added == 1 ? tr("Added to “%1”.").arg(name)
                               : tr("Added %1 songs to “%2”.").arg(added).arg(name));
    };
    const QVector<PlaylistData>& playlists = m_library.playlists();
    for (int i = 0; i < playlists.size(); ++i)
    {
        sub->addAction(playlists[i].name, this, [addTo, i]() { addTo(i); });
    }
    if (!playlists.isEmpty())
    {
        sub->addSeparator();
    }
    sub->addAction(MenuIcon(theme::Icon::Plus, m_darkMode), tr("New Playlist..."), this, [this, paths]() {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("New Playlist"), tr("Playlist name:"),
                                                   QLineEdit::Normal, QString(), &ok).trimmed();
        if (!ok || name.isEmpty())
        {
            return;
        }
        PlaylistData playlist;
        playlist.name = name;
        playlist.trackPaths = paths;
        m_library.addPlaylist(playlist);
        refreshPlaylistsList();
        showToast(tr("Saved “%1”.").arg(name));
    });
}

} // namespace dusktune
