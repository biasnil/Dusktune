#include "dusktune/sync/sync_folder.hpp"

#include "dusktune/audio_formats.hpp"
#include "dusktune/sync/sync_wire.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QThread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace dusktune::sync {

namespace {

enum class Moved { Yes, Taken, OtherDisk, No };

#ifdef _WIN32
// The prefix allows paths longer than MAX_PATH.
std::wstring LongPath(const QString& path)
{
    const QString native = QDir::toNativeSeparators(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    if (native.startsWith(QLatin1String("\\\\?\\")))
    {
        return native.toStdWString();
    }
    return native.startsWith(QLatin1String("\\\\")) ? (QStringLiteral("\\\\?\\UNC") + native.mid(1)).toStdWString()
                                                      : (QStringLiteral("\\\\?\\") + native).toStdWString();
}
#endif

// Never replaces a file, not even one that appears at this very moment.
Moved MoveNew(const QString& from, const QString& to)
{
#ifdef _WIN32
    for (int tries = 0;; ++tries)
    {
        if (MoveFileExW(LongPath(from).c_str(), LongPath(to).c_str(), MOVEFILE_WRITE_THROUGH))
        {
            return Moved::Yes;
        }
        const DWORD error = GetLastError();
        if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)
        {
            return Moved::Taken;
        }
        if (error == ERROR_NOT_SAME_DEVICE)
        {
            return Moved::OtherDisk;
        }
        // A virus scanner often holds a new file for a moment.
        if ((error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) || tries == 10)
        {
            return Moved::No;
        }
        // "Access denied" also means that a folder has that name.
        if (QFileInfo::exists(to))
        {
            return Moved::Taken;
        }
        QThread::msleep(100);
    }
#else
    if (QFileInfo::exists(to))
    {
        return Moved::Taken;
    }
    return QFile::rename(from, to) ? Moved::Yes : Moved::No;
#endif
}

bool CopyWhole(const QString& from, const QString& to, const std::atomic<bool>& cancelled)
{
    QFile in(from);
    QFile out(to);
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        return false;
    }
    while (!in.atEnd())
    {
        const QByteArray data = in.read(1024 * 1024);
        if (cancelled.load() || data.isEmpty() || out.write(data) != data.size())
        {
            return false;
        }
    }
    return out.flush() && out.size() == in.size();
}

QDir MusicFolder()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::MusicLocation));
}

}

QString SyncMusicFolder()
{
    const QString old = OldSyncMusicFolder();
    return QFileInfo(old).isDir() ? old : MusicFolder().filePath(QStringLiteral("Dusktune Sync"));
}

QString OldSyncMusicFolder()
{
    return MusicFolder().filePath(QStringLiteral("AudioForge Sync"));
}

qint64 FreeBytes(const QString& folder)
{
    QString existing = QDir::cleanPath(folder);
    while (!QFileInfo(existing).isDir())
    {
        const QString parent = QFileInfo(existing).path();
        if (parent == existing || parent.isEmpty())
        {
            return -1;
        }
        existing = parent;
    }
    const QStorageInfo disk(existing);
    return disk.isValid() && disk.isReady() ? disk.bytesAvailable() : -1;
}

bool CanAddFiles(const QString& folder, const QString& id)
{
    QFile file(QDir(folder).filePath(id + QStringLiteral(".afpart"))); // the name SaveSong() uses
    const bool ok = QDir().mkpath(folder) && file.open(QIODevice::WriteOnly);
    file.remove();
    return ok;
}

QStringList PlayableExtensions()
{
    QStringList known{QStringLiteral("mp3"), QStringLiteral("m4a"), QStringLiteral("aac"), QStringLiteral("flac"),
                      QStringLiteral("ogg"), QStringLiteral("opus"), QStringLiteral("wav")};
    known.removeIf([](const QString& ext) { return !IsMusicFile(QStringLiteral("song.") + ext); });
    return known;
}

QString SaveSong(const QString& part, const QString& folder, const QString& name, const QString& ext, const QString& id,
                 const std::atomic<bool>& cancelled)
{
    if (!IsSyncExtension(ext) || !QDir().mkpath(folder))
    {
        return {};
    }
    const QDir home(folder);
    const QString safe = SafeFileName(name);
    QString from = part;
    const QString copy = home.filePath(id + QStringLiteral(".afpart")); // not a music ending, so no scan sees it
    QString result;
    for (int number = 1; number < 100000;)
    {
        const QString file = (number == 1 ? safe : QStringLiteral("%1 (%2)").arg(safe, QString::number(number))) + QLatin1Char('.') + ext;
        const QString path = home.filePath(file);
        // Whatever the name was, the file must be directly in this folder.
        const QFileInfo place(QDir::cleanPath(path));
        if (file.contains(QLatin1Char('/')) || file.contains(QLatin1Char('\\')) || place.fileName() != file
            || place.absolutePath().compare(QDir::cleanPath(home.absolutePath()), Qt::CaseInsensitive) != 0)
        {
            break;
        }
        const Moved moved = MoveNew(from, path);
        if (moved == Moved::Yes)
        {
            result = path;
            break;
        }
        if (moved == Moved::Taken)
        {
            ++number;
        }
        else if (moved == Moved::OtherDisk && from == part && CopyWhole(part, copy, cancelled))
        {
            from = copy;
        }
        else
        {
            break;
        }
    }
    if (result.isEmpty())
    {
        QFile::remove(copy);
    }
    else if (from != part)
    {
        QFile::remove(part);
    }
    return result;
}

}
