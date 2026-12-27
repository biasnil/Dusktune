#pragma once

#include <QDialog>
#include <QVector>
#include "dusktune/track_info.hpp"

class QLineEdit;
class QListWidget;

namespace dusktune {

class CreatePlaylistDialog : public QDialog
{
    Q_OBJECT

public:
    CreatePlaylistDialog(const QVector<TrackInfo>& allTracks, QWidget* parent = nullptr);

    QString resultName() const;
    QStringList resultTrackPaths() const;

private:
    void tryAccept();

    QLineEdit* m_nameEdit = nullptr;
    QListWidget* m_trackList = nullptr;
};

}
