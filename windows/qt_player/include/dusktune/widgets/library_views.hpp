#pragma once

#include "dusktune/theme.hpp"
#include "dusktune/track_info.hpp"
#include "dusktune/widgets/tracks_table.hpp"

#include <QCache>
#include <QFrame>
#include <QHash>
#include <QIcon>
#include <QPixmap>
#include <QSet>
#include <QStyledItemDelegate>
#include <QThreadPool>
#include <QTimer>

#include <functional>

class QLabel;
class QPushButton;

// The hand-drawn pieces of Tracks, Albums and Artists.
namespace dusktune {

class AlbumPanel;

// Covers are read on a worker thread: a miss returns generated art at once, and `loaded` fires when new ones are in.
// Only the most recently shown ones are kept (kCoverCacheMb), at the size they're shown at.
class CoverCache : public QObject
{
    Q_OBJECT

public:
    explicit CoverCache(QObject* parent = nullptr);
    ~CoverCache() override;

    // `size` in logical px; radius = size / 2 is a circle. Empty `path`: generated art only (artists).
    QPixmap cover(const QString& path, int size, qreal radius, const QString& seed,
                  theme::Icon mark = theme::Icon::Track);
    void invalidate(const QString& path); // after the file's cover changed

signals:
    void loaded();

private:
    void startNext();

    struct Request
    {
        QString key;
        QString path;
        int size;
        qreal radius;
    };
    QCache<QString, QPixmap> m_pixmaps;   // "path|size|radius" -> the real cover; costs in KB
    QCache<QString, QPixmap> m_generated; // "seed|size|radius|mark" -> generated art; the same
    QSet<QString> m_noCover;             // keys whose file has no cover
    QVector<Request> m_waiting;          // newest last: what's on screen now goes first
    QSet<QString> m_pending;             // waiting or being read
    int m_running = 0;
    QTimer m_notify;
    QThreadPool m_pool; // last: destroyed (and waited for) first
};

// Paints every cell of the Tracks table, hover across the whole row, and the skeleton rows of a first scan.
class TracksTableDelegate : public QStyledItemDelegate
{
public:
    TracksTableDelegate(TracksTable* table, CoverCache* covers);

    void setColors(const theme::Tokens& tokens);
    void setPlayingPath(const QString& path);
    void setSkeleton(bool on); // shown while the table is empty and a scan runs

    std::function<bool(const QString&)> isLoved;
    std::function<int(const QString&)> playCount;

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // row hover, skeleton painting

private:
    void paintSkeleton(QPainter* p) const;

    TracksTable* m_table;
    CoverCache* m_covers;
    theme::Tokens m_t;
    QString m_playingPath;
    int m_hoverRow = -1;
    bool m_skeleton = false;
    QPixmap m_playingMark; // visualizer glyph in the # column
    QPixmap m_heart;
};

// Floats over the bottom of the Tracks table while rows are selected.
class SelectionActionBar : public QFrame
{
    Q_OBJECT

public:
    explicit SelectionActionBar(QWidget* parent = nullptr);
    void setCount(int count);
    void setCloseIcon(const QIcon& icon);

signals:
    void playNextClicked();
    void addToQueueClicked();
    void addToPlaylistClicked(const QPoint& globalPos);
    void editTagsClicked();
    void changeCoverClicked();
    void clearClicked();

private:
    QLabel* m_countLabel;
    QPushButton* m_closeButton;
};

// On the Tracks table's right edge.
class AlphabetIndex : public QWidget
{
    Q_OBJECT

public:
    explicit AlphabetIndex(QWidget* parent = nullptr);
    void setColors(const QColor& normal, const QColor& current);
    void setCurrent(QChar letter); // '#' for anything not A-Z
    QSize sizeHint() const override;

    static QChar letterOf(const QString& text);

signals:
    void letterClicked(QChar letter);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    QChar letterAt(int y) const;

    QString m_letters;
    QChar m_current;
    QColor m_normal;
    QColor m_highlight;
};

struct AlbumCard
{
    QString name;
    QString subtitle;  // "Artist · Year"
    QString coverPath; // a track whose cover stands for the album
};

// A fixed number of columns, with an optional panel under one card's row, spanning them all.
// Grows to fit its content: it sits in a QScrollArea.
class AlbumGrid : public QWidget
{
    Q_OBJECT

public:
    AlbumGrid(CoverCache* covers, int columns, QWidget* parent = nullptr);

    void setAlbums(const QVector<AlbumCard>& albums);
    void setColors(const theme::Tokens& tokens);
    void setPanel(AlbumPanel* panel); // reparented; shown under the open card's row
    void setOpenIndex(int index);  // -1 closes the panel
    int openIndex() const { return m_open; }
    int count() const { return m_albums.size(); }
    void relayout();               // after the panel's content changed size
    int openCardCenterX() const;   // for the panel's notch, in grid coordinates

    QSize sizeHint() const override;

signals:
    void cardClicked(int index);
    void cardDoubleClicked(int index);
    void cardMenuRequested(int index, const QPoint& globalPos);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    int indexAt(const QPoint& pos) const;
    QRect cardRect(int index) const;
    int cardWidth() const;

    CoverCache* m_covers;
    int m_columns;
    QVector<AlbumCard> m_albums;
    theme::Tokens m_t;
    AlbumPanel* m_panel = nullptr;
    int m_open = -1;
    int m_hover = -1;
    QVector<int> m_rowTop; // y of each row of cards
    int m_height = 0;
};

// Opened under an album card, with the tracks in two columns.
class AlbumPanel : public QWidget
{
    Q_OBJECT

public:
    explicit AlbumPanel(CoverCache* covers, QWidget* parent = nullptr);

    void setColors(const theme::Tokens& tokens, const QIcon& play, const QIcon& shuffle, const QIcon& more);
    void setAlbum(const QString& title, const QString& details, const QVector<TrackInfo>& tracks);
    void setPlayingPath(const QString& path);
    void setNotchX(int x); // where the notch on the top edge points, in panel coordinates

    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;

signals:
    void playClicked();
    void shuffleClicked();
    void moreClicked(const QPoint& globalPos);
    void trackActivated(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QRect trackListRect() const;
    int rowCount() const;
    int trackAt(const QPoint& pos) const;

    CoverCache* m_covers;
    theme::Tokens m_t;
    QLabel* m_title;
    QString m_wholeTitle;
    QLabel* m_details;
    QPushButton* m_shuffle;
    QPushButton* m_play;
    QPushButton* m_more;
    QVector<TrackInfo> m_tracks;
    QString m_playingPath;
    int m_notchX = 40;
    int m_hoverTrack = -1;
};

// "N albums · N songs"
constexpr int kArtistMetaRole = Qt::UserRole + 10;
class ArtistRowDelegate : public QStyledItemDelegate
{
public:
    ArtistRowDelegate(CoverCache* covers, QObject* parent = nullptr);
    void setColors(const theme::Tokens& tokens) { m_t = tokens; }
    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;

private:
    CoverCache* m_covers;
    theme::Tokens m_t;
};

struct RankedTrack
{
    TrackInfo track;
    int plays = 0;
};
class MostPlayedList : public QWidget
{
    Q_OBJECT

public:
    explicit MostPlayedList(CoverCache* covers, QWidget* parent = nullptr);
    void setColors(const theme::Tokens& tokens);
    void setTracks(const QVector<RankedTrack>& tracks);
    void setPlayingPath(const QString& path);
    QSize sizeHint() const override;

signals:
    void trackActivated(int index);
    void trackMenuRequested(int index, const QPoint& globalPos);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    int rowAt(const QPoint& pos) const;

    CoverCache* m_covers;
    theme::Tokens m_t;
    QVector<RankedTrack> m_tracks;
    QString m_playingPath;
    int m_hover = -1;
};

// "6 days 18 hours" / "2 h 41 min" / "12 min".
QString FormatLongDuration(double seconds);

}
