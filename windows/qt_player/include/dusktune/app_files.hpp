#pragma once

#include <QJsonObject>
#include <QString>

namespace dusktune {

// Where Dusktune.ini lives (%APPDATA%\Dusktune on Windows); every other data file sits next to it.
QString AppDataFolder();

// Empty if the file is missing or unreadable.
QJsonObject ReadJsonFile(const QString& path);

// Writes a temp file and renames it, so a crash can't leave half a file.
// Creates the folder if needed; logs a failure.
void WriteJsonFile(const QString& path, const QJsonObject& object);

// Opens Explorer with the file selected (the containing folder elsewhere).
void ShowInFileManager(const QString& path);

}
