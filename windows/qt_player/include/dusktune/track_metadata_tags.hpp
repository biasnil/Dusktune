#pragma once

#include <QMap>
#include <QString>

namespace dusktune {

// Every tag TagLib's PropertyMap has for the file, by its upper-case name ("ALBUMARTIST").
// Several values are joined with "; ". Empty if TagLib can't open the file.
QMap<QString, QString> ReadAllTags(const QString& path);

// Tags that aren't in `tags` are removed from the file. False if it couldn't be opened or saved.
bool WriteAllTags(const QString& path, const QMap<QString, QString>& tags);

}
