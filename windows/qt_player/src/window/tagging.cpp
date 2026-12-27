#include "dusktune/player_window.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/audio_edit.hpp"
#include "dusktune/audiobooks_page.hpp"
#include "dusktune/cover_art_writer.hpp"
#include "dusktune/dialogs/manual_tag_dialog.hpp"
#include "dusktune/dialogs/musicbrainz_result_dialog.hpp"
#include "dusktune/dialogs/song_editor_dialog.hpp"
#include "dusktune/genre.hpp"
#include "dusktune/online_lookup.hpp"
#include "dusktune/title_rules.hpp"
#include "dusktune/track_metadata.hpp"
#include "dusktune/track_metadata_tags.hpp"
#include "dusktune/warnings.hpp"
#include "dusktune/widgets/library_views.hpp"

#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSlider>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

// Editing songs: tags, covers, MusicBrainz, the song editor
namespace dusktune {

namespace {

// In a quoted Lucene phrase only `"` and `\` are special: titles like "AC/DC: Live (1992)" stay whole.
QString LucenePhrase(const QString& value)
{
    QString escaped = value;
    escaped.replace("\\", "\\\\");
    escaped.replace("\"", "\\\"");
    return "\"" + escaped + "\"";
}

} // namespace

void PlayerWindow::openManualTagDialog(QString path)
{
    if (path.isEmpty())
    {
        path = selectedTrackPath(); // the Tracks list's row
    }
    if (path.isEmpty())
    {
        return;
    }

    QMap<QString, QString> tags = ReadAllTags(path);

    ManualTagDialog dialog(path, tags, ReadCoverArt(path), this);
    if (const DetectedGenre* genre = m_songData->genreFor(m_library.findTrackInfo(path));
        genre && genre->status == DetectedGenre::Status::Ok)
    {
        dialog.setDetectedGenre(genre->label(), genre->subgenre.isEmpty() ? genre->broad : genre->subgenre);
    }
    dialog.setSaveFunction([this, path](const QMap<QString, QString>& newTags) {
        return writeTrackFile(path, [&]() { return WriteAllTags(path, newTags); });
    });

    connect(&dialog, &ManualTagDialog::fillFromInternetRequested, this, [this, &dialog, path]() {
        lookupSelectedTrackOnMusicBrainz(&dialog, path);
    });
    // Find missing info: Apple, then Deezer; only the empty fields are filled, and nothing is written before Save.
    connect(&dialog, &ManualTagDialog::findMissingInfoRequested, this, [this, &dialog, path]() {
        const auto [artist, title] = SongNameForLookup(path, dialog.tagValue("TITLE"), dialog.tagValue("ARTIST"));
        if (title.isEmpty())
        {
            dialog.setFindStatus(tr("Add the title first: it's what's looked up."));
            return;
        }
        dialog.setFindStatus(tr("Looking on Apple Music and Deezer…"));
        QPointer<ManualTagDialog> guard(&dialog);
        LookupSongInfo(m_network, &dialog, artist, title, dialog.tagValue("ALBUM"), [this, guard](std::optional<OnlineSongInfo> info) {
            if (!guard)
            {
                return;
            }
            if (!info)
            {
                guard->setFindStatus(tr("This song wasn't found on Apple Music or Deezer."));
                return;
            }
            const QMap<QString, QString> found = {
                {"TITLE", info->title},   {"ARTIST", info->artist}, {"ALBUM", info->album}, {"ALBUMARTIST", info->albumArtist},
                {"GENRE", info->genre},   {"DATE", info->year > 0 ? QString::number(info->year) : QString()},
                {"TRACKNUMBER", info->trackNumber > 0 ? QString::number(info->trackNumber) : QString()},
            };
            const int filled = guard->fillMissing(found);
            guard->setFindStatus(filled == 0 ? tr("Found on %1, but those fields are already filled.").arg(info->source)
                                             : tr("Filled %1 empty fields from %2. Click Save to keep them.").arg(filled).arg(info->source));
        });
    });

    if (dialog.exec() == QDialog::Accepted)
    {
        afterTrackFileWritten(path);
    }
}

void PlayerWindow::openChangeCoverDialog(QString path)
{
    if (path.isEmpty())
    {
        path = selectedTrackPath(); // the Tracks list's row
    }
    if (path.isEmpty())
    {
        return;
    }

    QString imagePath = QFileDialog::getOpenFileName(this, tr("Choose Cover Image"), QString(),
        tr("Images") + " (*.jpg *.jpeg *.png)");
    if (imagePath.isEmpty())
    {
        return;
    }

    QFile imageFile(imagePath);
    if (!imageFile.open(QIODevice::ReadOnly))
    {
        ErrorReporter::warn(this, tr("Couldn't read image"), tr("The selected image file couldn't be opened."));
        return;
    }
    QByteArray imageData = imageFile.readAll();
    QString mimeType = imagePath.toLower().endsWith(".png") ? "image/png" : "image/jpeg";

    if (!writeTrackFile(path, [&]() { return WriteCoverArt(path, imageData, mimeType); }))
    {
        ErrorReporter::warn(this, tr("Couldn't save cover"), tr("The file's cover art couldn't be written to."));
        return;
    }

    afterTrackFileWritten(path);
}

void PlayerWindow::openSongEditor(const QString& path)
{
    if (path.isEmpty() || !QFileInfo::exists(path))
    {
        ErrorReporter::warn(this, tr("Edit This Song"), tr("This song's file isn't there any more."));
        return;
    }
    if (m_engine.isPlaying() || m_engine.isCrossfading())
    {
        pause(); // it would talk over the preview
    }
    SongEditorDialog dialog(m_library.findTrackInfo(path), m_songData->statsFor(path).lyricsOffsetMs,
                            qMin(1.0f, ownVolume() / 100.0f), theme::tokens(m_darkMode), m_network, this);
    const auto isCurrent = [this, path]() { return !m_queue.isEmpty() && m_queue.currentTrack().path == path; };
    dialog.replaceSong = [this, path, isCurrent](const EditSource& source, const AudioEdit& edit, const std::function<bool()>& swap) {
        const auto moved = [&](double seconds) {
            return static_cast<double>(edit.fromSource(static_cast<qint64>(seconds * source.sampleRate()))) / source.sampleRate();
        };
        const bool loaded = isCurrent() && m_engine.isLoaded();
        const float cursor = loaded ? m_engine.cursorSeconds() : 0.0f;
        if (!writeTrackFile(path, swap))
        {
            return false;
        }
        // It's still the same song (play counts, playlists, lyrics), but not the same audio.
        m_songData->forgetAnalysis(path);
        if (const double resume = m_songData->resumePosition(path); resume >= 0.0)
        {
            m_songData->setResumePosition(path, moved(resume));
        }
        m_bookStore->moveBookmarks(path, moved);
        if (loaded)
        {
            clearAbRepeat();
            seekTo(static_cast<float>(moved(cursor)), true);
        }
        updateSmartOrder();
        afterTrackFileWritten(path);
        return true;
    };
    dialog.copySaved = [this](const QString&) { refreshLibrary(); };
    dialog.lyricsSaved = [this, path, isCurrent]() {
        m_songData->setLyricsOffset(path, 0);
        if (isCurrent())
        {
            m_lyricsOffsetMs = 0;
            fetchLyricsFor(m_queue.currentTrack());
        }
    };
    dialog.exec();
}

bool PlayerWindow::writeTrackFile(const QString& path, const std::function<bool()>& write)
{
    // The incoming side of a crossfade holds the file open too. The queue keeps its pick, so the fade restarts.
    if (m_engine.isCrossfading() && m_queue.hasPendingNext() && m_queue.pendingNextTrack().path == path)
    {
        m_engine.abortCrossfade();
        applyVolume();
    }

    const bool isPlayingTrack = m_engine.isLoaded() && !m_queue.isEmpty() && m_queue.currentTrack().path == path;
    if (!isPlayingTrack)
    {
        return write();
    }

    const float cursor = m_engine.cursorSeconds();
    const bool wasPlaying = m_engine.isPlaying();
    abortCrossfade();
    m_engine.unload();

    const bool written = write();

    if (m_engine.loadAndPlay(path))
    {
        m_engine.seekToSeconds(cursor);
        applyVolume();
        if (!wasPlaying)
        {
            m_engine.pause();
        }
        m_seekSlider->setRange(0, static_cast<int>(m_engine.lengthSeconds()));
        m_wasAtEnd = false;
    }
    else
    {
        ErrorReporter::warn(this, tr("Failed to reload track"), tr("Could not reload: %1").arg(QFileInfo(path).fileName()));
        setControlsEnabled(false);
    }
    return written;
}

void PlayerWindow::afterTrackFileWritten(const QString& path)
{
    // Read back, so the library has what was really saved.
    m_library.refreshTrack(path);
    ++m_libraryRevision;
    if (m_scanThread)
    {
        m_scanPending = true; // the scan running may have read the file before this: look again after it
    }
    if (IsInAudiobooks(path))
    {
        m_bookLibrary->rescan(); // its title, or which book it's in
    }
    syncLibraryChanged();
    m_covers->invalidate(path);
    m_queue.updateTrack(m_library.findTrackInfo(path));
    refreshTracksTable();
    refreshAlbumsAndArtists();
    updateLibraryStatsUi();
    refreshUpNext();

    if (!m_queue.isEmpty() && m_queue.currentTrack().path == path)
    {
        updateNowPlayingUi(m_library.findTrackInfo(path)); // the titles and cover just written
    }
}

void PlayerWindow::lookupSelectedTrackOnMusicBrainz(ManualTagDialog* targetDialog, QString path)
{
    if (m_musicBrainzLookupInFlight)
    {
        return; // e.g. "Fill from internet" clicked twice
    }

    if (path.isEmpty())
    {
        path = selectedTrackPath(); // the Tracks list's row
    }
    if (path.isEmpty())
    {
        return;
    }
    const TrackInfo info = m_library.findTrackInfo(path);
    QString title = info.title.isEmpty() ? QFileInfo(path).completeBaseName() : info.title; // a file opened outside the library
    QString artist = info.artist;

    // MusicBrainz's recording search endpoint (Lucene query syntax).
    QString query = "recording:" + LucenePhrase(title);
    if (!artist.isEmpty())
    {
        query += " AND artist:" + LucenePhrase(artist);
    }

    QUrl url("https://musicbrainz.org/ws/2/recording/");
    QUrlQuery urlQuery;
    urlQuery.addQueryItem("query", query);
    urlQuery.addQueryItem("fmt", "json");
    urlQuery.addQueryItem("limit", "10");
    url.setQuery(urlQuery);

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, app::UserAgent());

    m_musicBrainzLookupInFlight = true;

    // `target` goes null when its dialog is closed; forManualDialog tells that from a lookup without one,
    // so the result is dropped rather than written to disk.
    const bool forManualDialog = targetDialog != nullptr;
    QPointer<ManualTagDialog> target(targetDialog);
    QNetworkReply* reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, path, forManualDialog, target]() {
        handleMusicBrainzReply(reply, path, forManualDialog, target);
    });
}

void PlayerWindow::handleMusicBrainzReply(QNetworkReply* reply, const QString& path,
                                          bool forManualDialog, QPointer<ManualTagDialog> targetDialog)
{
    reply->deleteLater();
    m_musicBrainzLookupInFlight = false;

    if (forManualDialog && !targetDialog)
    {
        return; // the dialog was closed meanwhile: never write directly
    }

    if (reply->error() != QNetworkReply::NoError)
    {
        ErrorReporter::warn(this, tr("MusicBrainz lookup failed"), reply->errorString());
        return;
    }

    QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    QJsonArray recordings = doc.object().value("recordings").toArray();

    QVector<MusicBrainzCandidate> candidates;
    for (const QJsonValue& v : recordings)
    {
        QJsonObject rec = v.toObject();
        MusicBrainzCandidate c;
        c.title = rec.value("title").toString();

        QJsonArray artistCredit = rec.value("artist-credit").toArray();
        QStringList artistNames;
        for (const QJsonValue& a : artistCredit)
        {
            artistNames << a.toObject().value("name").toString();
        }
        c.artist = artistNames.join(", ");

        QJsonArray releases = rec.value("releases").toArray();
        if (!releases.isEmpty())
        {
            QJsonObject release = releases.first().toObject();
            c.album = release.value("title").toString();
            QString date = release.value("date").toString();
            if (date.size() >= 4)
            {
                c.year = date.left(4).toUInt();
            }
        }

        if (!c.title.isEmpty())
        {
            candidates << c;
        }
    }

    MusicBrainzResultDialog dialog(candidates, this);
    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }

    int idx = dialog.selectedIndex();
    if (idx < 0 || idx >= candidates.size())
    {
        return;
    }

    const MusicBrainzCandidate& chosen = candidates[idx];

    // The dialog's own Save writes it.
    if (forManualDialog)
    {
        if (targetDialog)
        {
            targetDialog->applyLookupResult(chosen.title, chosen.artist, chosen.album, chosen.year);
        }
        return;
    }

    if (!writeTrackFile(path, [&]() { return WriteBasicTags(path, chosen.title, chosen.artist, chosen.album, chosen.year); }))
    {
        ErrorReporter::warn(this, tr("Couldn't save tags"), tr("The file's tags could not be written to."));
        return;
    }

    afterTrackFileWritten(path);
}

} // namespace dusktune
