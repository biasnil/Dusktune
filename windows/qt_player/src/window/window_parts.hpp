#pragma once

#include "dusktune/theme.hpp"
#include "dusktune/track_info.hpp"

#include <QIcon>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QStringList>
#include <QVector>

class QPushButton;
class QScrollArea;
class QVBoxLayout;

// Small things more than one of PlayerWindow's files uses.
namespace dusktune {

inline constexpr int kBigCoverSize = 340; // Now Playing's cover
// Album / artist rows: the plain name (the row's text adds a translated "(N tracks)").
inline constexpr int kGroupNameRole = Qt::UserRole + 1;
// Playlist rows: a smart playlist's id (empty for a regular one, whose index is Qt::UserRole).
inline constexpr int kSmartIdRole = Qt::UserRole + 2;

// A line that ends in dots where its text doesn't fit.
class ElidedLabel : public QLabel
{
public:
    using QLabel::QLabel;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        const QRect room = contentsRect();
        painter.setPen(palette().color(foregroundRole()));
        painter.drawText(room, static_cast<int>(Qt::AlignVCenter | Qt::AlignLeft) | Qt::TextSingleLine,
                         fontMetrics().elidedText(text(), Qt::ElideRight, room.width()));
    }
};

// Round, borderless, icon-only. PlayerWindow::refreshIcons() sets the icon.
QPushButton* MakeIconButton(int size, int iconSize, const QString& toolTip);

// For a right-click menu entry, in the theme's text color.
QIcon MenuIcon(theme::Icon kind, bool dark);

// A page's title over its counts line ("Tracks" / "2,418 songs · 6 days 18 hours").
QVBoxLayout* PageTitleBlock(const QString& title, QLabel** subtitleOut);

// Small tracked-out caption: "LIBRARY", "MOST PLAYED".
QLabel* MakeCaption(const QString& text);

QPushButton* MakeTextButton(const QString& text, const char* objectName = nullptr);

QScrollArea* MakePageScroll(QWidget* content);

// Fills `targetSize` and crops the overflow, where QLabel::setScaledContents would stretch the image.
// Null if the bytes don't decode or targetSize is empty.
QPixmap ScaledCoverArt(const QByteArray& imageBytes, const QSize& targetSize);

// The tracks that live under one of 'folders' (subfolders included).
QVector<TrackInfo> TracksInFolders(const QVector<TrackInfo>& tracks, const QStringList& folders);

} // namespace dusktune
