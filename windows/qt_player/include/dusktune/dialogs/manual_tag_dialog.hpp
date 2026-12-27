#pragma once

#include <QDialog>
#include <QMap>
#include <QString>
#include <QByteArray>
#include <functional>

class QVBoxLayout;
class QScrollArea;
class QLabel;
class QLineEdit;
class QWidget;

namespace dusktune {

// One row per tag; a row's X drops the tag on save.
// It never goes online itself: PlayerWindow does the lookups and hands in the results.
class ManualTagDialog : public QDialog
{
    Q_OBJECT

public:
    // `coverArt` may be empty.
    ManualTagDialog(const QString& path, const QMap<QString, QString>& tags,
                     const QByteArray& coverArt, QWidget* parent = nullptr);

    // Fills in the MusicBrainz candidate the user picked, adding the rows that are missing.
    void applyLookupResult(const QString& title, const QString& artist,
                            const QString& album, unsigned int year);

    // Replaces how Save writes the tags (default: WriteAllTags on the dialog's path).
    // PlayerWindow uses it to take the playing track's file from the audio engine first.
    using SaveFunction = std::function<bool(const QMap<QString, QString>& tags)>;
    void setSaveFunction(SaveFunction saveFunction) { m_saveFunction = std::move(saveFunction); }

    // `fillValue` (the subgenre, else the broad genre) goes into the GENRE field when the user asks for it.
    void setDetectedGenre(const QString& label, const QString& fillValue);

    // "Find missing info": tagValue is the unsaved text; fillMissing fills only empty fields and returns how many.
    QString tagValue(const QString& key) const;
    int fillMissing(const QMap<QString, QString>& found);
    void setFindStatus(const QString& text); // "Looking..." / "Filled 3 fields from Deezer."

signals:
    // PlayerWindow looks the song up and calls applyLookupResult() with the chosen candidate.
    void fillFromInternetRequested();
    void findMissingInfoRequested(); // Apple, then Deezer (PlayerWindow does the lookup)

private:
    struct TagRow
    {
        QWidget* container = nullptr;
        QString key;
        QLineEdit* valueEdit = nullptr;
        bool isCore = false; // Title, Artist, Album...: shown even when empty, and can't be deleted
    };

    void addTagRow(const QString& key, const QString& value, bool isCore = false);
    void removeTagRow(QWidget* container);
    void setOrAddTag(const QString& key, const QString& value);
    void promptForNewTag();
    void trySave();

    QString m_path;
    SaveFunction m_saveFunction;
    QVBoxLayout* m_rowsLayout = nullptr;
    QVBoxLayout* m_outerLayout = nullptr;
    QVector<TagRow> m_rows;
    QLabel* m_findStatus = nullptr;
};

}