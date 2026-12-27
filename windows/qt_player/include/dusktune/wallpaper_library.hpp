#pragma once

#include <QVector>
#include "dusktune/wallpaper_data.hpp"

namespace dusktune {

// The global wallpaper video and the ones for chosen tracks, in wallpapers.json. No Qt widgets.
class WallpaperLibrary
{
public:
    // False if there's no file to read, as on the first run.
    bool load();

    // False if the file couldn't be written.
    bool save() const;

    QString globalVideoPath() const { return m_globalVideoPath; }
    void setGlobalVideoPath(const QString& path) { m_globalVideoPath = path; }

    // Mutable: the wallpaper dialogs edit in place.
    QVector<WallpaperEntry>& entries() { return m_entries; }
    const QVector<WallpaperEntry>& entries() const { return m_entries; }

    // The caller fills in videoPath and trackPaths.
    WallpaperEntry& addEntry();
    void removeEntryAt(int index);

    // The first entry that lists the track, else the global video, which may be empty (no wallpaper).
    QString resolveVideoFor(const QString& trackPath) const;

private:
    static QString wallpapersJsonPath();

    QString m_globalVideoPath;
    QVector<WallpaperEntry> m_entries;
};

}
