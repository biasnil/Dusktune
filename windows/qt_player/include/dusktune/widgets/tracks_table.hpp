#pragma once

#include "dusktune/track_info.hpp"

#include <QAbstractTableModel>
#include <QSet>
#include <QTableView>
#include <QVector>

#include <functional>
#include <optional>

namespace dusktune {

// Artist and Added are hidden: they're there to sort by.
namespace tracks_column {
enum : int { Number, Title, Album, Genre, Year, Plays, Time, Loved, Artist, Added, Count };
}
constexpr int kTrackPathRole = Qt::UserRole;        // Title column: the file
constexpr int kTrackArtistRole = Qt::UserRole + 1;  // Title column: the line under the title
constexpr int kTrackNumberRole = Qt::UserRole + 2;  // Number column: the position shown

// Text is sorted once per column and searched in one prepared string per song, so tens of thousands stay fast.
// The selection follows its songs.
class TracksModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    struct Row
    {
        TrackInfo track;
        QString title; // or the file name
        QString genre; // as shown: the file's, or the detected one
        QString genreTip;
    };
    struct Filter
    {
        QString text;                          // in the title, artist or album
        QString genre;                         // empty = any
        int year = 0;                          // 0 = any
        std::optional<QSet<QString>> onlyPaths; // unset = any
    };

    explicit TracksModel(QObject* parent = nullptr);

    void setHeaders(const QStringList& headers) { m_headers = headers; }
    void setRows(const QVector<Row>& rows);
    void setFilter(const Filter& filter);

    // Live values the store keeps, asked for when sorting by them.
    std::function<bool(const QString&)> isLoved;
    std::function<int(const QString&)> playCount;
    std::function<void()> aboutToChange; // before the rows move

    QString pathAt(int row) const;
    QString textAt(int row, int column) const;
    QSet<QString> values(int column) const; // every different text in it, hidden songs included

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

private:
    QString text(const Row& row, int column) const;
    const QVector<int>& textRanks(int column); // each row's place in that column's alphabetical order
    void sortRows();                           // -> m_sorted
    void filterRows();                         // m_sorted -> m_shown
    void change(const std::function<void()>& rebuild); // keeps the selection on its songs

    QStringList m_headers;
    QVector<Row> m_rows;
    QVector<QString> m_searchText; // per row, lower case
    QVector<int> m_ranks[tracks_column::Count];
    QVector<int> m_artistOrder;    // per row: its place by artist, album, file name (also what breaks ties)
    QVector<int> m_sorted;         // every row, in order
    QVector<int> m_shown;          // the ones the filter lets through
    Filter m_filter;
    int m_sortColumn = tracks_column::Artist;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
};

class TracksTable : public QTableView
{
    Q_OBJECT

public:
    explicit TracksTable(QWidget* parent = nullptr);

    TracksModel* tracks() const { return m_model; }
    int rowCount() const { return m_model->rowCount(); }
    int sortColumn() const; // the header's
    Qt::SortOrder sortOrder() const;

private:
    TracksModel* m_model;
};

}
