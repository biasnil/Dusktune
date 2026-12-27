#pragma once

#include <QObject>
#include <QSet>

#include <memory>

#include "dusktune/sync/sync_match.hpp"
#include "dusktune/sync/sync_types.hpp"

namespace dusktune::sync {

class SyncLink;
class SyncStore;

// Libraries, copying and lists (6, 7, 8). Lives on Sync's network thread; its functions may be called from any thread.
class SyncEngine : public QObject
{
    Q_OBJECT

public:
    SyncEngine(std::shared_ptr<SyncStore> store, SyncLink* link, QObject* parent = nullptr);
    ~SyncEngine() override;

    // The UI thread's copy of the library. `look` answers lookAgain(); 0 = it just changed.
    void setLibrary(const Library& library, int look = 0);

    void startSync();                      // the Sync button; planReady() follows
    void copy(const QSet<QString>& ids);   // ids of the ticked songs, both directions; may be empty
    void skip(const QSet<QString>& ids);   // "Don't ask again"
    void stopSync();                       // leaves the plan, or stops the sync
    // "Copy it and play" (9.3): one song to the phone, no lists. singleCopied() follows.
    void copySingle(const QString& path);

    // Which song is which, for playing. Never null; empty while not connected. Any thread.
    std::shared_ptr<const Matches> matches() const;
    Song otherSong(const QString& id) const; // of the phone's library; empty id = not there

signals:
    void phaseChanged(dusktune::sync::SyncPhase phase);
    void planReady(const dusktune::sync::Plan& plan);
    void progressChanged(const dusktune::sync::Progress& progress);
    void finished(const dusktune::sync::SyncResult& result);
    void matchesChanged();
    void singleCopied(const QString& path, const QString& otherId, const QString& error); // error empty = fine

    // For the UI thread, which owns the library.
    void lookAgain(int look);                      // scan the music folders, then setLibrary(..., look)
    void songsArrived(const QStringList& paths, int look); // new files in SyncMusicFolder(): scan as above
    void listsArrived(const QStringList& lovedPaths, const QVector<dusktune::PlaylistData>& playlists); // merge (7.4), save at once

private:
    struct Private;
    std::unique_ptr<Private> d;
};

}
