#pragma once

#include <QDialog>
#include <QVector>
#include "dusktune/track_info.hpp"

class QListWidget;

namespace dusktune {

// For "Add Wallpaper..." (nothing checked) and "Edit Tracks..." (the entry's tracks checked).
class WallpaperTrackPickerDialog : public QDialog
{
    Q_OBJECT

public:
    // Empty `title` = "Choose tracks for this wallpaper"; the visualizer's GIFs and videos have their own.
    WallpaperTrackPickerDialog(const QVector<TrackInfo>& allTracks,
        const QStringList& initiallyChecked, QWidget* parent = nullptr, const QString& title = QString());

    QStringList resultTrackPaths() const;

private:
    QListWidget* m_trackList = nullptr;
};

}
