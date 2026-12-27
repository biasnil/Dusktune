#include "dusktune/dialogs/audiobook_dialog.hpp"
#include "dusktune/widgets/online_views.hpp"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

namespace dusktune {

namespace {

enum : int
{
    kPathRole = Qt::UserRole + 1,
    kSecondsRole,
    kTimeRole,    // the text on the right
    kInsideRole,  // bool: a chapter inside a part, indented
    kCurrentRole, // bool: playing now
    kIdRole,      // a bookmark's id
    kNoteRole,    // a bookmark's note
};

constexpr int kRowHeight = 36;
constexpr int kNoteRowHeight = 52;
constexpr int kActionsWidth = 76; // a bookmark's rename and delete buttons

// A name on the left (a bookmark's place under its note), the time on the right.
class RowDelegate : public QStyledItemDelegate
{
public:
    RowDelegate(const theme::Tokens& tokens, bool bookmarks, QObject* parent)
        : QStyledItemDelegate(parent), m_t(tokens), m_bookmarks(bookmarks)
    {
    }

    void setColors(const theme::Tokens& tokens) { m_t = tokens; }

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        return QSize(200, m_bookmarks && !index.data(kNoteRole).toString().isEmpty() ? kNoteRowHeight : kRowHeight);
    }

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect r = option.rect.adjusted(0, 1, 0, -1);
        const bool current = index.data(kCurrentRole).toBool();
        const bool selected = option.state & QStyle::State_Selected;
        if (current || selected || (option.state & QStyle::State_MouseOver))
        {
            p->setPen(Qt::NoPen);
            p->setBrush(current || selected ? m_t.surfaceHi : m_t.surface);
            p->drawRoundedRect(r, 8, 8);
        }
        QFont font = option.font;
        font.setPixelSize(13);
        QFont small = font;
        small.setPixelSize(12);
        small.setFeature(QFont::Tag("tnum"), 1);
        int left = r.left() + 12 + (index.data(kInsideRole).toBool() ? 22 : 0);
        int right = r.right() - 12 - (m_bookmarks ? kActionsWidth : 0);
        const QString time = index.data(kTimeRole).toString();
        p->setFont(small);
        p->setPen(m_t.muted);
        const int timeWidth = QFontMetrics(small).horizontalAdvance(time);
        p->drawText(QRect(right - timeWidth, r.top(), timeWidth, r.height()), Qt::AlignVCenter | Qt::AlignRight, time);
        right -= timeWidth + 14;

        QRect text(left, r.top(), right - left, r.height());
        const QString note = index.data(kNoteRole).toString();
        if (!note.isEmpty())
        {
            const QRect lower(left, r.center().y() + 1, text.width(), QFontMetrics(small).height());
            p->drawText(lower, Qt::AlignLeft | Qt::AlignVCenter,
                        QFontMetrics(small).elidedText(index.data().toString(), Qt::ElideRight, lower.width()));
            text = QRect(left, r.center().y() - QFontMetrics(font).height(), text.width(), QFontMetrics(font).height());
        }
        if (current)
        {
            font.setWeight(QFont::DemiBold);
        }
        p->setFont(font);
        p->setPen(current ? m_t.accent : index.data(kInsideRole).toBool() ? m_t.textSoft : m_t.text);
        p->drawText(text, Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(font).elidedText(note.isEmpty() ? index.data().toString() : note, Qt::ElideRight, text.width()));
        p->restore();
    }

private:
    theme::Tokens m_t;
    bool m_bookmarks;
};

QListWidget* MakeList(QStyledItemDelegate* delegate, const QString& name)
{
    auto* list = new QListWidget();
    delegate->setParent(list);
    list->setItemDelegate(delegate);
    list->setMouseTracking(true);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list->setCursor(Qt::PointingHandCursor);
    list->setAccessibleName(name);
    return list;
}

}

AudiobookDialog::AudiobookDialog(const QString& bookKey, AudiobookLibrary* library, AudiobookStore* store,
                                 const theme::Tokens& tokens, QWidget* parent)
    : QDialog(parent), m_key(bookKey), m_library(library), m_store(store), m_tokens(tokens)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(tr("Chapters and bookmarks"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    resize(520, 540);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(22, 20, 22, 18);
    l->setSpacing(12);

    auto* heading = new QVBoxLayout();
    heading->setSpacing(3);
    m_title = new QLabel();
    m_title->setObjectName("EmptyTitle");
    m_title->setWordWrap(true);
    m_title->setTextFormat(Qt::PlainText);
    heading->addWidget(m_title);
    m_details = new QLabel();
    m_details->setObjectName("PageSubtitle");
    m_details->setTextFormat(Qt::PlainText);
    m_details->setWordWrap(true);
    heading->addWidget(m_details);
    l->addLayout(heading);

    auto* pills = new QHBoxLayout();
    pills->setSpacing(8);
    auto* group = new QButtonGroup(this);
    m_chaptersPill = OnlinePill(tr("Chapters"));
    m_bookmarksPill = OnlinePill(tr("Bookmarks"));
    for (QPushButton* pill : {m_chaptersPill, m_bookmarksPill})
    {
        group->addButton(pill);
        pill->setFocusPolicy(Qt::TabFocus);
        pills->addWidget(pill);
    }
    connect(m_chaptersPill, &QPushButton::clicked, this, [this]() { showPage(0); });
    connect(m_bookmarksPill, &QPushButton::clicked, this, [this]() { showPage(1); });
    pills->addStretch();
    l->addLayout(pills);

    m_pages = new QStackedWidget();
    m_chapters = MakeList(new RowDelegate(tokens, false, nullptr), tr("Chapters"));
    m_chapters->setUniformItemSizes(true);
    m_pages->addWidget(m_chapters);
    auto* bookmarksPage = new QWidget();
    auto* bookmarksLayout = new QVBoxLayout(bookmarksPage);
    bookmarksLayout->setContentsMargins(0, 0, 0, 0);
    m_bookmarks = MakeList(new RowDelegate(tokens, true, nullptr), tr("Bookmarks"));
    m_bookmarks->setStyleSheet(QStringLiteral("QListWidget::item { padding: 0; }")); // rows hold buttons: padding would squash them
    bookmarksLayout->addWidget(m_bookmarks, 1);
    m_noBookmarks = new QLabel(tr("No bookmarks yet. Press the bookmark button on Now Playing to save a place."));
    m_noBookmarks->setObjectName("PageSubtitle");
    m_noBookmarks->setAlignment(Qt::AlignCenter);
    m_noBookmarks->setWordWrap(true);
    bookmarksLayout->addWidget(m_noBookmarks, 1);
    m_pages->addWidget(bookmarksPage);
    l->addWidget(m_pages, 1);
    for (QListWidget* list : {m_chapters, m_bookmarks})
    {
        connect(list, &QListWidget::itemClicked, this, &AudiobookDialog::requestPlay);
        for (const int key : {Qt::Key_Return, Qt::Key_Enter})
        {
            connect(new QShortcut(QKeySequence(key), list, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, this,
                    [this, list]() { requestPlay(list->currentItem()); });
        }
    }
    connect(new QShortcut(QKeySequence(Qt::Key_F2), m_bookmarks, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, this,
            [this]() {
                if (QListWidgetItem* item = m_bookmarks->currentItem())
                {
                    renameBookmark(item->data(kIdRole).toString());
                }
            });
    connect(new QShortcut(QKeySequence::Delete, m_bookmarks, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, this,
            [this]() {
                if (QListWidgetItem* item = m_bookmarks->currentItem())
                {
                    m_store->deleteBookmark(item->data(kIdRole).toString());
                }
            });

    auto* buttons = new QHBoxLayout();
    m_addButton = OnlineButton(tr("Add bookmark"));
    m_addButton->setAutoDefault(false);
    connect(m_addButton, &QPushButton::clicked, this, &AudiobookDialog::addBookmarkRequested);
    buttons->addWidget(m_addButton);
    buttons->addStretch();
    auto* close = OnlineButton(tr("Close"));
    close->setAutoDefault(false);
    connect(close, &QPushButton::clicked, this, &QDialog::close);
    buttons->addWidget(close);
    l->addLayout(buttons);

    connect(m_store, &AudiobookStore::bookmarksChanged, this, &AudiobookDialog::fillBookmarks);
    connect(m_library, &AudiobookLibrary::changed, this, [this]() {
        if (!m_library->bookByKey(m_key))
        {
            this->close(); // its files are gone, or its tags changed which book it is
            return;
        }
        fillChapters();
        fillBookmarks();
    });
    fillChapters();
    fillBookmarks();
    showPage(0);
    m_addButton->setEnabled(false); // setPlaying() turns it on for the book that's playing
}

void AudiobookDialog::setColors(const theme::Tokens& tokens)
{
    m_tokens = tokens;
    for (QListWidget* list : {m_chapters, m_bookmarks})
    {
        static_cast<RowDelegate*>(list->itemDelegate())->setColors(tokens);
        list->viewport()->update();
    }
    fillBookmarks(); // its buttons' icons
}

void AudiobookDialog::showPage(int page)
{
    m_pages->setCurrentIndex(page);
    (page == 0 ? m_chaptersPill : m_bookmarksPill)->setChecked(true);
}

void AudiobookDialog::requestPlay(QListWidgetItem* item)
{
    if (item)
    {
        emit playRequested(m_key, item->data(kPathRole).toString(), item->data(kSecondsRole).toDouble());
    }
}

void AudiobookDialog::fillChapters()
{
    m_chapters->clear();
    m_currentRow = -1;
    const Audiobook* book = m_library->bookByKey(m_key);
    if (!book)
    {
        return;
    }
    m_title->setText(book->title);
    QStringList details;
    if (!book->author.isEmpty())
    {
        details << book->author;
    }
    if (book->parts.size() > 1)
    {
        details << tr("%1 parts").arg(book->parts.size());
    }
    if (book->seconds() > 0)
    {
        details << BookTime(book->seconds());
    }
    m_details->setText(details.join(QStringLiteral(" · ")));

    auto add = [this](const QString& title, const QString& path, double seconds, const QString& time, bool inside) {
        auto* item = new QListWidgetItem(title);
        item->setData(kPathRole, path);
        item->setData(kSecondsRole, seconds);
        item->setData(kTimeRole, time);
        item->setData(kInsideRole, inside);
        item->setData(Qt::AccessibleTextRole, QStringLiteral("%1, %2").arg(title, time));
        item->setToolTip(title);
        m_chapters->addItem(item);
    };
    const bool split = book->parts.size() > 1;
    for (int i = 0; i < book->parts.size(); ++i)
    {
        const AudiobookPart& part = book->parts[i];
        const QString path = part.track.path;
        const bool chapters = part.chapters.size() > (split ? 1 : 0); // a part's only chapter is the part
        if (split || !chapters)
        {
            add(book->partTitle(i), path, 0.0, part.track.durationSeconds > 0 ? BookTime(part.track.durationSeconds) : QString(), false);
        }
        for (int c = 0; chapters && c < part.chapters.size(); ++c)
        {
            const QString title = part.chapters[c].title.trimmed();
            add(title.isEmpty() ? tr("Chapter %1").arg(c + 1) : title, path, part.chapters[c].startSeconds,
                BookTime(part.chapters[c].startSeconds), split);
        }
    }
    markCurrent();
}

void AudiobookDialog::fillBookmarks()
{
    const int scroll = m_bookmarks->verticalScrollBar()->value();
    const int row = m_bookmarks->currentRow();
    m_bookmarks->clear();
    const Audiobook* book = m_library->bookByKey(m_key);
    const QVector<Bookmark> marks = book ? m_store->bookmarksFor(*book) : QVector<Bookmark>();
    for (const Bookmark& mark : marks)
    {
        // Where it is: the part, or the chapter of a one-file book.
        const int partIndex = book->partIndex(mark.path);
        const double seconds = mark.positionMs / 1000.0;
        QString place;
        if (book->parts.size() > 1)
        {
            place = book->partTitle(partIndex);
        }
        else if (const int chapter = CurrentChapterIndex(book->parts[partIndex].chapters, seconds); chapter >= 0)
        {
            place = book->parts[partIndex].chapters[chapter].title;
        }
        const QString time = BookTime(seconds);
        auto* item = new QListWidgetItem(place.isEmpty() ? book->title : place);
        item->setData(kPathRole, mark.path);
        item->setData(kSecondsRole, seconds);
        item->setData(kTimeRole, time);
        item->setData(kIdRole, mark.id);
        item->setData(kNoteRole, mark.note);
        item->setData(Qt::AccessibleTextRole, QStringList{mark.note, item->text(), time}.join(QStringLiteral(", ")));
        item->setToolTip(mark.note.isEmpty() ? item->text() : mark.note);
        m_bookmarks->addItem(item);

        auto* actions = new QWidget();
        auto* layout = new QHBoxLayout(actions);
        layout->setContentsMargins(0, 0, 8, 0);
        layout->setSpacing(2);
        layout->addStretch();
        auto addAction = [this, layout](theme::Icon icon, const QString& name) {
            auto* button = OnlineButton(QString(), "IconButton");
            button->setFixedSize(32, 32);
            button->setIcon(theme::icon(icon, m_tokens.textSoft, QColor(), QColor(), 16));
            button->setIconSize(QSize(16, 16));
            button->setToolTip(name);
            button->setAccessibleName(name);
            button->setAutoDefault(false);
            layout->addWidget(button);
            return button;
        };
        // Queued: both rebuild this list, and the button with it.
        connect(addAction(theme::Icon::Pencil, tr("Rename bookmark")), &QPushButton::clicked, this,
                [this, id = mark.id]() { renameBookmark(id); }, Qt::QueuedConnection);
        connect(addAction(theme::Icon::Trash, tr("Delete bookmark")), &QPushButton::clicked, this,
                [this, id = mark.id]() { m_store->deleteBookmark(id); }, Qt::QueuedConnection);
        actions->setStyleSheet(QStringLiteral("background: transparent;"));
        m_bookmarks->setItemWidget(item, actions);
    }
    m_bookmarksPill->setText(marks.isEmpty() ? tr("Bookmarks") : tr("Bookmarks (%1)").arg(marks.size()));
    m_bookmarks->setVisible(!marks.isEmpty());
    m_noBookmarks->setVisible(marks.isEmpty());
    if (row >= 0)
    {
        m_bookmarks->setCurrentRow(qMin(row, m_bookmarks->count() - 1));
    }
    m_bookmarks->verticalScrollBar()->setValue(scroll);
}

void AudiobookDialog::renameBookmark(const QString& id)
{
    for (int i = 0; i < m_bookmarks->count(); ++i)
    {
        const QListWidgetItem* item = m_bookmarks->item(i);
        if (item->data(kIdRole).toString() != id)
        {
            continue;
        }
        bool ok = false;
        const QString note = QInputDialog::getText(this, tr("Rename bookmark"), tr("Note (optional):"), QLineEdit::Normal,
                                                   item->data(kNoteRole).toString(), &ok);
        if (ok)
        {
            m_store->renameBookmark(id, note);
        }
        return;
    }
}

void AudiobookDialog::setPlaying(const QString& path, double seconds)
{
    m_playingPath = path;
    m_playingSeconds = seconds;
    const Audiobook* book = m_library->bookByKey(m_key);
    m_addButton->setEnabled(book && book->partIndex(path) >= 0);
    markCurrent();
}

void AudiobookDialog::markCurrent()
{
    int current = -1;
    for (int i = 0; i < m_chapters->count(); ++i)
    {
        const QListWidgetItem* item = m_chapters->item(i);
        if (item->data(kPathRole).toString() == m_playingPath && item->data(kSecondsRole).toDouble() <= m_playingSeconds + 0.25)
        {
            current = i; // the last one that has begun: a chapter wins over its part
        }
    }
    if (current == m_currentRow)
    {
        return;
    }
    if (QListWidgetItem* old = m_chapters->item(m_currentRow))
    {
        old->setData(kCurrentRole, false);
    }
    m_currentRow = current;
    if (QListWidgetItem* item = m_chapters->item(current))
    {
        item->setData(kCurrentRole, true);
        m_chapters->scrollToItem(item, QAbstractItemView::EnsureVisible);
    }
}

}
