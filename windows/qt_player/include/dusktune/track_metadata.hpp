#pragma once

#include "dusktune/track_info.hpp"

namespace dusktune {

// The title falls back to the file name, the cover to an image in the same folder.
// Without includeCoverArt, coverArt stays empty, so a scan doesn't hold thousands of images in memory.
TrackInfo ReadTrackInfo(const QString& path, bool includeCoverArt = true);

// Embedded, else a cover image in the same folder, else empty.
QByteArray ReadCoverArt(const QString& path);

// False if the file couldn't be opened or saved.
bool WriteBasicTags(const QString& path, const QString& title, const QString& artist,
                     const QString& album, unsigned int year);

}
