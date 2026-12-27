#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace dusktune {

// A GIF or looping video shown instead of the visualizer's style, for trackPaths or, if global, for every
// song without its own. Like the Android app's CustomMedia, and separate from the video wallpapers.
struct VisualizerMediaEntry
{
    QString id;
    QString path;
    bool round = true; // cropped to a circle
    bool spin = true;  // turns while music plays, like a record
    QStringList trackPaths;
    bool global = false;

    bool isVideo() const; // by extension; anything else is an image (GIF, WebP, PNG...)
};

// visualizer_media.json next to Dusktune.ini.
class VisualizerMediaLibrary
{
public:
    void load();
    void save() const;

    QVector<VisualizerMediaEntry>& entries() { return m_entries; }
    const QVector<VisualizerMediaEntry>& entries() const { return m_entries; }

    // The song's own item (the first that lists it), else the global one; null = show the style.
    const VisualizerMediaEntry* resolveFor(const QString& trackPath) const;

    VisualizerMediaEntry* globalEntry();
    void setGlobalPath(const QString& path); // keeps the old global's shape and spin
    void clearGlobal();
    VisualizerMediaEntry& addEntry(const QString& path, const QStringList& trackPaths);
    void removeEntry(const QString& id);

private:
    QVector<VisualizerMediaEntry> m_entries;
};

}
