#pragma once

#include <QHash>
#include <QMap>
#include "dusktune/track_info.hpp"

#include <QVector>

#include <atomic>
#include <functional>

namespace dusktune {

// The scanned folders, their tracks, and the playlists. No Qt widgets.
class MusicLibrary
{
public:
    struct Stats
    {
        int trackCount = 0;
        int albumCount = 0;
        int artistCount = 0;
        int genreCount = 0;
    };

    // Its songs arrive with the next scan. False if it was already added.
    bool addFolder(const QString& dir);

    // Drops its tracks too, except those another folder also holds.
    void removeFolder(const QString& dir);

    // Reads the file's tags again, after they were written.
    void refreshTrack(const QString& path);

    // Reading every file's tags takes seconds, so PlayerWindow runs ScanFolders() on a worker thread
    // and hands the result to setTracks().

    void setFolders(const QStringList& folders) { m_musicFolders = folders; }
    void setTracks(const QVector<TrackInfo>& tracks); // music and podcasts; split by the podcast folders

    // Folders that can't be reached now (an unplugged drive): still in folders() and allTracks(),
    // but left out of tracks() and podcasts() until they're back.
    const QStringList& missingFolders() const { return m_missingFolders; }
    void setMissingFolders(const QStringList& folders); // re-splits the tracks

    // Folders marked Podcast, a subset of folders().
    // Their songs are only in podcasts(): tracks() and everything built on it never see them.
    const QStringList& podcastFolders() const { return m_podcastFolders; }
    void setPodcastFolders(const QStringList& folders); // re-splits the tracks
    bool isPodcastFolder(const QString& dir) const { return m_podcastFolders.contains(dir); }
    bool isPodcast(const QString& path) const;
    const QVector<TrackInfo>& podcasts() const { return m_podcasts; }
    // The deepest one, if they nest.
    QString podcastFolderOf(const QString& path) const;

    struct ScanResult
    {
        QVector<TrackInfo> tracks;
        QStringList missingFolders;
    };
    // Files in `known` with the same modified time and size are reused; an unreachable folder keeps what's known.
    // Thread-safe. `progress` runs on the calling thread; `cancelled` ends it early with a partial result.
    static ScanResult ScanFolders(const QStringList& folders, const QStringList& podcastFolders,
                                  const QVector<TrackInfo>& known,
                                  const std::function<void(int, int)>& progress,
                                  const std::atomic<bool>& cancelled);

    // library.json: the last scan's tags, so a launch shows the library at once.
    static QVector<TrackInfo> LoadCache();
    static void SaveCache(const QVector<TrackInfo>& tracks);

    const QStringList& folders() const { return m_musicFolders; }
    const QVector<TrackInfo>& tracks() const { return m_tracks; }       // music only
    const QVector<TrackInfo>& allTracks() const { return m_allTracks; } // music and podcasts (cache, scanning)

    // From the library, else read from disk (a file opened with "Open File...").
    // Without cover art: use ReadCoverArt() where it's shown.
    TrackInfo findTrackInfo(const QString& path) const;
    QVector<TrackInfo> buildQueueFromPaths(const QStringList& paths) const;

    // Name -> track paths. Untagged tracks are under "Unknown Album" / "Unknown Artist".
    QMap<QString, QStringList> albumGroups() const;
    QMap<QString, QStringList> artistGroups() const;

    Stats stats(const std::function<QString(const TrackInfo&)>& genreOf) const; // genreOf: the shown genre

    // Mutable: the playlist dialogs edit in place.
    QVector<PlaylistData>& playlists() { return m_playlists; }
    const QVector<PlaylistData>& playlists() const { return m_playlists; }
    void addPlaylist(const PlaylistData& playlist) { m_playlists << playlist; }
    void removePlaylistAt(int index);

private:
    void rebuildIndex(); // also re-splits m_allTracks into m_tracks / m_podcasts

    // "C:/Music/": ready to compare with paths.
    struct FolderPrefix
    {
        QString dir;
        QString prefix;
    };
    static QVector<FolderPrefix> Prefixes(const QStringList& folders);
    static const FolderPrefix* FolderOf(const QVector<FolderPrefix>& folders, const QString& path); // the deepest; null = none

    QStringList m_musicFolders;
    QStringList m_podcastFolders;
    QStringList m_missingFolders;
    QVector<FolderPrefix> m_podcastPrefixes;
    QVector<TrackInfo> m_allTracks;
    QVector<TrackInfo> m_tracks;
    QVector<TrackInfo> m_podcasts;
    QHash<QString, int> m_indexByPath; // path -> position in m_allTracks
    QVector<PlaylistData> m_playlists;
};

}
