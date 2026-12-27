#include "dusktune/music_library.hpp"
#include "dusktune/track_metadata.hpp"

#include "dusktune/app_files.hpp"
#include "dusktune/audio_formats.hpp"
#include "dusktune/translations.hpp"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QThread>
#include <QThreadPool>

namespace dusktune {


bool MusicLibrary::addFolder(const QString& dir)
{
    if (m_musicFolders.contains(dir))
    {
        return false;
    }
    m_musicFolders << dir;
    return true;
}

QVector<MusicLibrary::FolderPrefix> MusicLibrary::Prefixes(const QStringList& folders)
{
    QVector<FolderPrefix> result;
    for (const QString& dir : folders)
    {
        // The trailing slash so "C:/Music" doesn't also match "C:/Music2".
        QString prefix = QDir(dir).absolutePath();
        if (!prefix.endsWith('/'))
        {
            prefix += '/';
        }
        result.push_back({dir, prefix});
    }
    return result;
}

const MusicLibrary::FolderPrefix* MusicLibrary::FolderOf(const QVector<FolderPrefix>& folders, const QString& path)
{
    const FolderPrefix* best = nullptr;
    for (const FolderPrefix& folder : folders)
    {
        if (path.startsWith(folder.prefix, Qt::CaseInsensitive) && (!best || folder.prefix.size() > best->prefix.size()))
        {
            best = &folder;
        }
    }
    return best;
}

bool MusicLibrary::isPodcast(const QString& path) const
{
    return FolderOf(m_podcastPrefixes, path) != nullptr;
}

QString MusicLibrary::podcastFolderOf(const QString& path) const
{
    const FolderPrefix* folder = FolderOf(m_podcastPrefixes, path);
    return folder ? folder->dir : QString();
}

void MusicLibrary::setPodcastFolders(const QStringList& folders)
{
    m_podcastFolders = folders;
    m_podcastPrefixes = Prefixes(folders);
    rebuildIndex();
}

void MusicLibrary::setMissingFolders(const QStringList& folders)
{
    if (folders != m_missingFolders)
    {
        m_missingFolders = folders;
        rebuildIndex();
    }
}

MusicLibrary::ScanResult MusicLibrary::ScanFolders(const QStringList& folders, const QStringList& podcastFolders,
                                                   const QVector<TrackInfo>& known,
                                                   const std::function<void(int, int)>& progress,
                                                   const std::atomic<bool>& cancelled)
{
    QHash<QString, int> knownIndex;
    knownIndex.reserve(known.size());
    for (int i = 0; i < known.size(); ++i)
    {
        knownIndex.insert(known[i].path, i);
    }

    // The folder listing already has each file's size and times, so an unchanged file isn't touched.
    ScanResult result;
    QVector<TrackInfo>& tracks = result.tracks;
    QVector<int> toRead; // positions in `tracks`, holding just the path so far
    QSet<QString> seen;
    const QVector<FolderPrefix> podcastPrefixes = Prefixes(podcastFolders);
    for (const QString& dir : folders)
    {
        QDirIterator it(dir, PlayableNameFilters(), QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext() && !cancelled.load())
        {
            const QString path = it.next();
            if (!(FolderOf(podcastPrefixes, path) ? IsPodcastFile(path) : IsMusicFile(path)))
            {
                continue;
            }
            if (seen.contains(path)) // overlapping folders (one inside another) list a file twice
            {
                continue;
            }
            seen.insert(path);

            const QFileInfo file = it.fileInfo();
            const auto found = knownIndex.constFind(path);
            const TrackInfo* old = found != knownIndex.constEnd() ? &known[found.value()] : nullptr;
            if (old && old->modifiedMs != 0 && old->modifiedMs == file.lastModified().toMSecsSinceEpoch()
                && (old->sizeBytes == 0 || old->sizeBytes == file.size()))
            {
                tracks << *old;
                tracks.last().sizeBytes = file.size();
                if (old->addedMs == 0)
                {
                    tracks.last().addedMs = FileAddedMs(file); // older caches don't have it
                }
            }
            else
            {
                toRead << tracks.size();
                TrackInfo unread;
                unread.path = path;
                tracks << unread;
            }
        }
        // Checked afterwards: a drive can also go away while it's being listed.
        if (!QFileInfo(dir).isDir())
        {
            result.missingFolders << dir;
        }
    }

    const int total = tracks.size();
    const int unchanged = total - toRead.size();
    if (!toRead.isEmpty() && !cancelled.load())
    {
        std::atomic<int> next{0};
        std::atomic<int> done{0};
        TrackInfo* const items = tracks.data(); // each thread writes its own positions
        QThreadPool pool;
        const int threads = qMin(qBound(2, QThread::idealThreadCount() / 2, 8), static_cast<int>(toRead.size()));
        pool.setMaxThreadCount(threads);
        pool.setThreadPriority(QThread::LowPriority);
        for (int t = 0; t < threads; ++t)
        {
            pool.start([&]() {
                for (int i = next.fetch_add(1); i < toRead.size() && !cancelled.load(); i = next.fetch_add(1))
                {
                    TrackInfo& item = items[toRead.at(i)];
                    item = ReadTrackInfo(item.path, /*includeCoverArt=*/false);
                    done.fetch_add(1);
                }
            });
        }
        while (!pool.waitForDone(80))
        {
            if (progress)
            {
                progress(unchanged + done.load(), total);
            }
        }
        // Locked by another program just now: what was known about it still holds.
        for (int position : std::as_const(toRead))
        {
            const auto found = knownIndex.constFind(tracks[position].path);
            if (tracks[position].modifiedMs == 0 && found != knownIndex.constEnd())
            {
                tracks[position] = known[found.value()];
            }
        }
    }

    // A folder that's gone for now keeps what's known about its songs.
    if (!result.missingFolders.isEmpty())
    {
        const QVector<FolderPrefix> missing = Prefixes(result.missingFolders);
        for (const TrackInfo& t : known)
        {
            if (!seen.contains(t.path) && FolderOf(missing, t.path))
            {
                tracks << t;
            }
        }
    }
    if (progress)
    {
        progress(total, total);
    }
    return result;
}

namespace {

QString CachePath()
{
    return AppDataFolder() + "/library.json";
}

constexpr int kCacheVersion = 1;

}

QVector<TrackInfo> MusicLibrary::LoadCache()
{
    const QJsonObject root = ReadJsonFile(CachePath());
    if (root["version"].toInt() != kCacheVersion)
    {
        return {}; // missing, or another format: just scan
    }
    QVector<TrackInfo> tracks;
    for (const QJsonValue& value : root["tracks"].toArray())
    {
        const QJsonObject o = value.toObject();
        TrackInfo t;
        t.path = o["path"].toString();
        t.title = o["title"].toString();
        t.artist = o["artist"].toString();
        t.album = o["album"].toString();
        t.genre = o["genre"].toString();
        t.year = YearOnly(static_cast<unsigned int>(o["year"].toInt()));
        t.replayGainDb = static_cast<float>(o["replayGainDb"].toDouble());
        t.bitrateKbps = o["bitrate"].toInt();
        t.sampleRateHz = o["sampleRate"].toInt();
        t.channels = o["channels"].toInt();
        t.durationSeconds = o["duration"].toDouble();
        t.modifiedMs = static_cast<qint64>(o["modified"].toDouble());
        t.sizeBytes = static_cast<qint64>(o["size"].toDouble());
        t.addedMs = static_cast<qint64>(o["added"].toDouble());
        if (!t.path.isEmpty())
        {
            tracks << t;
        }
    }
    return tracks;
}

void MusicLibrary::SaveCache(const QVector<TrackInfo>& tracks)
{
    QJsonArray array;
    for (const TrackInfo& t : tracks)
    {
        array << QJsonObject{
            {"path", t.path}, {"title", t.title}, {"artist", t.artist}, {"album", t.album}, {"genre", t.genre},
            {"year", static_cast<int>(t.year)}, {"replayGainDb", t.replayGainDb}, {"bitrate", t.bitrateKbps},
            {"sampleRate", t.sampleRateHz}, {"channels", t.channels}, {"duration", t.durationSeconds},
            {"modified", static_cast<double>(t.modifiedMs)}, {"size", static_cast<double>(t.sizeBytes)}, {"added", static_cast<double>(t.addedMs)},
        };
    }
    WriteJsonFile(CachePath(), QJsonObject{{"version", kCacheVersion}, {"tracks", array}});
}

void MusicLibrary::removeFolder(const QString& dir)
{
    m_musicFolders.removeAll(dir);
    m_podcastFolders.removeAll(dir);
    m_missingFolders.removeAll(dir);
    m_podcastPrefixes = Prefixes(m_podcastFolders);

    const QVector<FolderPrefix> left = Prefixes(m_musicFolders);
    m_allTracks.removeIf([&left](const TrackInfo& t) { return !FolderOf(left, t.path); });
    rebuildIndex();
}

void MusicLibrary::refreshTrack(const QString& path)
{
    auto it = m_indexByPath.constFind(path);
    if (it != m_indexByPath.constEnd())
    {
        m_allTracks[it.value()] = ReadTrackInfo(path, /*includeCoverArt=*/false); // same path, so the index stays right
        rebuildIndex(); // the music and podcast copies need the new tags too
    }
}

void MusicLibrary::setTracks(const QVector<TrackInfo>& tracks)
{
    m_allTracks = tracks;
    rebuildIndex();
}

void MusicLibrary::rebuildIndex()
{
    m_indexByPath.clear();
    m_indexByPath.reserve(m_allTracks.size());
    m_tracks.clear();
    m_podcasts.clear();
    const QVector<FolderPrefix> missing = Prefixes(m_missingFolders);
    for (int i = 0; i < m_allTracks.size(); ++i)
    {
        const TrackInfo& t = m_allTracks[i];
        m_indexByPath.insert(t.path, i);
        if (!missing.isEmpty() && FolderOf(missing, t.path))
        {
            continue;
        }
        // A folder just marked or unmarked can still hold the other kind's formats until the next scan.
        if (isPodcast(t.path))
        {
            if (IsPodcastFile(t.path))
            {
                m_podcasts << t;
            }
        }
        else if (IsMusicFile(t.path))
        {
            m_tracks << t;
        }
    }
}

TrackInfo MusicLibrary::findTrackInfo(const QString& path) const
{
    // An index, as this runs for every row when a list starts playing.
    auto it = m_indexByPath.constFind(path);
    if (it != m_indexByPath.constEnd() && it.value() < m_allTracks.size() && m_allTracks[it.value()].path == path)
    {
        return m_allTracks[it.value()];
    }
    return ReadTrackInfo(path, /*includeCoverArt=*/false);
}

QVector<TrackInfo> MusicLibrary::buildQueueFromPaths(const QStringList& paths) const
{
    QVector<TrackInfo> queue;
    for (const QString& path : paths)
    {
        queue << findTrackInfo(path);
    }
    return queue;
}

QMap<QString, QStringList> MusicLibrary::albumGroups() const
{
    QMap<QString, QStringList> result;
    for (const TrackInfo& t : m_tracks)
    {
        QString album = t.album.isEmpty() ? Tr("Unknown Album") : t.album;
        result[album] << t.path;
    }
    return result;
}

QMap<QString, QStringList> MusicLibrary::artistGroups() const
{
    QMap<QString, QStringList> result;
    for (const TrackInfo& t : m_tracks)
    {
        QString artist = t.artist.isEmpty() ? Tr("Unknown Artist") : t.artist;
        result[artist] << t.path;
    }
    return result;
}

MusicLibrary::Stats MusicLibrary::stats(const std::function<QString(const TrackInfo&)>& genreOf) const
{
    QSet<QString> albums, artists, genres;
    for (const TrackInfo& t : m_tracks)
    {
        albums.insert(t.album.isEmpty() ? Tr("Unknown Album") : t.album);
        artists.insert(t.artist.isEmpty() ? Tr("Unknown Artist") : t.artist);
        const QString genre = genreOf(t);
        if (!genre.isEmpty())
        {
            genres.insert(genre);
        }
    }

    Stats s;
    s.trackCount = m_tracks.size();
    s.albumCount = albums.size();
    s.artistCount = artists.size();
    s.genreCount = genres.size();
    return s;
}

void MusicLibrary::removePlaylistAt(int index)
{
    if (index >= 0 && index < m_playlists.size())
    {
        m_playlists.removeAt(index);
    }
}

}
