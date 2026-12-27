#pragma once

#include <QDialog>
#include <QVector>
#include <QString>

class QListWidget;

namespace dusktune {

struct MusicBrainzCandidate
{
    QString title;
    QString artist;
    QString album;
    unsigned int year = 0;
};

// The user picks: the top match can be the wrong song.
class MusicBrainzResultDialog : public QDialog
{
    Q_OBJECT

public:
    MusicBrainzResultDialog(const QVector<MusicBrainzCandidate>& candidates, QWidget* parent = nullptr);

    int selectedIndex() const;

private:
    QListWidget* m_list = nullptr;
};

}
