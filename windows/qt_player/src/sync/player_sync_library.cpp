#include "dusktune/player_window.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/audio_formats.hpp"
#include "dusktune/sync/sync_folder.hpp"
#include "dusktune/sync/sync_service.hpp"
#include "dusktune/sync/sync_wire.hpp"
#include "dusktune/widgets/tracks_table.hpp"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QSettings>
#include <QTimer>

#include <algorithm>
#include <utility>

// Sync's side of the library: what this PC has, the songs that arrive, the merged lists.
namespace dusktune {

namespace {

// What the UI thread hands over: the lists share their memory with the library's own, so this costs next to nothing.
struct LibraryCopy
{
    bool readable = false;
    QVector<TrackInfo> shown;
    QVector<TrackInfo> podcasts;
    QVector<TrackInfo> books;
    QHash<QString, SongStats> stats;
    QVector<PlaylistData> playlists;
};

sync::Library SyncLibrary(const LibraryCopy& from, const sync::SyncStore& store)
{
    sync::Library library;
    library.readable = from.readable;
    library.playlists = from.playlists;
    library.songs.reserve(from.shown.size() + from.podcasts.size() + from.books.size());
    QSet<QString> seen;
    seen.reserve(library.songs.capacity());
    const auto add = [&](const QVector<TrackInfo>& tracks, bool hidden) {
        for (const TrackInfo& t : tracks)
        {
            const QFileInfo file(t.path);
            const QString ext = file.suffix().toLower();
            if (!sync::IsSyncExtension(ext) || seen.contains(t.path))
            {
                continue;
            }
            seen.insert(t.path);
            sync::Song song;
            song.id = store.entryId(t.path);
            song.path = t.path;
            // Without a title tag it's the file name, which has its ending here.
            song.title = t.title.isEmpty() || t.title == file.fileName() ? file.completeBaseName() : t.title;
            song.artist = t.artist;
            song.album = t.album;
            song.durMs = qRound64(t.durationSeconds * 1000.0);
            song.size = t.sizeBytes;
            song.ext = ext;
            song.year = static_cast<int>(t.year);
            song.loved = !hidden && from.stats.value(t.path).loved;
            song.hidden = hidden;
            library.songs << song;
        }
    };
    add(from.shown, false);
    add(from.podcasts, true);
    add(from.books, true);
    return library;
}

}

void PlayerWindow::setupSyncLibrary()
{
    m_syncLibraryPool.setMaxThreadCount(1); // in the order they were given
    m_syncLibraryTimer = new QTimer(this);
    m_syncLibraryTimer->setSingleShot(true);
    m_syncLibraryTimer->setInterval(500); // several changes often come together
    connect(m_syncLibraryTimer, &QTimer::timeout, this, [this]() { giveSyncLibrary(0); });

    connect(m_sync->link(), &sync::SyncLink::stateChanged, this, [this](sync::LinkState state) {
        if (state != sync::LinkState::Off && !m_syncLibraryGiven)
        {
            syncLibraryChanged(); // Sync was just turned on
        }
    });
    connect(m_bookLibrary, &AudiobookLibrary::changed, this, &PlayerWindow::syncLibraryChanged);

    connect(m_sync->engine(), &sync::SyncEngine::lookAgain, this, [this](int look) {
        // The user threw the folder away: then its songs are gone, not out of reach.
        for (const QString& gone : {sync::OldSyncMusicFolder(), sync::SyncMusicFolder()})
        {
            if (m_library.folders().contains(gone) && !QFileInfo::exists(gone) && QFileInfo(QFileInfo(gone).path()).isDir())
            {
                QDir().mkpath(gone);
            }
        }
        const QString folder = sync::SyncMusicFolder();
        // Songs may have come without the folder joining the library (Dusktune was closed during a Sync),
        // or it was removed: unknown, they'd be copied a second time.
        if (QDirIterator(folder, PlayableNameFilters(), QDir::Files).hasNext())
        {
            addSyncFolder();
        }
        m_syncLooks << look;
        startLibraryScan();
    });
    connect(m_sync->engine(), &sync::SyncEngine::songsArrived, this, [this](const QStringList&, int look) {
        addSyncFolder();
        m_syncLooks << look;
        startLibraryScan();
    });
    connect(m_sync->engine(), &sync::SyncEngine::listsArrived, this,
            [this](const QStringList& lovedPaths, const QVector<PlaylistData>& playlists) {
                m_syncListsWaiting.append({lovedPaths, playlists});
                mergeSyncedLists();
            });
    syncLibraryChanged();
}

void PlayerWindow::syncLibraryChanged()
{
    if (!m_sync || !m_syncLibraryTimer)
    {
        return;
    }
    if (!m_sync->store().isOn())
    {
        m_syncLibraryGiven = false; // given again when Sync is turned on
    }
    else if (!m_syncLibraryTimer->isActive())
    {
        m_syncLibraryTimer->start();
    }
}

void PlayerWindow::giveSyncLibrary(int look)
{
    if (!m_sync || m_sync->store().fingerprint().isEmpty()) // no Sync yet, so no ids either
    {
        return;
    }
    m_syncLibraryGiven = true;
    m_syncLibraryTimer->stop();
    LibraryCopy copy;
    copy.readable = m_syncScanned && m_library.missingFolders().isEmpty();
    copy.shown = m_library.tracks();
    copy.podcasts = m_library.podcasts();
    for (const Audiobook& book : m_bookLibrary->books())
    {
        copy.books << book.tracks();
    }
    copy.stats = m_songData->allStats();
    copy.playlists = m_library.playlists();
    m_syncLibraryPool.start([copy, look, engine = m_sync->engine(), store = &m_sync->store()]() {
        engine->setLibrary(SyncLibrary(copy, *store), look);
    });
}

void PlayerWindow::syncScanStarted()
{
    // Only a scan that starts after the question sees everything; one that was running already doesn't count.
    m_syncLooksInScan += std::exchange(m_syncLooks, {});
}

void PlayerWindow::syncScanFinished()
{
    m_syncScanned = true;
    const QVector<int> looks = std::exchange(m_syncLooksInScan, {});
    if (looks.isEmpty())
    {
        syncLibraryChanged();
    }
    else
    {
        giveSyncLibrary(*std::max_element(looks.begin(), looks.end())); // answers the earlier ones too
    }
}

void PlayerWindow::addSyncFolder()
{
    const QString folder = sync::SyncMusicFolder();
    const QString inside = QDir(folder).absolutePath() + '/';
    const bool known = std::any_of(m_library.folders().begin(), m_library.folders().end(), [&inside](const QString& dir) {
        const QString prefix = QDir(dir).absolutePath();
        return inside.startsWith(prefix.endsWith('/') ? prefix : prefix + '/', Qt::CaseInsensitive);
    });
    if (known || !m_library.addFolder(folder))
    {
        return;
    }
    refreshFoldersList();
    saveSyncChanges(); // now, not at exit: without it the songs would be copied again
}

void PlayerWindow::saveSyncChanges()
{
    // Off the UI thread: with long playlists the settings file takes half a second to write.
    m_syncLibraryPool.start([folders = m_library.folders(), playlists = m_library.playlists()]() {
        QSettings settings = AppSettings();
        settings.setValue("musicFolders", folders);
        savePlaylists(settings, playlists);
        settings.sync();
    });
}

void PlayerWindow::mergeSyncedLists()
{
    if (m_syncListsWaiting.isEmpty())
    {
        return;
    }
    if (QApplication::activeModalWidget())
    {
        // A playlist's own window works on the library's list directly: it mustn't move under it.
        QTimer::singleShot(500, this, &PlayerWindow::mergeSyncedLists);
        return;
    }
    for (const SyncedLists& lists : std::exchange(m_syncListsWaiting, {}))
    {
        for (const QString& path : lists.loved)
        {
            m_songData->setLoved(path, true);
        }
        for (const PlaylistData& sent : lists.playlists)
        {
            const QString name = sent.name.trimmed().toLower();
            QVector<PlaylistData>& own = m_library.playlists();
            auto playlist = std::find_if(own.begin(), own.end(), [&name](const PlaylistData& p) { return p.name.trimmed().toLower() == name; });
            if (playlist == own.end())
            {
                m_library.addPlaylist(sent);
                continue;
            }
            QSet<QString> have;
            for (const QString& path : std::as_const(playlist->trackPaths))
            {
                have.insert(path.toLower());
            }
            for (const QString& path : sent.trackPaths)
            {
                if (!have.contains(path.toLower()))
                {
                    have.insert(path.toLower());
                    playlist->trackPaths << path;
                }
            }
        }
    }
    m_songData->save();
    saveSyncChanges();

    refreshPlaylistsList();
    updateLoveButton();
    m_tracksTable->viewport()->update(); // the rows' hearts
}

}
