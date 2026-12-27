#pragma once

#include <QDialog>
#include <QVector>

#include "dusktune/track_info.hpp"
#include "dusktune/visualizer_media.hpp"

class QFrame;
class QVBoxLayout;

namespace dusktune {

// Settings > Visualizer > Custom GIFs and Videos. Edits the library in place; the caller saves it afterwards.
class VisualizerMediaDialog : public QDialog
{
public:
    VisualizerMediaDialog(VisualizerMediaLibrary& library, const QVector<TrackInfo>& allTracks, QWidget* parent = nullptr);

private:
    void refresh();
    QFrame* makeCard(const VisualizerMediaEntry& entry);
    VisualizerMediaEntry* entryById(const QString& id);
    void chooseGlobal();
    void addEntry();
    void editSongs(const QString& id);
    void removeEntry(const QString& id);
    QString chooseFile();

    VisualizerMediaLibrary& m_library;
    QVector<TrackInfo> m_allTracks;
    QVBoxLayout* m_globalBox = nullptr;
    QVBoxLayout* m_entriesBox = nullptr;
};

}
