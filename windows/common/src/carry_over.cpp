#include "dusktune/carry_over.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/warnings.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#else
#include <QLocalSocket>
#include <cstdio>
#endif

// The app was called AudioForge. Its settings folder is renamed in one step, so it's always whole under one of the names.
// AudioForge.ini in it is renamed last: while it has that name, the next start goes on with the rest.
namespace dusktune {

namespace {

const QString kOld = QStringLiteral("AudioForge");
const QString kNew = QStringLiteral("Dusktune");
const QString kOldAppName = QStringLiteral("audioforge");
const QString kBackup = QStringLiteral("before-dusktune");
constexpr int kTries = 20; // virus scanners and backups let go of a file soon
constexpr int kTryMs = 100;

#ifdef Q_OS_WIN
constexpr Qt::CaseSensitivity kPathCase = Qt::CaseInsensitive;
#else
constexpr Qt::CaseSensitivity kPathCase = Qt::CaseSensitive;
#endif

struct Move
{
    QString from;
    QString to;
};

QString SettingsFolder(const QString& name)
{
    const QString file = QSettings(QSettings::IniFormat, QSettings::UserScope, name, name).fileName();
    return QFileInfo(file).absolutePath();
}

// The same folder as SettingsFolder() on Windows, but not on Linux.
QString DataFolder(const QString& appName)
{
    return QFileInfo(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).dir().absoluteFilePath(appName);
}

QString IniIn(const QString& folder, const QString& name)
{
    return QDir(folder).filePath(name + QStringLiteral(".ini"));
}

// Not in use: only a log, which a start that didn't get far can leave.
bool IsLeftover(const QString& folder)
{
    const QStringList inside = QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    return inside.isEmpty() || inside == QStringList{QStringLiteral("warnings.log")};
}

// Not QFile::rename: that copies when it can't rename, and could leave half a file.
bool Rename(const QString& from, const QString& to)
{
    for (int tries = 1;; ++tries)
    {
#ifdef _WIN32
        const bool renamed = MoveFileExW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(from).utf16()),
                                         reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(to).utf16()), MOVEFILE_WRITE_THROUGH);
#else
        const bool renamed = !QFileInfo::exists(to) && std::rename(QFile::encodeName(from).constData(), QFile::encodeName(to).constData()) == 0;
#endif
        if (renamed || tries == kTries)
        {
            return renamed;
        }
        QThread::msleep(kTryMs);
    }
}

bool OpenToRead(QFile& file)
{
    for (int tries = 1; !file.open(QIODevice::ReadOnly); ++tries)
    {
        if (tries == kTries || !file.exists())
        {
            return false;
        }
        QThread::msleep(kTryMs);
    }
    return true;
}

bool WriteWhole(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

QStringList JsonFilesIn(const QString& folder)
{
    QStringList files;
    for (const QFileInfo& file : QDir(folder).entryInfoList({QStringLiteral("*.json")}, QDir::Files | QDir::Hidden))
    {
        files << file.absoluteFilePath();
    }
    return files;
}

#ifdef _WIN32
// Held by a running AudioForge, and by us to keep one from starting. Closed when the process ends.
HANDLE g_oldAppMutex = nullptr;

void LetOldAppStart()
{
    if (g_oldAppMutex)
    {
        CloseHandle(g_oldAppMutex);
        g_oldAppMutex = nullptr;
    }
}

// AudioForge 1.4.1 and older have no mutex.
bool IsOldExeRunning()
{
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    DWORD ownSession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &ownSession);
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL more = Process32FirstW(list, &entry); more && !found; more = Process32NextW(list, &entry))
    {
        DWORD session = 0;
        found = QString::fromWCharArray(entry.szExeFile).compare(QLatin1String("audioforge.exe"), Qt::CaseInsensitive) == 0
             && ProcessIdToSessionId(entry.th32ProcessID, &session) && session == ownSession;
    }
    CloseHandle(list);
    return found;
}
#endif

bool IsOldAppOpen(const QString& oldFolder)
{
    // As AudioForge made it.
    const QByteArray hash = QCryptographicHash::hash(oldFolder.toLower().toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
    const QString name = kOld + QLatin1Char('-') + QString::fromLatin1(hash);
#ifdef _WIN32
    if (!g_oldAppMutex)
    {
        g_oldAppMutex = CreateMutexW(nullptr, FALSE, reinterpret_cast<const wchar_t*>((QStringLiteral("Local\\") + name).utf16()));
        const DWORD error = GetLastError();
        if (error == ERROR_ALREADY_EXISTS || error == ERROR_ACCESS_DENIED) // denied: it runs as administrator
        {
            LetOldAppStart();
            return true;
        }
    }
    return IsOldExeRunning();
#else
    QLocalSocket socket;
    socket.connectToServer(name);
    return socket.waitForConnected(200);
#endif
}

QString NewPath(const QString& text, const QVector<Move>& moves)
{
    const QString path = QDir::fromNativeSeparators(text);
    for (const Move& move : moves)
    {
        const qsizetype length = move.from.size();
        if (path.startsWith(move.from, kPathCase) && (path.size() == length || path.at(length) == QLatin1Char('/')))
        {
            const bool native = text.left(length) != path.left(length);
            return (native ? QDir::toNativeSeparators(move.to) : move.to) + text.mid(length);
        }
    }
    return text;
}

QJsonValue NewPaths(const QJsonValue& value, const QVector<Move>& moves)
{
    if (value.isString())
    {
        return NewPath(value.toString(), moves);
    }
    if (value.isArray())
    {
        QJsonArray fixed;
        for (const QJsonValue& item : value.toArray())
        {
            fixed << NewPaths(item, moves);
        }
        return fixed;
    }
    if (value.isObject())
    {
        const QJsonObject object = value.toObject();
        QJsonObject fixed;
        for (auto it = object.begin(); it != object.end(); ++it)
        {
            fixed.insert(NewPath(it.key(), moves), NewPaths(it.value(), moves)); // songs are saved under their path
        }
        return fixed;
    }
    return value;
}

// Runs write() on a file that may be read-only, and leaves that as it was.
template <class Write>
bool WriteAnyway(const QString& path, const Write& write)
{
    const QFile::Permissions before = QFile::permissions(path);
    const bool locked = !QFileInfo(path).isWritable();
    if (locked)
    {
        QFile::setPermissions(path, before | QFile::WriteOwner | QFile::WriteUser);
    }
    const bool written = write();
    if (locked)
    {
        QFile::setPermissions(path, before);
    }
    return written;
}

bool FixPathsInJson(const QString& path, const QVector<Move>& moves)
{
    QFile file(path);
    if (!OpenToRead(file))
    {
        return false;
    }
    const QByteArray bytes = file.readAll();
    file.close();
    // Parsing a big library takes a while, and hardly any file has such a path.
    if (!bytes.toLower().contains(kOldAppName.toLatin1()))
    {
        return true;
    }
    const QJsonDocument json = QJsonDocument::fromJson(bytes);
    const QJsonValue before = json.isArray() ? QJsonValue(json.array()) : QJsonValue(json.object());
    const QJsonValue after = NewPaths(before, moves);
    if (json.isNull() || after == before)
    {
        return true;
    }
    const QJsonDocument fixed = json.isArray() ? QJsonDocument(after.toArray()) : QJsonDocument(after.toObject());
    return WriteAnyway(path, [&]() { return WriteWhole(path, fixed.toJson(QJsonDocument::Compact)); });
}

bool FixPathsInIni(const QString& path, const QVector<Move>& moves)
{
    QHash<QString, QVariant> fixed;
    {
        const QSettings settings(path, QSettings::IniFormat);
        for (const QString& key : settings.allKeys())
        {
            const QVariant value = settings.value(key);
            if (value.typeId() != QMetaType::QString && value.typeId() != QMetaType::QStringList)
            {
                continue;
            }
            QStringList texts = value.toStringList();
            for (QString& text : texts)
            {
                text = NewPath(text, moves);
            }
            if (texts != value.toStringList())
            {
                fixed.insert(key, value.typeId() == QMetaType::QString ? QVariant(texts.first()) : QVariant(texts));
            }
        }
    }
    if (fixed.isEmpty())
    {
        return true;
    }
    // On a full disk QSettings waits for its lock file forever, so try with a file as big as the settings first.
    const QString trial = path + QStringLiteral(".trial");
    const bool hasRoom = WriteWhole(trial, QByteArray(QFileInfo(path).size() + 4096, ' '));
    QFile::remove(trial);
    return hasRoom && WriteAnyway(path, [&]() {
        QSettings settings(path, QSettings::IniFormat);
        for (auto it = fixed.cbegin(); it != fixed.cend(); ++it)
        {
            settings.setValue(it.key(), it.value());
        }
        settings.sync();
        return settings.status() == QSettings::NoError;
    });
}

}

SettingsNames FindSettings()
{
    const QString oldFolder = SettingsFolder(kOld);
    const QString newFolder = SettingsFolder(kNew);
    const bool finished = QFileInfo::exists(IniIn(newFolder, kNew));
    const bool started = !finished && QFileInfo::exists(IniIn(newFolder, kOld));
    if (!finished && !started && QFileInfo(oldFolder).isDir() && IsLeftover(newFolder))
    {
        return {kOld, kOld, kOldAppName};
    }
    const bool dataWaits = QFileInfo::exists(DataFolder(kOldAppName)) && !QFileInfo::exists(DataFolder(kNew));
    return {kNew, started ? kOld : kNew, dataWaits ? kOldAppName : kNew};
}

CarryOver CarryOverSettings()
{
    using Result = CarryOver::Result;
    const QString oldFolder = SettingsFolder(kOld);
    const QString newFolder = SettingsFolder(kNew);
    const SettingsNames now = FindSettings();
    UseSettings(now);

    // QSettings would take a file it can't open for an empty one.
    QFile ini(IniIn(SettingsFolder(now.folder), now.file));
    if (ini.exists() && !OpenToRead(ini))
    {
        return {Result::Unreadable, ini.fileName()};
    }
    ini.close();
    if (now.file == kNew)
    {
        return {};
    }

    const QString oldData = DataFolder(kOldAppName);
    const QString newData = DataFolder(kNew);
    if (now.folder == kOld)
    {
        if (IsOldAppOpen(oldFolder))
        {
            return {Result::OldAppOpen, {}};
        }
        QStringList files = JsonFilesIn(oldFolder) + JsonFilesIn(oldFolder + QStringLiteral("/sync"));
        if (QFileInfo(oldData) != QFileInfo(oldFolder))
        {
            files += JsonFilesIn(oldData);
        }
        if (ini.exists())
        {
            files << ini.fileName();
        }
        const QString backup = QDir(oldFolder).filePath(kBackup);
        bool saved = QDir().mkpath(backup + QStringLiteral("/sync"));
        for (const QString& path : std::as_const(files))
        {
            QFile file(path);
            if (!OpenToRead(file))
            {
                return {Result::Unreadable, path};
            }
            const QString sub = QFileInfo(path).dir() == QDir(oldFolder + QStringLiteral("/sync")) ? QStringLiteral("/sync/") : QStringLiteral("/");
            saved = saved && WriteWhole(backup + sub + QFileInfo(path).fileName(), file.readAll());
        }
        if (!saved)
        {
            QDir(backup).removeRecursively(); // the disk may be full
            ErrorReporter::logOnly(QStringLiteral("Couldn't copy the settings before moving them. Trying again at the next start."));
            return {};
        }
        if (QFileInfo::exists(newFolder))
        {
            QFile::remove(newFolder + QStringLiteral("/warnings.log")); // IsLeftover(): nothing else is in there
            QDir().rmdir(newFolder);
        }
        if (!Rename(oldFolder, newFolder))
        {
            ErrorReporter::logOnly(QStringLiteral("Couldn't rename %1: a program may be using a file in it. Trying again at the next start.").arg(oldFolder));
            return {};
        }
#ifdef _WIN32
        LetOldAppStart(); // it can't harm this folder any more
#endif
        UseSettings(FindSettings());
    }

    bool finished = !QFileInfo::exists(oldData) || QFileInfo::exists(newData) || Rename(oldData, newData);
    const QVector<Move> moves{{oldFolder, newFolder}, {oldData, newData}};
    QStringList files = JsonFilesIn(newFolder);
    if (QFileInfo(newData) != QFileInfo(newFolder))
    {
        files += JsonFilesIn(newData);
    }
    for (const QString& path : std::as_const(files))
    {
        finished = FixPathsInJson(path, moves) && finished;
    }
    finished = FixPathsInIni(IniIn(newFolder, kOld), moves) && finished;
    if (QFileInfo::exists(IniIn(newFolder, kOld)))
    {
        finished = finished && Rename(IniIn(newFolder, kOld), IniIn(newFolder, kNew));
    }
    UseSettings(FindSettings());
    if (!finished)
    {
        ErrorReporter::logOnly(QStringLiteral("Couldn't finish moving the settings to %1. Trying again at the next start.").arg(newFolder));
    }
    return {};
}

}
