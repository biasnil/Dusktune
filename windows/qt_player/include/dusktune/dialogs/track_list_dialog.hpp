#pragma once

#include <QDialog>
#include <QVector>
#include "dusktune/track_info.hpp"

class QListWidget;

namespace dusktune {

// Double-click plays a track and queues the rest. `emptyText` is shown instead of an empty list.
class TrackListDialog : public QDialog
{
    Q_OBJECT

public:
    TrackListDialog(const QString& title, const QVector<TrackInfo>& tracks, QWidget* parent = nullptr,
                    const QString& emptyText = QString());

    QString chosenPath() const { return m_chosenPath; }

private:
    QString m_chosenPath;
};

}
