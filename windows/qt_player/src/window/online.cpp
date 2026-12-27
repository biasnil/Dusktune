#include "dusktune/player_window.hpp"

#include "dusktune/audiobooks_page.hpp"
#include "dusktune/cover_art_writer.hpp"
#include "dusktune/dialogs/missing_covers_dialog.hpp"
#include "dusktune/ffmpeg_audio.hpp"
#include "dusktune/link_download.hpp"
#include "dusktune/link_preview.hpp"
#include "dusktune/title_rules.hpp"
#include "dusktune/widgets/library_views.hpp"
#include "dusktune/widgets/tracks_table.hpp"
#include "dusktune/windows_integration.hpp"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QStandardPaths>
#include <QSystemTrayIcon>

#include <algorithm>

// Radio, Download from link, missing covers
namespace dusktune {

// Radio

QWidget* PlayerWindow::buildRadioTab()
{
    m_radioPage = new RadioPage(m_network, m_webImages);
    connect(m_radioPage, &RadioPage::playRequested, this, &PlayerWindow::playStation);
    return m_radioPage;
}

void PlayerWindow::playStation(const RadioStation& station)
{
    if (!station.isValid())
    {
        return;
    }
    // A one-item queue whose "file" is the stream, so the EQ, sleep timer and Windows' controls work for it too.
    TrackInfo info;
    info.path = station.url;
    info.title = station.name;
    info.album = tr("Radio");
    info.genre = station.tags.section(',', 0, 0);
    info.coverArt = m_radioPage->logo(station); // the logo as the cover, if it's been downloaded
    m_currentStation = station;
    m_radioPage->stationPlayed(station);
    setQueueAndPlay({info}, 0, station.name);
}

void PlayerWindow::showStreamTitle()
{
    if (m_queue.isEmpty() || !IsStreamUrl(m_queue.currentTrack().path))
    {
        return;
    }
    const TrackInfo& station = m_queue.currentTrack();
    const QString song = m_lastStreamTitle;
    const QString title = song.isEmpty() ? station.title : song;
    const QString subtitle = song.isEmpty() ? tr("Live radio") : station.title;
    m_miniTitleFullText = title;
    applyElidedMiniTitle();
    m_formatLabel->setText(subtitle);
    resetTitleMarquee(title);
    m_bigSubtitleLabel->setText(subtitle);
    // "Artist - Song" goes to Windows' media controls as artist and title.
    QString artist = station.title;
    QString songTitle = title;
    if (const int dash = song.indexOf(QStringLiteral(" - ")); dash > 0)
    {
        artist = song.left(dash).trimmed();
        songTitle = song.mid(dash + 3).trimmed();
    }
    if (m_windowsMedia)
    {
        m_windowsMedia->setTrack(songTitle, artist, station.title, station.coverArt);
    }
    if (m_tray)
    {
        m_tray->setToolTip(title + QStringLiteral(" — ") + station.title);
    }
}

// Download from link

void PlayerWindow::openLinkDownload()
{
    if (!m_linkDialog)
    {
        m_linkDialog = new LinkDownloadDialog(m_network, this);
        // Songs go to the library's first music folder (or Music, which then joins the library).
        m_linkDialog->musicFolder = [this]() {
            for (const QString& folder : m_library.folders())
            {
                if (!m_library.isPodcastFolder(folder) && QFileInfo(folder).isDir())
                {
                    return folder;
                }
            }
            return QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        };
        connect(m_linkDialog, &LinkDownloadDialog::songSaved, this, [this](const QString& path) {
            const QString folder = QFileInfo(path).absolutePath();
            const bool inLibrary = std::any_of(m_library.folders().begin(), m_library.folders().end(), [&path](const QString& f) {
                return path.startsWith(QDir(f).absolutePath() + '/', Qt::CaseInsensitive);
            });
            if (!inLibrary && m_library.addFolder(folder))
            {
                refreshFoldersList();
            }
            startLibraryScan();
            showToast(tr("Saved “%1” to your music.").arg(QFileInfo(path).completeBaseName()));
        });
        connect(m_linkDialog, &LinkDownloadDialog::bookSaved, this, [this](const QString& path) {
            m_audiobooksPage->refreshBooks();
            showToast(tr("Saved “%1” to your audiobooks.").arg(QFileInfo(path).completeBaseName()));
        });
        connect(m_linkDialog, &LinkDownloadDialog::message, this, &PlayerWindow::showToast);
        m_linkDialog->preview()->volume = [this]() { return ownVolume() / 100.0f; };
        connect(m_linkDialog->preview(), &LinkPreview::soundingChanged, this, &PlayerWindow::previewSounding);
    }
    updateKnownArtists();
    // A link on the clipboard is probably what's wanted.
    const QString clipboard = QGuiApplication::clipboard()->text().trimmed();
    if (clipboard.startsWith(QLatin1String("http"), Qt::CaseInsensitive) && !clipboard.contains('\n'))
    {
        m_linkDialog->setLink(clipboard);
    }
    m_linkDialog->show();
    m_linkDialog->raise();
    m_linkDialog->activateWindow();
}

void PlayerWindow::updateKnownArtists()
{
    QStringList artists;
    for (const TrackInfo& track : m_library.tracks())
    {
        artists << track.artist;
    }
    SetKnownArtists(artists);
}

void PlayerWindow::previewSounding(bool sounding)
{
    if (sounding)
    {
        const bool playing = isSounding();
        m_pausedForPreview = shownPath();
        if (playing)
        {
            togglePlayPause();
        }
        m_resumeAfterPreview = playing;
        m_previewSounds = true;
        return;
    }
    m_previewSounds = false;
    if (m_resumeAfterPreview && !isSounding() && shownPath() == m_pausedForPreview)
    {
        togglePlayPause();
    }
    m_resumeAfterPreview = false;
}

// Find missing covers

void PlayerWindow::openMissingCovers()
{
    // One group per album (by name, like the Albums page), and one per song without an album.
    QVector<MissingCoversDialog::Group> groups;
    QHash<QString, int> albumIndex;
    for (const TrackInfo& t : m_library.tracks())
    {
        const QString album = t.album.trimmed();
        if (album.isEmpty())
        {
            const SongName name = SongNameForLookup(t.path, t.title, t.artist);
            groups.append({QString(), name.artist, name.title, {t.path}});
            continue;
        }
        const QString key = album.toLower();
        if (!albumIndex.contains(key))
        {
            albumIndex.insert(key, groups.size());
            groups.append({album, t.artist, QString(), {}});
        }
        groups[albumIndex.value(key)].paths << t.path;
    }
    if (groups.isEmpty())
    {
        showToast(tr("Add some music first."));
        return;
    }
    MissingCoversDialog dialog(m_network, groups, this);
    dialog.saveCover = [this](const QString& path, const QByteArray& jpeg) {
        return writeTrackFile(path, [&]() { return WriteCoverArt(path, jpeg, QStringLiteral("image/jpeg")); });
    };
    connect(&dialog, &MissingCoversDialog::coversSaved, this, [this](const QStringList& paths) {
        for (const QString& path : paths)
        {
            m_covers->invalidate(path);
            if (!m_queue.isEmpty() && m_queue.currentTrack().path == path)
            {
                updateNowPlayingUi(m_library.findTrackInfo(path));
            }
        }
        m_tracksTable->viewport()->update();
        m_albumGrid->update();
        if (!paths.isEmpty())
        {
            showToast(tr("Saved covers to %1 songs.").arg(paths.size()));
        }
    });
    dialog.exec();
}

} // namespace dusktune
