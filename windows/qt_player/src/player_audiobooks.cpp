// PlayerWindow's audiobook side: continuing a book, its parts and chapters, and its bookmarks.

#include "dusktune/player_window.hpp"
#include "dusktune/audiobooks_page.hpp"
#include "dusktune/dialogs/audiobook_dialog.hpp"

#include <QInputDialog>
#include <QPushButton>

#include <algorithm>

namespace dusktune {

QWidget* PlayerWindow::buildAudiobooksTab()
{
    m_bookStore = new AudiobookStore(this);
    m_bookLibrary = new AudiobookLibrary(AudiobooksRoot(), this);
    m_audiobooksPage = new AudiobooksPage(m_network, m_webImages, m_bookLibrary, m_bookStore);
    m_audiobooksPage->progressOf = [this](const Audiobook& book) { return bookProgress(book); };
    connect(m_audiobooksPage, &AudiobooksPage::message, this, &PlayerWindow::showToast);
    connect(m_audiobooksPage, &AudiobooksPage::playFile, this, [this](const QString& path) {
        if (const Audiobook* book = m_bookLibrary->bookOf(path))
        {
            playBook(*book);
        }
        else
        {
            setQueueAndPlay({m_library.findTrackInfo(path)}, 0, tr("Audiobooks")); // just downloaded, not read yet
        }
    });
    connect(m_audiobooksPage, &AudiobooksPage::playBook, this, [this](const QString& key, bool fromStart) {
        if (const Audiobook* book = m_bookLibrary->bookByKey(key))
        {
            if (fromStart)
            {
                playBookAt(*book, book->parts.first().track.path, 0.0);
            }
            else
            {
                playBook(*book);
            }
        }
    });
    connect(m_audiobooksPage, &AudiobooksPage::showBook, this, [this](const QString& key) {
        if (const Audiobook* book = m_bookLibrary->bookByKey(key))
        {
            openBookDialog(*book);
        }
    });
    connect(m_bookLibrary, &AudiobookLibrary::changed, this, [this]() {
        // The book playing may only be known now (restored at start, or just saved).
        if (const Audiobook* book = playingBook())
        {
            m_bookStore->setLastPart(book->key, m_queue.currentTrack().path);
            queueWholeBook(*book);
            updateBookUi();
            updatePlayingFrom();
        }
        m_audiobooksPage->updateProgress();
    });
    m_bookLibrary->rescan();
    return m_audiobooksPage;
}

const Audiobook* PlayerWindow::playingBook() const
{
    if (m_queue.isEmpty() || !m_engine.isLoaded() || !IsInAudiobooks(m_queue.currentTrack().path))
    {
        return nullptr;
    }
    return m_bookLibrary->bookOf(m_queue.currentTrack().path);
}

bool PlayerWindow::isBookQueued(const Audiobook& book) const
{
    const QVector<TrackInfo>& items = m_queue.items();
    return m_queue.inOrder() && !m_queue.isCurrentFromManualQueue() && items.size() == book.parts.size()
        && std::equal(items.begin(), items.end(), book.parts.begin(),
                      [](const TrackInfo& item, const AudiobookPart& part) { return item.path == part.track.path; });
}

void PlayerWindow::queueWholeBook(const Audiobook& book)
{
    if (!m_queue.inOrder() || m_queue.isCurrentFromManualQueue() || m_engine.isCrossfading() || isBookQueued(book)
        || !std::all_of(m_queue.items().begin(), m_queue.items().end(),
                        [&book](const TrackInfo& item) { return book.partIndex(item.path) >= 0; }))
    {
        return;
    }
    m_queue.setQueue(book.tracks(), book.partIndex(m_queue.currentTrack().path));
    m_queueContext = book.title;
    refreshUpNext();
}

BookProgress PlayerWindow::bookProgress(const Audiobook& book) const
{
    return ComputeBookProgress(book, m_bookStore->lastPart(book.key),
                               [this](const QString& path) { return m_songData->resumePosition(path); },
                               [this](const QString& path) { return m_songData->statsFor(path).played; });
}

void PlayerWindow::playBook(const Audiobook& book)
{
    if (const Audiobook* playing = playingBook();
        !syncSendsButtons() && playing && playing->key == book.key && isBookQueued(book) && !m_engine.isAtEnd() && !bookProgress(book).finished)
    {
        play();
        return;
    }
    rememberLongTrackPosition();
    const BookProgress progress = bookProgress(book);
    setQueueAndPlay(book.tracks(), progress.partIndex, book.title, static_cast<float>(progress.partSeconds));
}

void PlayerWindow::playBookAt(const Audiobook& book, const QString& path, double seconds)
{
    if (!syncSendsButtons() && isBookQueued(book) && m_engine.isLoaded() && !m_engine.isAtEnd() && m_queue.currentTrack().path == path)
    {
        seekTo(static_cast<float>(seconds));
        play();
        rememberLongTrackPosition();
        return;
    }
    setQueueAndPlay(book.tracks(), qMax(0, book.partIndex(path)), book.title, static_cast<float>(seconds));
}

bool PlayerWindow::stepChapter(bool forward)
{
    if (!m_queue.inOrder() || m_queue.isCurrentFromManualQueue() || !m_engine.isLoaded())
    {
        return false;
    }
    const double position = m_engine.cursorSeconds() + 0.25; // a seek can land a hair before the chapter
    const std::optional<double> start = forward ? NextChapterStart(m_chapters, position) : PreviousChapterStart(m_chapters, position);
    if (start)
    {
        seekTo(static_cast<float>(*start));
        return true;
    }
    if (forward)
    {
        return false;
    }
    if (m_queue.currentIndex() == 0 || (m_chapters.isEmpty() && position > 3.0))
    {
        seekTo(0.0f);
        return true;
    }
    // Back into the file before: to its last chapter, if it has some.
    const QString previous = m_queue.items()[m_queue.currentIndex() - 1].path;
    const Audiobook* book = m_bookLibrary->bookOf(previous);
    const QVector<ChapterMark> chapters = book ? book->parts[book->partIndex(previous)].chapters : QVector<ChapterMark>();
    if (chapters.isEmpty() || !m_queue.movePrevious())
    {
        return false;
    }
    loadTrack(m_queue.currentTrack(), true, static_cast<float>(chapters.last().startSeconds));
    return true;
}

float PlayerWindow::partStart() const
{
    // The next part of a book is heard from its start, even if it was once left in the middle.
    return m_queue.inOrder() && !m_queue.isCurrentFromManualQueue() ? 0.0f : -1.0f;
}

void PlayerWindow::noteBookPart()
{
    const QString path = m_queue.isEmpty() ? QString() : m_queue.currentTrack().path;
    if (!IsInAudiobooks(path))
    {
        return;
    }
    if (const Audiobook* book = m_bookLibrary->bookOf(path))
    {
        m_bookStore->setLastPart(book->key, path);
    }
    if (m_engine.isPlaying()) // not the paused one put back at start
    {
        rememberLongTrackPosition(); // it's here now, not where it was left some other time
    }
}

void PlayerWindow::rememberBookPosition(const QString& path, float position, float length)
{
    if (length <= 0.0f)
    {
        return;
    }
    // A sound that ended may already report its start as the position.
    // With Skip silence, the end is where its last sound is.
    const bool ended = m_engine.isAtEnd() || position >= trackEnd(m_queue.currentTrack(), length) - 1.5f;
    if (!ended && position < 1.0f && !m_engine.isPlaying() && m_songData->statsFor(path).played)
    {
        return; // a finished book put back at start and not touched since
    }
    m_songData->setPlayed(path, ended);
    if (!ended)
    {
        m_songData->setResumePosition(path, position >= 1.0f ? position : -1.0);
    }
    if (m_audiobooksPage->isVisible())
    {
        m_audiobooksPage->updateProgress();
    }
}

void PlayerWindow::updateBookUi()
{
    const QString path = m_queue.isEmpty() ? QString() : m_queue.currentTrack().path;
    const Audiobook* book = playingBook();
    m_chaptersButton->setVisible(book || !m_chapters.isEmpty());
    m_bookmarkButton->setVisible(IsInAudiobooks(path));
    const QString chapters = book ? tr("Chapters and bookmarks") : tr("Chapters");
    m_chaptersButton->setToolTip(chapters);
    m_chaptersButton->setAccessibleName(chapters);
    if (IsInAudiobooks(path))
    {
        setLyricsPlaceholder(book && book->parts.size() > 1 ? tr("An audiobook in %1 parts.").arg(book->parts.size())
                             : m_chapters.isEmpty()         ? tr("An audiobook.")
                                                            : tr("An audiobook in %1 chapters.").arg(m_chapters.size()));
    }
}

void PlayerWindow::openBookDialog(const Audiobook& book)
{
    if (m_bookDialog)
    {
        m_bookDialog->close(); // another book's
    }
    m_bookDialog = new AudiobookDialog(book.key, m_bookLibrary, m_bookStore, theme::tokens(m_darkMode), this);
    connect(m_bookDialog, &AudiobookDialog::playRequested, this, [this](const QString& key, const QString& path, double seconds) {
        if (const Audiobook* chosen = m_bookLibrary->bookByKey(key))
        {
            playBookAt(*chosen, path, seconds);
        }
    });
    connect(m_bookDialog, &AudiobookDialog::addBookmarkRequested, this, &PlayerWindow::addBookmark);
    if (!m_queue.isEmpty() && m_engine.isLoaded())
    {
        m_bookDialog->setPlaying(m_queue.currentTrack().path, m_engine.cursorSeconds());
    }
    m_bookDialog->show();
}

void PlayerWindow::addBookmark()
{
    if (m_queue.isEmpty() || !m_engine.isLoaded() || !IsInAudiobooks(m_queue.currentTrack().path))
    {
        return;
    }
    // The place is where the button was pressed: the book plays on while the note is typed.
    const QString path = m_queue.currentTrack().path;
    const double position = m_engine.cursorSeconds();
    bool ok = false;
    const QString note = QInputDialog::getText(m_bookDialog ? static_cast<QWidget*>(m_bookDialog) : this, tr("Add bookmark"),
                                               tr("Bookmark at %1. Note (optional):").arg(BookTime(position)),
                                               QLineEdit::Normal, QString(), &ok);
    if (ok)
    {
        m_bookStore->addBookmark(path, position, note);
        showToast(tr("Bookmark added at %1.").arg(BookTime(position)));
    }
}

}
