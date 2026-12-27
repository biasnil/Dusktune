#pragma once

#include <QString>
#include <QVector>

#include "dusktune/music_library.hpp"

namespace dusktune {

// A port of the Android app's Podcasts.kt. Episodes are the songs in folders marked Podcast.

struct PodcastShow
{
    QString name;
    QVector<TrackInfo> episodes; // newest first (then A-Z by title)
};

// The show is the first folder below the podcast folder; for a file right in it, the Album tag,
// else the podcast folder's name. Shows A-Z.
QVector<PodcastShow> PodcastShows(const MusicLibrary& library);

// Outros and ads: an episode counts as played this close to its end.
inline constexpr float kPodcastPlayedWithinSeconds = 30.0f;

}
