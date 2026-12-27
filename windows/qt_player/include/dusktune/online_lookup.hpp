#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <optional>

class QNetworkAccessManager;

// For "Find missing info" and "Find missing covers": Apple's search, then Deezer's; neither needs an account.
// Nothing here writes to a file.
namespace dusktune {

struct OnlineSongInfo
{
    QString title;
    QString artist;
    QString album;
    QString albumArtist;
    QString genre;
    int year = 0;
    int trackNumber = 0;
    QString coverUrl; // a large one (600 px from Apple, 1000 px from Deezer)
    QString source;   // "Apple Music" / "Deezer"
};

// `album` helps to pick the right one. `done` gets nothing when neither service knows the song.
// `context` going away cancels the call.
void LookupSongInfo(QNetworkAccessManager* network, QObject* context, const QString& artist, const QString& title,
                    const QString& album, const std::function<void(std::optional<OnlineSongInfo>)>& done);

// `done(url, source)`: an empty url when there's none.
void LookupAlbumCover(QNetworkAccessManager* network, QObject* context, const QString& artist, const QString& album,
                      const std::function<void(const QString&, const QString&)>& done);

// For a song without an album: the cover of the release it's on.
void LookupSongCover(QNetworkAccessManager* network, QObject* context, const QString& artist, const QString& title,
                     const std::function<void(const QString&, const QString&)>& done);

// For comparing names across services: no case, accents, punctuation or "(Remastered)"-style extras.
QString NormalizedName(const QString& name);

}
