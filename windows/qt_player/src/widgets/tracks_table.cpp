#include "dusktune/widgets/tracks_table.hpp"

#include "dusktune/theme.hpp"

#include <QCollator>
#include <QHash>
#include <QHeaderView>

#include <algorithm>
#include <numeric>
#include <vector>

namespace dusktune {

namespace {

// Each text's place in alphabetical order; the same place for texts that sort alike.
QVector<int> RankTexts(const QVector<QString>& texts)
{
    // Albums, artists and genres repeat a lot: each different text is compared once.
    QHash<QString, int> ids;
    ids.reserve(texts.size());
    QVector<int> idOf(texts.size());
    std::vector<std::pair<QCollatorSortKey, int>> keys;
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive); // "ABBA" and "Abba" are one artist, their albums in one order
    for (int i = 0; i < texts.size(); ++i)
    {
        auto it = ids.constFind(texts[i]);
        if (it == ids.constEnd())
        {
            it = ids.insert(texts[i], static_cast<int>(keys.size()));
            keys.emplace_back(collator.sortKey(texts[i]), it.value());
        }
        idOf[i] = it.value();
    }
    std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    QVector<int> rankOfId(static_cast<int>(keys.size()));
    int rank = 0;
    for (size_t k = 0; k < keys.size(); ++k)
    {
        if (k > 0 && keys[k - 1].first < keys[k].first)
        {
            ++rank;
        }
        rankOfId[keys[k].second] = rank;
    }
    QVector<int> ranks(texts.size());
    for (int i = 0; i < texts.size(); ++i)
    {
        ranks[i] = rankOfId[idOf[i]];
    }
    return ranks;
}

}

TracksModel::TracksModel(QObject* parent) : QAbstractTableModel(parent)
{
}

QString TracksModel::text(const Row& row, int column) const
{
    using namespace tracks_column;
    switch (column)
    {
        case Title:  return row.title;
        case Album:  return row.track.album;
        case Genre:  return row.genre;
        case Year:   return row.track.year > 0 ? QString::number(row.track.year) : QString();
        case Time:   return row.track.durationSeconds > 0 ? FormatDuration(static_cast<int>(row.track.durationSeconds)) : QString();
        case Artist: return row.track.artist;
        default:     return QString();
    }
}

void TracksModel::setRows(const QVector<Row>& rows)
{
    using namespace tracks_column;
    change([this, &rows]() {
        m_rows = rows;
        m_searchText.resize(rows.size());
        QVector<QString> fileNames(rows.size());
        for (int i = 0; i < rows.size(); ++i)
        {
            const TrackInfo& t = rows[i].track;
            // A line break between them: a search can't match across two fields.
            m_searchText[i] = (rows[i].title + '\n' + t.artist + '\n' + t.album).toLower();
            fileNames[i] = t.path.mid(t.path.lastIndexOf('/') + 1).toLower();
        }
        for (QVector<int>& ranks : m_ranks)
        {
            ranks.clear();
        }

        // File names usually start with the track number.
        const QVector<int>& artists = textRanks(Artist);
        const QVector<int>& albums = textRanks(Album);
        const QVector<int> files = RankTexts(fileNames);
        QVector<int> order(rows.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            if (artists[a] != artists[b])
            {
                return artists[a] < artists[b];
            }
            return albums[a] != albums[b] ? albums[a] < albums[b] : files[a] < files[b];
        });
        m_artistOrder.resize(rows.size());
        for (int place = 0; place < order.size(); ++place)
        {
            m_artistOrder[order[place]] = place;
        }
        sortRows();
        filterRows();
    });
}

void TracksModel::setFilter(const Filter& filter)
{
    change([this, &filter]() {
        m_filter = filter;
        m_filter.text = filter.text.trimmed().toLower();
        filterRows();
    });
}

void TracksModel::sort(int column, Qt::SortOrder order)
{
    m_sortColumn = column;
    m_sortOrder = order;
    change([this]() {
        sortRows();
        filterRows();
    });
}

const QVector<int>& TracksModel::textRanks(int column)
{
    QVector<int>& ranks = m_ranks[column];
    if (ranks.size() != m_rows.size())
    {
        QVector<QString> texts(m_rows.size());
        for (int i = 0; i < m_rows.size(); ++i)
        {
            texts[i] = text(m_rows[i], column);
        }
        ranks = RankTexts(texts);
    }
    return ranks;
}

void TracksModel::sortRows()
{
    using namespace tracks_column;
    // One number per song to sort by; ties go in the usual order.
    QVector<double> keys(m_rows.size());
    const QVector<int>* ranks = m_sortColumn == Title || m_sortColumn == Album || m_sortColumn == Genre ? &textRanks(m_sortColumn)
                                                                                                        : nullptr;
    for (int i = 0; i < m_rows.size(); ++i)
    {
        const TrackInfo& t = m_rows[i].track;
        switch (m_sortColumn)
        {
            case Year:  keys[i] = t.year; break;
            case Plays: keys[i] = playCount ? playCount(t.path) : 0; break;
            case Time:  keys[i] = t.durationSeconds; break;
            case Loved: keys[i] = isLoved && isLoved(t.path) ? 1 : 0; break;
            case Added: keys[i] = static_cast<double>(t.addedMs); break;
            default:    keys[i] = ranks ? (*ranks)[i] : m_artistOrder[i]; break;
        }
    }
    m_sorted.resize(m_rows.size());
    std::iota(m_sorted.begin(), m_sorted.end(), 0);
    const bool descending = m_sortOrder == Qt::DescendingOrder;
    std::sort(m_sorted.begin(), m_sorted.end(), [&](int a, int b) {
        if (keys[a] != keys[b])
        {
            return descending ? keys[a] > keys[b] : keys[a] < keys[b];
        }
        return m_artistOrder[a] < m_artistOrder[b];
    });
}

void TracksModel::filterRows()
{
    m_shown.clear();
    m_shown.reserve(m_sorted.size());
    for (int i : std::as_const(m_sorted))
    {
        const Row& row = m_rows.at(i);
        if ((m_filter.text.isEmpty() || m_searchText.at(i).contains(m_filter.text))
            && (m_filter.genre.isEmpty() || row.genre == m_filter.genre)
            && (m_filter.year == 0 || static_cast<int>(row.track.year) == m_filter.year)
            && (!m_filter.onlyPaths || m_filter.onlyPaths->contains(row.track.path)))
        {
            m_shown << i;
        }
    }
}

void TracksModel::change(const std::function<void()>& rebuild)
{
    if (aboutToChange)
    {
        aboutToChange();
    }
    // "Rows moved", not a reset: views keep their columns, scroll position and selection.
    emit layoutAboutToBeChanged({}, QAbstractItemModel::VerticalSortHint);
    const QModelIndexList before = persistentIndexList();
    QVector<QString> paths;
    paths.reserve(before.size());
    for (const QModelIndex& index : before)
    {
        paths << pathAt(index.row());
    }

    rebuild();

    if (!before.isEmpty())
    {
        QHash<QString, int> places;
        const QSet<QString> wanted(paths.constBegin(), paths.constEnd());
        for (int row = 0; row < m_shown.size(); ++row)
        {
            const QString& path = m_rows.at(m_shown[row]).track.path;
            if (wanted.contains(path))
            {
                places.insert(path, row);
            }
        }
        QModelIndexList after;
        after.reserve(before.size());
        for (int i = 0; i < before.size(); ++i)
        {
            const auto place = places.constFind(paths[i]);
            after << (place != places.constEnd() ? index(place.value(), before[i].column()) : QModelIndex());
        }
        changePersistentIndexList(before, after);
    }
    emit layoutChanged({}, QAbstractItemModel::VerticalSortHint);
}

QString TracksModel::pathAt(int row) const
{
    return row >= 0 && row < m_shown.size() ? m_rows[m_shown[row]].track.path : QString();
}

QString TracksModel::textAt(int row, int column) const
{
    return row >= 0 && row < m_shown.size() ? text(m_rows[m_shown[row]], column) : QString();
}

QSet<QString> TracksModel::values(int column) const
{
    QSet<QString> found;
    for (const Row& row : m_rows)
    {
        if (const QString value = text(row, column); !value.isEmpty())
        {
            found.insert(value);
        }
    }
    return found;
}

int TracksModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_shown.size());
}

int TracksModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : tracks_column::Count;
}

QVariant TracksModel::data(const QModelIndex& index, int role) const
{
    using namespace tracks_column;
    if (!index.isValid() || index.row() >= m_shown.size())
    {
        return QVariant();
    }
    const Row& row = m_rows[m_shown[index.row()]];
    switch (role)
    {
        case Qt::DisplayRole:
            return text(row, index.column());
        case kTrackPathRole:
            return index.column() == Title ? row.track.path : QVariant();
        case kTrackArtistRole:
            return index.column() == Title ? row.track.artist : QVariant();
        case kTrackNumberRole:
            return index.column() == Number ? index.row() + 1 : QVariant();
        case Qt::ToolTipRole:
            switch (index.column())
            {
                case Title: return theme::plainToolTip(row.track.artist.isEmpty() ? row.title : row.title + QStringLiteral(" — ") + row.track.artist);
                case Album: return theme::plainToolTip(row.track.album);
                case Genre: return theme::plainToolTip(row.genreTip);
                default:    return QVariant();
            }
        default:
            return QVariant();
    }
}

QVariant TracksModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    using namespace tracks_column;
    if (orientation != Qt::Horizontal)
    {
        return QVariant();
    }
    if (role == Qt::DisplayRole)
    {
        return m_headers.value(section);
    }
    if (role == Qt::TextAlignmentRole)
    {
        const bool right = section == Number || section == Plays || section == Time;
        return QVariant::fromValue((right ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    }
    return QVariant();
}

TracksTable::TracksTable(QWidget* parent) : QTableView(parent), m_model(new TracksModel(this))
{
    setModel(m_model);
    // After Select All, Qt only follows the first and last row when rows move, and selects what ends up between them.
    // Finishing the selection first makes it follow each row.
    m_model->aboutToChange = [this]() { selectionModel()->select(QItemSelection(), QItemSelectionModel::Select); };
}

int TracksTable::sortColumn() const
{
    return horizontalHeader()->sortIndicatorSection();
}

Qt::SortOrder TracksTable::sortOrder() const
{
    return horizontalHeader()->sortIndicatorOrder();
}

}
