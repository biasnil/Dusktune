#pragma once

#include <QString>
#include <QByteArray>

namespace dusktune {

// Replaces every picture in the file; false if it couldn't be opened or saved.
// `mimeType` has to match imageData: "image/jpeg" or "image/png".
bool WriteCoverArt(const QString& path, const QByteArray& imageData, const QString& mimeType);

}
