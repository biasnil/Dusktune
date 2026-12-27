#pragma once

#include <QString>

namespace dusktune {

// The folder and file the settings are in: Dusktune/Dusktune.ini, or the names from when the app was AudioForge.
struct SettingsNames
{
    QString folder;
    QString file;
    QString appName; // Qt's name for the app: the folder of wallpapers.json and warnings.log
};
SettingsNames FindSettings();

struct CarryOver
{
    enum class Result { Done, OldAppOpen, Unreadable };
    Result result = Result::Done;
    QString file; // Unreadable: this one
};

// Gives AudioForge's settings folder its new name. If that isn't possible now, AppSettings() stays with the old
// names and the next start tries again. Must run before anything reads or writes settings, in one process at a time.
CarryOver CarryOverSettings();

}
