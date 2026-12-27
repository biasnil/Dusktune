#include "window_parts.hpp"

#include <QDir>
#include <QFrame>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace dusktune {

QPushButton* MakeIconButton(int size, int iconSize, const QString& toolTip)
{
    auto* button = new QPushButton();
    button->setObjectName("IconButton");
    button->setFixedSize(size, size);
    button->setIconSize(QSize(iconSize, iconSize));
    button->setToolTip(toolTip);
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus); // Space belongs to play/pause, not to the button clicked last
    return button;
}

QIcon MenuIcon(theme::Icon kind, bool dark)
{
    return theme::icon(kind, theme::tokens(dark).text, QColor(), QColor(), 16);
}

QVBoxLayout* PageTitleBlock(const QString& title, QLabel** subtitleOut)
{
    auto* block = new QVBoxLayout();
    block->setSpacing(2);
    auto* titleLabel = new QLabel(title);
    titleLabel->setObjectName("PageTitle");
    block->addWidget(titleLabel);
    auto* subtitle = new QLabel();
    subtitle->setObjectName("PageSubtitle");
    subtitle->setMinimumHeight(subtitle->fontMetrics().height());
    block->addWidget(subtitle);
    *subtitleOut = subtitle;
    return block;
}

QLabel* MakeCaption(const QString& text)
{
    auto* label = new QLabel(text);
    label->setObjectName("Caption");
    QFont f = label->font();
    f.setLetterSpacing(QFont::AbsoluteSpacing, 1.2);
    label->setFont(f);
    return label;
}

QPushButton* MakeTextButton(const QString& text, const char* objectName)
{
    auto* button = new QPushButton(text);
    if (objectName)
    {
        button->setObjectName(objectName);
    }
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    return button;
}

QScrollArea* MakePageScroll(QWidget* content)
{
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    return scroll;
}

QPixmap ScaledCoverArt(const QByteArray& imageBytes, const QSize& targetSize)
{
    QPixmap pix;
    if (imageBytes.isEmpty() || targetSize.isEmpty() || !pix.loadFromData(imageBytes))
    {
        return QPixmap();
    }

    QPixmap scaled = pix.scaled(targetSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);

    // It covers targetSize now but may overhang on one axis: crop the middle.
    int x = (scaled.width() - targetSize.width()) / 2;
    int y = (scaled.height() - targetSize.height()) / 2;
    return scaled.copy(x, y, targetSize.width(), targetSize.height());
}

QVector<TrackInfo> TracksInFolders(const QVector<TrackInfo>& tracks, const QStringList& folders)
{
    QStringList prefixes;
    for (const QString& dir : folders)
    {
        QString prefix = QDir(dir).absolutePath();
        if (!prefix.endsWith('/'))
        {
            prefix += '/'; // "C:/Music" mustn't match "C:/Music2"
        }
        prefixes << prefix;
    }
    QVector<TrackInfo> result;
    result.reserve(tracks.size());
    for (const TrackInfo& t : tracks)
    {
        for (const QString& prefix : prefixes)
        {
            if (t.path.startsWith(prefix, Qt::CaseInsensitive)) // Windows paths are case-insensitive
            {
                result << t;
                break;
            }
        }
    }
    return result;
}

} // namespace dusktune
