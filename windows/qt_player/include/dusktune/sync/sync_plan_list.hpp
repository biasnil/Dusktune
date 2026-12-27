#pragma once

#include <QAbstractListModel>
#include <QListView>
#include <QSet>
#include <QStyledItemDelegate>

#include <array>

#include "dusktune/sync/sync_types.hpp"

namespace dusktune::sync {

struct PlanTotals
{
    enum class Button { CopyAllMissing, CopySome, Continue, Done };

    int here = 0, there = 0; // ticked songs
    qint64 bytesHere = 0, bytesThere = 0;
    int unticked = 0;        // missing songs the user unticked
    qint64 shortHere = 0, shortThere = 0; // bytes too few; 0 = enough
    Button button = Button::Continue;
};

// A heading for each group, and under an open one its songs.
// Made for tens of thousands: a tick changes running totals, it doesn't count the list again.
class PlanModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Group { ToHere, ToThere, ToCheck, GroupCount };
    enum Role { IsHeading = Qt::UserRole + 1, Details, IsOpen };

    explicit PlanModel(QObject* parent = nullptr) : QAbstractListModel(parent) {}

    void setPeerName(const QString& name);
    // `keepTicks`: a new plan of the same sync, so what the user chose stays.
    void setPlan(const Plan& plan, bool keepTicks);
    PlanTotals totals() const;
    QSet<QString> tickedIds() const;
    QSet<QString> untickedMissing() const;
    void drop(const QSet<QString>& ids); // "Don't ask again" leaves the list at once
    QString idAt(const QModelIndex& index) const; // empty for a heading
    bool isEmpty() const { return m_songs.isEmpty(); }
    int checkCount() const { return static_cast<int>(m_groups[ToCheck].songs.size()); }
    void toggle(const QModelIndex& index);
    void setOpen(const QModelIndex& heading, bool open);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

signals:
    void totalsChanged();

private:
    struct Entry
    {
        PlanSong plan;
        bool ticked = false;
    };
    struct GroupRows
    {
        QVector<int> songs; // indexes into m_songs
        int ticked = 0;
        qint64 bytes = 0; // of the ticked ones
        bool open = true;
    };
    struct Place
    {
        int group = 0;
        int song = -1; // index into m_songs, -1 = the heading
        int row = 0;   // in the group
    };

    Place place(int row) const;
    int headingRow(int group) const;
    int rowsOf(int group) const;
    void rebuildGroups();
    void setTicked(int song, bool ticked);
    static QString key(const PlanSong& song) { return (song.toThisPc ? 'h' : 't') + song.song.id; }

    QVector<Entry> m_songs;
    std::array<GroupRows, GroupCount> m_groups;
    QString m_peer;
    qint64 m_freeHere = 0, m_freeThere = 0;
    bool m_lists = true;
    int m_here = 0, m_there = 0;
    qint64 m_bytesHere = 0, m_bytesThere = 0;
};

class PlanDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    static QRect tickArea(const QRect& row) { return QRect(row.left(), row.top(), 40, row.height()); }
    static QRect dropArea(const QRect& row, const QFontMetrics& metrics);

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    // The view decides what a click or a key does.
    bool editorEvent(QEvent*, QAbstractItemModel*, const QStyleOptionViewItem&, const QModelIndex&) override { return false; }
};

class PlanList : public QListView
{
    Q_OBJECT

public:
    explicit PlanList(PlanModel* model, QWidget* parent = nullptr);

signals:
    void dropRequested(const QString& id);

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    PlanModel* m_plan;
    QPersistentModelIndex m_pressed;
};

}
