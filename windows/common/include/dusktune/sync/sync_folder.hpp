#pragma once

#include <QString>
#include <QStringList>

#include <atomic>

namespace dusktune::sync {

// For songs from the phone: Music\Dusktune Sync, or Music\AudioForge Sync if it's there from before the new name,
// because playlists and play counts point into it.
QString SyncMusicFolder();
QString OldSyncMusicFolder(); // the second one, there or not

// Free space on the disk that holds `folder`, which needn't exist yet; -1 = can't be read.
qint64 FreeBytes(const QString& folder);

// Makes `folder` if needed and tries a file in it, since Windows' ransomware protection blocks Music for unknown apps.
// `id` names that file. On a worker thread.
bool CanAddFiles(const QString& folder, const QString& id);

// Those of Sync's seven that this PC can play; `hello` names them to the phone.
QStringList PlayableExtensions();

// Moves `part` into `folder` under a safe, free name (7.3): "name.ext", "name (2).ext"... From another disk it goes
// through a temporary name (from `id`), so no half song shows up. Empty = nothing was added. Blocks.
QString SaveSong(const QString& part, const QString& folder, const QString& name, const QString& ext, const QString& id,
                 const std::atomic<bool>& cancelled);

}
