#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/dialogs/visualizer_media_dialog.hpp"
#include "dusktune/dialogs/wallpaper_track_picker_dialog.hpp"
#include "dusktune/wallpaper_data.hpp"
#include "dusktune/warnings.hpp"
#include "dusktune/widgets/video_background_widget.hpp"
#include "dusktune/widgets/visualizer_style_grid.hpp"
#include "dusktune/widgets/visualizer_widget.hpp"

#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace dusktune {

// Visualizer

void PlayerWindow::setVisualizerOn(bool on)
{
    m_visualizerOn = on;
    m_visualizerButton->setChecked(on);
    m_coverStack->setCurrentIndex(on ? 1 : 0);
    updateVisualizerActive();
}

void PlayerWindow::updateVisualizerActive()
{
    // Only while it's actually on screen: the audio tap costs a little.
    m_visualizer->setActive(m_visualizerOn && m_stack->currentIndex() == NowPlayingScreen && !isMinimized());
}

void PlayerWindow::updateVisualizerForTrack(const TrackInfo& info, const QByteArray& coverArt)
{
    const QColor color = CoverThemeColor(coverArt); // invalid (no cover) -> the accent
    const QPixmap cover = ScaledCoverArt(coverArt, QSize(240, 240));
    m_visualizer->setColor(color);
    m_visualizer->setCover(cover);
    m_visualizerStyleGrid->setColor(color);
    m_visualizerStyleGrid->setCover(cover);
    m_visualizer->setMedia(m_visualizerMedia.resolveFor(info.path));
}

void PlayerWindow::openVisualizerMediaDialog()
{
    VisualizerMediaDialog dialog(m_visualizerMedia, m_library.tracks(), this);
    dialog.exec();
    m_visualizerMedia.save();
    if (!m_queue.isEmpty())
    {
        m_visualizer->setMedia(m_visualizerMedia.resolveFor(m_queue.currentTrack().path));
    }
}

// Video wallpapers

QWidget* PlayerWindow::buildWallpapersTab()
{
    auto* w = new QWidget();
    auto* l = new QVBoxLayout(w);

    l->addWidget(sectionHeader(tr("Global Wallpaper")));
    l->addWidget(new QLabel(tr("Used whenever the currently playing track has no wallpaper of its own.")));

    m_globalWallpaperLabel = new QLabel();
    l->addWidget(m_globalWallpaperLabel);

    auto* globalButtonsRow = new QHBoxLayout();
    auto* chooseGlobalButton = new QPushButton(tr("Choose Video..."));
    connect(chooseGlobalButton, &QPushButton::clicked, this, &PlayerWindow::chooseGlobalWallpaper);
    globalButtonsRow->addWidget(chooseGlobalButton);

    auto* clearGlobalButton = new QPushButton(tr("Clear"));
    connect(clearGlobalButton, &QPushButton::clicked, this, &PlayerWindow::clearGlobalWallpaper);
    globalButtonsRow->addWidget(clearGlobalButton);
    globalButtonsRow->addStretch();
    l->addLayout(globalButtonsRow);

    l->addSpacing(16);

    l->addWidget(sectionHeader(tr("Per-Track Wallpapers")));

    m_wallpaperEntriesList = new QListWidget();
    l->addWidget(m_wallpaperEntriesList, 1);

    auto* entryButtonsRow = new QHBoxLayout();
    auto* addEntryButton = new QPushButton(tr("Add Wallpaper..."));
    connect(addEntryButton, &QPushButton::clicked, this, &PlayerWindow::addWallpaperEntry);
    entryButtonsRow->addWidget(addEntryButton);

    auto* editTracksButton = new QPushButton(tr("Edit Tracks..."));
    connect(editTracksButton, &QPushButton::clicked, this, &PlayerWindow::editWallpaperEntryTracks);
    entryButtonsRow->addWidget(editTracksButton);

    auto* removeEntryButton = new QPushButton(tr("Remove"));
    connect(removeEntryButton, &QPushButton::clicked, this, &PlayerWindow::removeSelectedWallpaperEntry);
    entryButtonsRow->addWidget(removeEntryButton);
    l->addLayout(entryButtonsRow);

    refreshGlobalWallpaperLabel();
    refreshWallpaperEntriesList();

    return w;
}

void PlayerWindow::updateWallpaperForTrack(const TrackInfo& info)
{
    if (!m_videoWallpaperEnabled)
    {
        m_wallpaperWidget->setVideoPath(QString());
        return;
    }

    QString video = m_wallpaperLibrary.resolveVideoFor(info.path);
    m_wallpaperWidget->setVideoPath(video); // empty = no video
}

void PlayerWindow::refreshGlobalWallpaperLabel()
{
    QString path = m_wallpaperLibrary.globalVideoPath();
    m_globalWallpaperLabel->setText(path.isEmpty() ? tr("None") : QFileInfo(path).fileName());
}

void PlayerWindow::chooseGlobalWallpaper()
{
    QString path = QFileDialog::getOpenFileName(this, tr("Choose global wallpaper video"), QString(), tr("Video files") + " (*.mp4)");
    if (path.isEmpty())
    {
        return;
    }

    m_wallpaperLibrary.setGlobalVideoPath(path);
    refreshGlobalWallpaperLabel();

    // Right away, if the current track has no wallpaper of its own.
    if (!m_queue.isEmpty())
    {
        updateWallpaperForTrack(m_queue.currentTrack());
    }
}

void PlayerWindow::clearGlobalWallpaper()
{
    m_wallpaperLibrary.setGlobalVideoPath(QString());
    refreshGlobalWallpaperLabel();

    if (!m_queue.isEmpty())
    {
        updateWallpaperForTrack(m_queue.currentTrack());
    }
}

void PlayerWindow::refreshWallpaperEntriesList()
{
    m_wallpaperEntriesList->clear();
    const QVector<WallpaperEntry>& entries = m_wallpaperLibrary.entries();
    for (int i = 0; i < entries.size(); ++i)
    {
        const WallpaperEntry& entry = entries[i];
        QString label = tr("%1  (%2 tracks)")
            .arg(QFileInfo(entry.videoPath).fileName())
            .arg(entry.trackPaths.size());
        auto* item = new QListWidgetItem(label);
        item->setData(Qt::UserRole, i);
        m_wallpaperEntriesList->addItem(item);
    }
}

void PlayerWindow::addWallpaperEntry()
{
    QString videoPath = QFileDialog::getOpenFileName(this, tr("Choose wallpaper video"), QString(), tr("Video files") + " (*.mp4)");
    if (videoPath.isEmpty())
    {
        return;
    }

    WallpaperTrackPickerDialog dialog(m_library.tracks(), QStringList(), this);
    if (dialog.exec() == QDialog::Accepted)
    {
        WallpaperEntry& entry = m_wallpaperLibrary.addEntry();
        entry.videoPath = videoPath;
        entry.trackPaths = dialog.resultTrackPaths();
        refreshWallpaperEntriesList();

        if (!m_queue.isEmpty())
        {
            updateWallpaperForTrack(m_queue.currentTrack());
        }
    }
}

void PlayerWindow::editWallpaperEntryTracks()
{
    QListWidgetItem* item = m_wallpaperEntriesList->currentItem();
    if (!item)
    {
        ErrorReporter::info(this, tr("No wallpaper selected"), tr("Select a wallpaper from the list first."));
        return;
    }

    int index = item->data(Qt::UserRole).toInt();
    QVector<WallpaperEntry>& entries = m_wallpaperLibrary.entries();
    if (index < 0 || index >= entries.size())
    {
        return;
    }

    WallpaperTrackPickerDialog dialog(m_library.tracks(), entries[index].trackPaths, this);
    if (dialog.exec() == QDialog::Accepted)
    {
        entries[index].trackPaths = dialog.resultTrackPaths();
        refreshWallpaperEntriesList();

        if (!m_queue.isEmpty())
        {
            updateWallpaperForTrack(m_queue.currentTrack());
        }
    }
}

void PlayerWindow::removeSelectedWallpaperEntry()
{
    QListWidgetItem* item = m_wallpaperEntriesList->currentItem();
    if (!item)
    {
        ErrorReporter::info(this, tr("No wallpaper selected"), tr("Select a wallpaper from the list first."));
        return;
    }

    int index = item->data(Qt::UserRole).toInt();
    bool confirmed = ErrorReporter::confirm(this, tr("Remove wallpaper"),
        tr("Remove this wallpaper assignment? This can't be undone."));
    if (confirmed)
    {
        m_wallpaperLibrary.removeEntryAt(index);
        refreshWallpaperEntriesList();

        if (!m_queue.isEmpty())
        {
            updateWallpaperForTrack(m_queue.currentTrack());
        }
    }
}

} // namespace dusktune
