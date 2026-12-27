#pragma once

#include <QString>
#include <QStringList>

namespace dusktune {

// A video and the tracks it plays behind.
struct WallpaperEntry
{
    QString id;              // UUID, made on creation
    QString videoPath;
    QStringList trackPaths;
};

}
