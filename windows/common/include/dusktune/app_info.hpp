#pragma once

#include <QByteArray>
#include <QSettings>
#include <QString>

#include "dusktune/carry_over.hpp"

namespace dusktune {

namespace app {

QString Version(); // "1.4.0", from project(VERSION) in CMakeLists.txt

inline constexpr const char* kRepoUrl = "https://github.com/biasnil/Dusktune";
inline constexpr const char* kSupportEmail = "workacckwanrong@gmail.com";
// Not /releases/latest: that can be an Android release (see update_checker.cpp).
inline constexpr const char* kReleasesApi = "https://api.github.com/repos/biasnil/Dusktune/releases?per_page=30";

// MusicBrainz and LRCLIB ask for a User-Agent that says how to reach the maintainer.
QByteArray UserAgent(); // "Dusktune/1.4.0 ( https://github.com/biasnil/Dusktune )"

}

// Dusktune.ini in the user's settings folder. Never change the names in it, or an update loses the settings.
QSettings AppSettings();
void UseSettings(const SettingsNames& names); // from FindSettings()

}
