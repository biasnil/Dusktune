#include "dusktune/app_info.hpp"

#include <QCoreApplication>
#include <QSettings>

#ifndef DUSKTUNE_VERSION
#define DUSKTUNE_VERSION "0.0.0" // set by CMakeLists.txt
#endif

namespace dusktune {

namespace {
SettingsNames g_settings{QStringLiteral("Dusktune"), QStringLiteral("Dusktune"), QStringLiteral("Dusktune")};
}

namespace app {

QString Version()
{
    return QStringLiteral(DUSKTUNE_VERSION);
}

QByteArray UserAgent()
{
    return QByteArray("Dusktune/") + DUSKTUNE_VERSION + " ( " + kRepoUrl + " )";
}

}

QSettings AppSettings()
{
    return QSettings(QSettings::IniFormat, QSettings::UserScope, g_settings.folder, g_settings.file);
}

void UseSettings(const SettingsNames& names)
{
    g_settings = names;
    QCoreApplication::setApplicationName(names.appName);
}

}
