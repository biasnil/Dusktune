#include "dusktune/sync/sync_plan_list.hpp"

#include "dusktune/sync/sync_texts.hpp"
#include "dusktune/theme.hpp"

#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>

#include <algorithm>

namespace dusktune::sync {

namespace {

constexpr int kRowHeight = 46;
constexpr qint64 kLargestSize = qint64(1) << 40; // sizes come from the phone: their sum has to fit
constexpr int kOpenUpTo = 300; // songs; a longer plan starts with its groups closed

qint64 ShortBy(qint64 need, qint64 free)
{
    // Nothing goes there: fine, however full it is. Below 0: not known, so the copying finds out.
    return need <= 0 || free < 0 ? 0 : qMax<qint64>(0, need + kKeepFreeBytes - free);
}

QString DropText()
{
    return PlanList::tr("Don't ask again");
}

void DrawTick(QPainter* p, const QRect& box, Qt::CheckState state, const theme::Tokens& t)
{
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const bool filled = state != Qt::Unchecked;
    p->setPen(QPen(filled ? t.accent : t.muted, 1));
    p->setBrush(filled ? t.accent : t.surface);
    p->drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    if (filled)
    {
        QPen pen(t.accentText, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p->setPen(pen);
        const QRectF b(box);
        if (state == Qt::PartiallyChecked)
        {
            p->drawLine(QPointF(b.left() + 4, b.center().y()), QPointF(b.right() - 4, b.center().y()));
        }
        else
        {
            p->drawPolyline(QPolygonF({QPointF(b.left() + 3.5, b.top() + 8), QPointF(b.left() + 6.5, b.top() + 11),
                                       QPointF(b.left() + 12, b.top() + 5)}));
        }
    }
    p->restore();
}

}

void PlanModel::setPeerName(const QString& name)
{
    m_peer = PeerName(name);
    if (rowCount() > 0)
    {
        emit dataChanged(index(0), index(rowCount() - 1));
    }
}

void PlanModel::setPlan(const Plan& plan, bool keepTicks)
{
    QHash<QString, bool> chosen;
    if (keepTicks)
    {
        for (const Entry& entry : std::as_const(m_songs))
        {
            chosen.insert(key(entry.plan), entry.ticked);
        }
    }
    beginResetModel();
    m_songs.clear();
    m_songs.reserve(plan.songs.size());
    m_freeHere = plan.freeHere;
    m_freeThere = plan.freeThere;
    m_lists = plan.lists;
    QSet<QString> seen;
    QVector<QPair<QString, int>> order;
    order.reserve(plan.songs.size());
    for (const PlanSong& song : plan.songs)
    {
        const QString id = key(song);
        if (seen.contains(id))
        {
            continue;
        }
        seen.insert(id);
        Entry entry{song, chosen.value(id, !song.check)};
        entry.plan.song.title = PlainLine(song.song.title);
        entry.plan.song.artist = PlainLine(song.song.artist);
        entry.plan.song.size = qBound<qint64>(0, song.song.size, kLargestSize);
        order << qMakePair((entry.plan.song.artist + QChar(1) + entry.plan.song.title).toCaseFolded(), static_cast<int>(m_songs.size()));
        m_songs << entry;
    }
    std::sort(order.begin(), order.end());
    QVector<Entry> sorted;
    sorted.reserve(m_songs.size());
    for (const auto& [name, at] : std::as_const(order))
    {
        sorted << m_songs[at];
    }
    m_songs = sorted;
    if (!keepTicks || chosen.isEmpty())
    {
        for (GroupRows& group : m_groups)
        {
            group.open = m_songs.size() <= kOpenUpTo;
        }
    }
    rebuildGroups();
    endResetModel();
    emit totalsChanged();
}

void PlanModel::rebuildGroups()
{
    for (GroupRows& group : m_groups)
    {
        group.songs.clear();
        group.ticked = 0;
        group.bytes = 0;
    }
    m_here = m_there = 0;
    m_bytesHere = m_bytesThere = 0;
    for (int i = 0; i < m_songs.size(); ++i)
    {
        const PlanSong& song = m_songs[i].plan;
        GroupRows& group = m_groups[song.check ? ToCheck : song.toThisPc ? ToHere : ToThere];
        group.songs << i;
        if (m_songs[i].ticked)
        {
            ++group.ticked;
            group.bytes += song.song.size;
            (song.toThisPc ? m_here : m_there) += 1;
            (song.toThisPc ? m_bytesHere : m_bytesThere) += song.song.size;
        }
    }
}

PlanTotals PlanModel::totals() const
{
    PlanTotals t;
    t.here = m_here;
    t.there = m_there;
    t.bytesHere = m_bytesHere;
    t.bytesThere = m_bytesThere;
    t.unticked = static_cast<int>(m_groups[ToHere].songs.size() + m_groups[ToThere].songs.size())
                 - m_groups[ToHere].ticked - m_groups[ToThere].ticked;
    t.shortHere = ShortBy(m_bytesHere, m_freeHere);
    t.shortThere = ShortBy(m_bytesThere, m_freeThere);
    if (m_here + m_there == 0)
    {
        t.button = m_songs.isEmpty() && !m_lists ? PlanTotals::Button::Done : PlanTotals::Button::Continue;
    }
    else
    {
        t.button = t.unticked == 0 && m_groups[ToCheck].ticked == 0 ? PlanTotals::Button::CopyAllMissing : PlanTotals::Button::CopySome;
    }
    return t;
}

QSet<QString> PlanModel::tickedIds() const
{
    QSet<QString> ids;
    for (const Entry& entry : m_songs)
    {
        if (entry.ticked)
        {
            ids.insert(entry.plan.song.id);
        }
    }
    return ids;
}

QSet<QString> PlanModel::untickedMissing() const
{
    QSet<QString> ids;
    for (const Entry& entry : m_songs)
    {
        if (!entry.ticked && !entry.plan.check)
        {
            ids.insert(entry.plan.song.id);
        }
    }
    return ids;
}

void PlanModel::drop(const QSet<QString>& ids)
{
    beginResetModel();
    m_songs.erase(std::remove_if(m_songs.begin(), m_songs.end(), [&ids](const Entry& entry) { return ids.contains(entry.plan.song.id); }),
                  m_songs.end());
    rebuildGroups();
    endResetModel();
    emit totalsChanged();
}

int PlanModel::rowsOf(int group) const
{
    const GroupRows& g = m_groups[group];
    return g.songs.isEmpty() ? 0 : 1 + (g.open ? static_cast<int>(g.songs.size()) : 0);
}

int PlanModel::headingRow(int group) const
{
    int row = 0;
    for (int i = 0; i < group; ++i)
    {
        row += rowsOf(i);
    }
    return row;
}

int PlanModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : headingRow(GroupCount);
}

PlanModel::Place PlanModel::place(int row) const
{
    Place p;
    for (p.group = 0; p.group < GroupCount - 1 && row >= rowsOf(p.group); ++p.group)
    {
        row -= rowsOf(p.group);
    }
    p.row = row;
    p.song = row == 0 ? -1 : m_groups[p.group].songs[row - 1];
    return p;
}

QString PlanModel::idAt(const QModelIndex& index) const
{
    if (!index.isValid())
    {
        return QString();
    }
    const Place p = place(index.row());
    return p.song < 0 ? QString() : m_songs[p.song].plan.song.id;
}

QVariant PlanModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= rowCount())
    {
        return QVariant();
    }
    const Place p = place(index.row());
    const GroupRows& group = m_groups[p.group];
    const auto direction = [this](bool toHere) { return toHere ? tr("To this PC") : tr("To %1").arg(m_peer); };
    if (p.song < 0)
    {
        const QString title = p.group == ToCheck ? tr("To check") : direction(p.group == ToHere);
        const int count = static_cast<int>(group.songs.size());
        const QString details = group.ticked == count
            ? tr("%1 (%2)").arg(SongsText(count), SizeText(group.bytes))
            : group.ticked == 0 ? tr("0 of %1 chosen").arg(SongsText(count))
                                : tr("%1 of %2 chosen (%3)").arg(QLocale().toString(group.ticked), SongsText(count), SizeText(group.bytes));
        switch (role)
        {
            case Qt::DisplayRole: return title;
            case Details: return details;
            case Qt::AccessibleTextRole: return QString(title + QStringLiteral(", ") + details);
            case Qt::AccessibleDescriptionRole: return group.open ? tr("Songs shown") : tr("Songs hidden");
            case Qt::CheckStateRole:
                return static_cast<int>(group.ticked == 0 ? Qt::Unchecked : group.ticked == count ? Qt::Checked : Qt::PartiallyChecked);
            case IsHeading: return true;
            case IsOpen: return group.open;
            default: return QVariant();
        }
    }
    const Entry& entry = m_songs[p.song];
    const Song& song = entry.plan.song;
    const auto details = [&]() {
        QStringList parts;
        if (entry.plan.check)
        {
            parts << direction(entry.plan.toThisPc); // both directions are in one group here
        }
        parts << (song.artist.isEmpty() ? tr("Unknown artist") : song.artist);
        if (song.size > 0)
        {
            parts << SizeText(song.size);
        }
        return parts.join(QStringLiteral(" · "));
    };
    switch (role)
    {
        case Qt::DisplayRole: return song.title.isEmpty() ? tr("Unknown title") : song.title;
        case Details: return details();
        case Qt::ToolTipRole: return QString(song.title.toHtmlEscaped() + QStringLiteral("<br>") + details().toHtmlEscaped());
        case Qt::AccessibleTextRole: return QString(song.title + QStringLiteral(", ") + details());
        case Qt::CheckStateRole: return static_cast<int>(entry.ticked ? Qt::Checked : Qt::Unchecked);
        case IsHeading: return false;
        default: return QVariant();
    }
}

void PlanModel::setTicked(int at, bool ticked)
{
    Entry& entry = m_songs[at];
    if (entry.ticked == ticked)
    {
        return;
    }
    entry.ticked = ticked;
    const PlanSong& song = entry.plan;
    const int step = ticked ? 1 : -1;
    GroupRows& group = m_groups[song.check ? ToCheck : song.toThisPc ? ToHere : ToThere];
    group.ticked += step;
    group.bytes += step * song.song.size;
    (song.toThisPc ? m_here : m_there) += step;
    (song.toThisPc ? m_bytesHere : m_bytesThere) += step * song.song.size;
}

bool PlanModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if (role != Qt::CheckStateRole || !index.isValid())
    {
        return false;
    }
    const bool ticked = value.toInt() == Qt::Checked;
    const Place p = place(index.row());
    const int heading = headingRow(p.group);
    if (p.song < 0)
    {
        for (const int song : std::as_const(m_groups[p.group].songs))
        {
            setTicked(song, ticked);
        }
        emit dataChanged(this->index(heading), this->index(heading + rowsOf(p.group) - 1));
    }
    else
    {
        setTicked(p.song, ticked);
        emit dataChanged(index, index);
        emit dataChanged(this->index(heading), this->index(heading));
    }
    emit totalsChanged();
    return true;
}

void PlanModel::toggle(const QModelIndex& index)
{
    setData(index, index.data(Qt::CheckStateRole).toInt() == Qt::Checked ? Qt::Unchecked : Qt::Checked, Qt::CheckStateRole);
}

void PlanModel::setOpen(const QModelIndex& index, bool open)
{
    const Place p = place(index.row());
    GroupRows& group = m_groups[p.group];
    if (group.open == open)
    {
        return;
    }
    const int heading = headingRow(p.group);
    const int count = static_cast<int>(group.songs.size());
    if (open)
    {
        beginInsertRows(QModelIndex(), heading + 1, heading + count);
        group.open = true;
        endInsertRows();
    }
    else
    {
        beginRemoveRows(QModelIndex(), heading + 1, heading + count);
        group.open = false;
        endRemoveRows();
    }
    emit dataChanged(this->index(heading), this->index(heading));
}

Qt::ItemFlags PlanModel::flags(const QModelIndex& index) const
{
    return index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable : Qt::NoItemFlags;
}

QRect PlanDelegate::dropArea(const QRect& row, const QFontMetrics& metrics)
{
    const int width = metrics.horizontalAdvance(DropText()) + 20;
    return QRect(row.right() - width - 4, row.top(), width, row.height());
}

QSize PlanDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const
{
    return QSize(200, kRowHeight);
}

void PlanDelegate::paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const
{
    const theme::Tokens& t = theme::tokens(IsDark());
    const QRect row = option.rect;
    const bool heading = index.data(PlanModel::IsHeading).toBool();
    const auto state = static_cast<Qt::CheckState>(index.data(Qt::CheckStateRole).toInt());
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    if (heading || option.state & QStyle::State_MouseOver)
    {
        p->setPen(Qt::NoPen);
        p->setBrush(heading ? t.surfaceHi : t.surface);
        p->drawRoundedRect(row.adjusted(0, 1, 0, -1), 8, 8);
    }
    if (option.state & QStyle::State_HasFocus && option.widget && option.widget->hasFocus())
    {
        p->setPen(t.accent);
        p->setBrush(Qt::NoBrush);
        p->drawRoundedRect(QRectF(row).adjusted(0.5, 1.5, -0.5, -1.5), 8, 8);
    }
    DrawTick(p, QRect(row.left() + 13, row.center().y() - 7, 16, 16), state, t);

    const QString text = index.data(Qt::DisplayRole).toString();
    const QString details = index.data(PlanModel::Details).toString();
    QFont small = option.font;
    small.setPixelSize(11);
    if (heading)
    {
        QFont bold = option.font;
        bold.setWeight(QFont::DemiBold);
        const int chevron = row.right() - 28;
        const QFontMetrics detailMetrics(option.font);
        const int detailWidth = qMin(detailMetrics.horizontalAdvance(details) + 2, row.width() / 2);
        const QRect detailRect(chevron - 12 - detailWidth, row.top(), detailWidth, row.height());
        const QRect titleRect(row.left() + 42, row.top(), detailRect.left() - row.left() - 54, row.height());
        p->setFont(bold);
        p->setPen(t.text);
        p->drawText(titleRect, Qt::AlignVCenter | Qt::TextSingleLine, QFontMetrics(bold).elidedText(text, Qt::ElideRight, titleRect.width()));
        p->setFont(option.font);
        p->setPen(t.muted);
        p->drawText(detailRect, Qt::AlignVCenter | Qt::AlignRight | Qt::TextSingleLine, detailMetrics.elidedText(details, Qt::ElideRight, detailWidth));
        p->translate(chevron + 8, row.center().y() + 1);
        p->rotate(index.data(PlanModel::IsOpen).toBool() ? 90 : 0);
        p->setPen(QPen(t.muted, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->setBrush(Qt::NoBrush);
        p->drawPolyline(QPolygonF({QPointF(-2.5, -5), QPointF(2.5, 0), QPointF(-2.5, 5)}));
        p->restore();
        return;
    }
    int right = row.right() - 12;
    if (state == Qt::Unchecked)
    {
        const QRect drop = dropArea(row, QFontMetrics(small));
        p->setFont(small);
        p->setPen(t.accent);
        p->drawText(drop, Qt::AlignCenter | Qt::TextSingleLine, DropText());
        right = drop.left() - 6;
    }
    const int left = row.left() + 42;
    p->setFont(option.font);
    p->setPen(t.text);
    p->drawText(QRect(left, row.top() + 5, right - left, 19), Qt::AlignVCenter | Qt::TextSingleLine,
                QFontMetrics(option.font).elidedText(text, Qt::ElideRight, right - left));
    p->setFont(small);
    p->setPen(t.muted);
    p->drawText(QRect(left, row.top() + 24, right - left, 16), Qt::AlignVCenter | Qt::TextSingleLine,
                QFontMetrics(small).elidedText(details, Qt::ElideRight, right - left));
    p->restore();
}

PlanList::PlanList(PlanModel* model, QWidget* parent) : QListView(parent), m_plan(model)
{
    setModel(model);
    setItemDelegate(new PlanDelegate(this));
    setUniformItemSizes(true);
    setSelectionMode(QAbstractItemView::NoSelection);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setMouseTracking(true);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    MakeKeyboardFriendly(this);
    setFocusPolicy(Qt::StrongFocus);
}

void PlanList::mousePressEvent(QMouseEvent* event)
{
    m_pressed = event->button() == Qt::LeftButton ? indexAt(event->position().toPoint()) : QModelIndex();
    if (m_pressed.isValid())
    {
        setCurrentIndex(m_pressed);
    }
}

void PlanList::mouseDoubleClickEvent(QMouseEvent* event)
{
    mousePressEvent(event); // two quick clicks are two clicks
}

void PlanList::mouseReleaseEvent(QMouseEvent* event)
{
    const QPoint at = event->position().toPoint();
    const QModelIndex index = indexAt(at);
    if (event->button() != Qt::LeftButton || !index.isValid() || index != m_pressed)
    {
        return;
    }
    const QRect row = visualRect(index);
    QFont small = font();
    small.setPixelSize(11);
    if (index.data(PlanModel::IsHeading).toBool() && !PlanDelegate::tickArea(row).contains(at))
    {
        m_plan->setOpen(index, !index.data(PlanModel::IsOpen).toBool());
    }
    else if (!index.data(PlanModel::IsHeading).toBool() && index.data(Qt::CheckStateRole).toInt() == Qt::Unchecked
             && PlanDelegate::dropArea(row, QFontMetrics(small)).contains(at))
    {
        emit dropRequested(m_plan->idAt(index));
    }
    else
    {
        m_plan->toggle(index);
    }
}

void PlanList::keyPressEvent(QKeyEvent* event)
{
    const QModelIndex index = currentIndex();
    const bool heading = index.data(PlanModel::IsHeading).toBool();
    if (index.isValid() && event->key() == Qt::Key_Space)
    {
        m_plan->toggle(index);
    }
    else if (index.isValid() && heading && (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right))
    {
        m_plan->setOpen(index, event->key() == Qt::Key_Right);
    }
    else if (index.isValid() && !heading && event->key() == Qt::Key_Delete)
    {
        emit dropRequested(m_plan->idAt(index));
    }
    else
    {
        QListView::keyPressEvent(event);
    }
}

void PlanList::contextMenuEvent(QContextMenuEvent* event)
{
    const bool byKey = event->reason() == QContextMenuEvent::Keyboard;
    const QPersistentModelIndex index = byKey ? currentIndex() : indexAt(event->pos());
    if (!index.isValid())
    {
        return;
    }
    QMenu menu(this);
    const bool ticked = index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
    if (index.data(PlanModel::IsHeading).toBool())
    {
        menu.addAction(tr("Tick all"), this, [this, index]() { m_plan->setData(index, Qt::Checked, Qt::CheckStateRole); });
        menu.addAction(tr("Untick all"), this, [this, index]() { m_plan->setData(index, Qt::Unchecked, Qt::CheckStateRole); });
    }
    else
    {
        menu.addAction(ticked ? tr("Untick") : tr("Tick"), this, [this, index]() { m_plan->toggle(index); });
        menu.addAction(DropText(), this, [this, index]() { emit dropRequested(m_plan->idAt(index)); });
    }
    menu.exec(byKey ? viewport()->mapToGlobal(visualRect(index).center()) : event->globalPos());
}

}
