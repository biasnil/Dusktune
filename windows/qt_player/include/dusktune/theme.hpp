#pragma once

#include <QColor>
#include <QIcon>
#include <QObject>
#include <QPalette>
#include <QPixmap>
#include <QString>

// Icons are SVGs in resources/ui/, recoloured at load time to follow the theme and the button's state.
namespace dusktune::theme {

struct Tokens
{
    QColor bg;          // main content background
    QColor sidebar;     // left navigation rail
    QColor surface;     // cards, inputs, hover fills
    QColor surfaceHi;   // raised surfaces, selected rows, slider grooves
    QColor border;      // hairline separators
    QColor text;
    QColor muted;       // secondary text, inactive icons
    QColor accent;      // warm peach: play button, active states, progress
    QColor accentHover;
    QColor accentText;  // text/icons drawn on top of the accent color
    QColor textSoft;    // 35% text + 65% muted: nav labels, table cells, quiet icons
    QColor textStrong;  // 75% text + 25% muted: emphasized secondary text
};

// Settings > Appearance, on top of dark / light.
struct Look
{
    bool pureBlack = false; // dark mode only
    QColor accent;          // invalid: the theme's own peach
};

void setLook(const Look& look);
const Look& look();

// For the current look: read them again after Notifier::changed() instead of keeping a copy.
const Tokens& tokens(bool dark);
Tokens tokensWith(bool dark, const Look& look); // for previews of another look
QPalette palette(bool dark);
QString styleSheet(bool dark);

// Now Playing is dark in both themes, so a chosen accent uses its dark-mode tone there.
QColor nowPlayingAccent(bool dark);
QColor nowPlayingAccentText(bool dark);
QString nowPlayingStyleSheet(bool dark); // goes after the page's own rules

// The look is new, and the app's palette and stylesheet already have it.
// For what paints colours itself and isn't reached by PlayerWindow::refreshIcons().
class Notifier : public QObject
{
    Q_OBJECT

public:
    static Notifier* instance();

signals:
    void changed();
};

enum class Icon
{
    Play, Pause, Previous, Next, Stop,
    Shuffle, ShuffleSmart, Repeat, RepeatOne,
    Volume, VolumeMute,
    Back, FullScreen, Search, Plus, OpenFile,
    Album, Track, Artist, Folder, Playlist, Equalizer, Wallpaper, Settings,
    Sun, Moon,
    Wand, Metronome, Dial, Lock, Timer, Chevron,
    Queue, More, Close,
    Heart, HeartFilled, Visualizer, SmartPlaylist, Podcast,
    Trash, CheckCircle,
    Radio, Book, Download, Star, StarFilled, Chapters,
    Bookmark, Pencil,
    PlayOn, Sync,
};

// `checked` is for QIcon::On, `disabled` for QIcon::Disabled; an invalid one uses `normal`.
QIcon icon(Icon kind, const QColor& normal, const QColor& checked = QColor(),
           const QColor& disabled = QColor(), int logicalSize = 20);

// Names and tags for a tooltip: Qt would read "<b>" or "<img src=...>" in them as HTML, and open that file.
QString plainToolTip(const QString& text);

// For cover art thumbnails.
QPixmap roundedPixmap(const QPixmap& source, qreal radius);

// Art for something without a cover: a gradient whose hue comes from `seed`, or from `hue` (0..359),
// with `mark` faint in the middle. `logicalSize` across, rendered at 2x.
QPixmap generatedArt(const QString& seed, int logicalSize, qreal radius, Icon mark = Icon::Track, int hue = -1);

// The hue generatedArt() uses for `seed`, for accents.
QColor generatedArtColor(const QString& seed);

}
