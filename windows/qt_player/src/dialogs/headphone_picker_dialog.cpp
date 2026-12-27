#include "dusktune/dialogs/headphone_picker_dialog.hpp"
#include "dusktune/theme.hpp"
#include "dusktune/widgets/online_views.hpp"

#include <QAbstractListModel>
#include <QApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

namespace dusktune {

// Every match is listed: the view only asks for the rows on screen.
class HeadphoneListModel : public QAbstractListModel
{
public:
    enum Role { SourceLine = Qt::UserRole + 1, Id };

    HeadphoneListModel(const QVector<HeadphoneEntry>& entries, QObject* parent)
        : QAbstractListModel(parent), m_entries(entries)
    {
    }

    void setRows(const QVector<int>& rows)
    {
        beginResetModel();
        m_rows = rows;
        endResetModel();
    }

    int rowOf(const QString& id) const
    {
        for (int row = 0; row < m_rows.size(); ++row)
        {
            if (m_entries[m_rows[row]].id == id)
            {
                return row;
            }
        }
        return -1;
    }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_rows.size())
        {
            return QVariant();
        }
        const HeadphoneEntry& entry = m_entries[m_rows[index.row()]];
        switch (role)
        {
            case Qt::DisplayRole: return entry.name;
            case Qt::AccessibleTextRole: return entry.name + ", " + HeadphoneSourceLine(entry.source, entry.kind);
            case SourceLine: return HeadphoneSourceLine(entry.source, entry.kind);
            case Id: return entry.id;
            default: return QVariant();
        }
    }

private:
    const QVector<HeadphoneEntry>& m_entries;
    QVector<int> m_rows;
};

namespace {

// The model over who measured it, with a check beside the one in use.
class HeadphoneRowDelegate : public QStyledItemDelegate
{
public:
    HeadphoneRowDelegate(const QString& currentId, QObject* parent) : QStyledItemDelegate(parent), m_currentId(currentId) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override
    {
        return QSize(100, option.fontMetrics.height() * 2 + 18);
    }

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const QPalette palette = QApplication::palette();
        const QColor accent = palette.color(QPalette::Highlight);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const bool selected = option.state & QStyle::State_Selected;
        if (selected || (option.state & QStyle::State_MouseOver))
        {
            p->setPen(Qt::NoPen);
            p->setBrush(palette.color(selected ? QPalette::AlternateBase : QPalette::Base));
            p->drawRoundedRect(QRectF(option.rect).adjusted(0, 1, 0, -1), 8, 8);
        }

        QRect text = option.rect.adjusted(12, 8, -12, -8);
        const bool inUse = !m_currentId.isEmpty() && index.data(HeadphoneListModel::Id).toString() == m_currentId;
        if (inUse)
        {
            const QRect check(text.right() - 17, text.center().y() - 8, 18, 18);
            theme::icon(theme::Icon::CheckCircle, accent, QColor(), QColor(), 18).paint(p, check);
            text.setRight(check.left() - 10);
        }
        p->setFont(option.font);
        p->setPen(inUse ? accent : palette.color(QPalette::Text));
        p->drawText(QRect(text.left(), text.top(), text.width(), option.fontMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    option.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight, text.width()));

        QFont small = option.font;
        small.setPixelSize(11);
        const QFontMetrics smallMetrics(small);
        p->setFont(small);
        p->setPen(palette.color(QPalette::PlaceholderText));
        p->drawText(QRect(text.left(), text.bottom() - smallMetrics.height() + 1, text.width(), smallMetrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    smallMetrics.elidedText(index.data(HeadphoneListModel::SourceLine).toString(), Qt::ElideRight, text.width()));
        p->restore();
    }

private:
    QString m_currentId;
};

}

HeadphonePickerDialog::HeadphonePickerDialog(const QString& currentId, QWidget* parent)
    : QDialog(parent), m_entries(ReadHeadphoneList()), m_currentId(currentId)
{
    setWindowTitle(tr("Choose your headphones"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    resize(560, 600);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(22, 20, 22, 18);
    l->setSpacing(12);
    auto* heading = new QLabel(tr("Choose your headphones"));
    heading->setObjectName("PanelTitle");
    l->addWidget(heading);

    m_search = new QLineEdit();
    m_search->setPlaceholderText(tr("Search, e.g. Sony WH-1000XM4"));
    m_search->setAccessibleName(tr("Search headphones"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(theme::icon(theme::Icon::Search, QApplication::palette().color(QPalette::PlaceholderText), QColor(), QColor(), 15),
                        QLineEdit::LeadingPosition);
    m_search->installEventFilter(this);
    l->addWidget(m_search);

    m_model = new HeadphoneListModel(m_entries, this);
    m_list = new QListView();
    m_list->setAccessibleName(tr("Headphones"));
    m_list->setModel(m_model);
    m_list->setItemDelegate(new HeadphoneRowDelegate(currentId, m_list));
    m_list->setUniformItemSizes(true); // thousands of rows: measure one
    m_list->setMouseTracking(true);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    l->addWidget(m_list, 1);
    m_empty = new QLabel(tr("No headphones match. Try fewer words, like just the brand."));
    m_empty->setObjectName("MutedLabel");
    m_empty->setWordWrap(true);
    m_empty->setAlignment(Qt::AlignCenter);
    l->addWidget(m_empty, 1);

    auto* bottom = new QHBoxLayout();
    m_count = new QLabel();
    m_count->setObjectName("PageSubtitle");
    bottom->addWidget(m_count);
    bottom->addStretch();
    auto* cancel = OnlineButton(tr("Cancel"));
    cancel->setAutoDefault(false); // Enter picks the selected headphones
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    bottom->addWidget(cancel);
    l->addLayout(bottom);

    connect(m_search, &QLineEdit::textChanged, this, &HeadphonePickerDialog::search);
    connect(m_search, &QLineEdit::returnPressed, this, [this]() { choose(m_list->currentIndex()); });
    connect(m_list, &QListView::clicked, this, &HeadphonePickerDialog::choose);
    connect(m_list, &QListView::activated, this, &HeadphonePickerDialog::choose);
    search(QString());
    m_search->setFocus();
}

void HeadphonePickerDialog::search(const QString& query)
{
    const QVector<int> found = SearchHeadphones(m_entries, query);
    m_model->setRows(found);
    m_list->setVisible(!found.isEmpty());
    m_empty->setVisible(found.isEmpty());
    m_count->setText(tr("%1 headphones").arg(QLocale().toString(found.size())));

    // Something is always selected, so Enter works: the one in use, or the best match.
    const int inUse = query.trimmed().isEmpty() ? m_model->rowOf(m_currentId) : -1;
    const QModelIndex current = m_model->index(qMax(0, inUse), 0);
    m_list->setCurrentIndex(current);
    m_list->scrollTo(current, inUse >= 0 ? QAbstractItemView::PositionAtCenter : QAbstractItemView::EnsureVisible);
}

void HeadphonePickerDialog::choose(const QModelIndex& index)
{
    if (!index.isValid() || !m_chosenId.isEmpty()) // a double click reports twice
    {
        return;
    }
    m_chosenId = index.data(HeadphoneListModel::Id).toString();
    accept();
}

bool HeadphonePickerDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_search && event->type() == QEvent::KeyPress)
    {
        switch (static_cast<QKeyEvent*>(event)->key())
        {
            case Qt::Key_Up:
            case Qt::Key_Down:
            case Qt::Key_PageUp:
            case Qt::Key_PageDown:
                QApplication::sendEvent(m_list, event);
                return true;
            default:
                break;
        }
    }
    return QDialog::eventFilter(watched, event);
}

}
