# Dusktune for Windows and Linux

The desktop app, written in C++17 with Qt 6. What it does is in the [main README](../README.md).

The version is set in `CMakeLists.txt` (currently 1.4.2). Desktop releases are tagged with the plain number, for example `1.4.2`, because the update check compares with it.

Run every command below from this folder.

## Structure

```
windows/
├── CMakeLists.txt
├── README.md
├── resources/                   # app icon (.png for Qt, .ico/.rc for the Windows .exe),
│                                # i18n/*.json translations, about/*.md Terms & Privacy pages,
│                                # models/ genre detection's YAMNet model (scripts/convert_yamnet.py),
│                                # data/ artist names from MusicBrainz (scripts/artist_table.py)
├── vendor/
│   └── miniaudio.h              # third-party, single-header audio library
│
├── common/                      # UI-agnostic core (Qt Core/Network; no custom widgets)
│   ├── include/dusktune/
│   │   ├── track_info.hpp       # TrackInfo / PlaylistData structs
│   │   ├── wallpaper_data.hpp   # WallpaperEntry struct
│   │   ├── audio_engine.hpp     # miniaudio wrapper (playback + crossfade + EQ)
│   │   ├── playback_queue.hpp   # shuffle / repeat / history logic
│   │   ├── discord_presence.hpp # Discord Rich Presence over local IPC
│   │   ├── secret_store.hpp     # protects stored API keys (DPAPI on Windows)
│   │   ├── warnings.hpp         # ErrorReporter (warn/info/confirm + log file)
│   │   ├── app_info.hpp         # version, GitHub/support links, User-Agent
│   │   ├── translations.hpp     # interface language (loads resources/i18n/*.json)
│   │   ├── update_checker.hpp   # Settings > About > Version: newer release on GitHub?
│   │   ├── m3u.hpp              # .m3u/.m3u8 reading, matching to the library, writing
│   │   ├── visualizer_tap.hpp   # spectrum of what's playing, for the visualizer
│   │   ├── genre.hpp            # genre detection (YAMNet via ONNX Runtime)
│   │   ├── ffmpeg_audio.hpp     # AAC/M4A/OGG/Opus decoding for the audio engine (FFmpeg)
│   │   └── sync/                # Sync with the phone: pairing, matching, copying, playlists
│   └── src/
│       ├── main.cpp             # entry point
│       └── ...                  # one .cpp per header above
│
├── docs/EXTENDING.md            # how to add a page, a setting or a button
├── scripts/                     # deploy, installer, translation check, model and artist table
├── installer/dusktune.iss       # Inno Setup script
│
└── qt_player/                   # everything Qt-widget/TagLib specific
    ├── include/dusktune/
    │   ├── player_window.hpp    # main window (its code is in src/window/, one file per topic)
    │   ├── music_library.hpp    # folders/tracks/playlists
    │   ├── wallpaper_library.hpp# video wallpaper assignments (wallpapers.json)
    │   ├── track_metadata.hpp   # TagLib read/write (basic tags, ReplayGain, cover art)
    │   ├── track_metadata_tags.hpp # TagLib read/write of every tag (manual editor)
    │   ├── cover_art_writer.hpp # replaces embedded cover art
    │   ├── lyrics_provider.hpp  # .lrc parsing, sidecar + cached lyrics
    │   ├── sync/                # the Sync page and its dialogs, "Play on"
    │   ├── widgets/             # clickable / click-to-seek / video background / stacked widgets
    │   └── dialogs/             # track list, playlists, MusicBrainz, manual tags, wallpaper picker
    └── src/  (mirrors the above)
```

[docs/EXTENDING.md](docs/EXTENDING.md) shows how to add a page, a setting or a button.

## Building on Windows (MSYS2 UCRT64)

Install the dependencies from the MSYS2 UCRT64 terminal:

```
pacman -S mingw-w64-ucrt-x86_64-qt6-base mingw-w64-ucrt-x86_64-qt6-tools \
          mingw-w64-ucrt-x86_64-qt6-multimedia \
          mingw-w64-ucrt-x86_64-taglib mingw-w64-ucrt-x86_64-pkgconf \
          mingw-w64-ucrt-x86_64-onnxruntime mingw-w64-ucrt-x86_64-ffmpeg \
          mingw-w64-ucrt-x86_64-openssl mingw-w64-ucrt-x86_64-zxing-cpp
```

Sync uses the last two: OpenSSL for the encrypted connection and ZXing-C++ for the QR codes.

Then open this folder in VS Code and run CMake: Select a Kit (the MSYS2 UCRT64 GCC kit), CMake: Configure and CMake: Build.

Windows ships an older `onnxruntime.dll` in System32 and loads it before the one on PATH. The build copies MSYS2's copy next to `dusktune.exe` to avoid that. If the wrong one still gets loaded, genre detection reports a failure and everything else works.

### A folder that runs without MSYS2 or Qt

```
scripts/deploy_windows.sh build/dusktune.exe dist
```

From Git Bash, put `UCRT=/path/to/msys64/ucrt64` in front. The script runs `windeployqt6`, adds Qt's FFmpeg media plugin and OpenSSL, and keeps copying DLLs from `/ucrt64/bin` until nothing is missing. `windeployqt6` alone isn't enough, because it skips the roughly 80 libraries the FFmpeg plugin needs. Without them the app starts, but video wallpapers don't play and the log says `No QtMultimedia backends found`. To check a folder by hand, run this inside it. It should print nothing:

```
ldd multimedia/ffmpegmediaplugin.dll | grep /ucrt64/bin/
```

`scripts/build_installer.sh` makes such a folder and builds the setup from it with Inno Setup 6.

## Building on Linux (Debian/Ubuntu)

```
sudo apt install cmake g++ pkg-config qt6-base-dev qt6-multimedia-dev libtag1-dev \
                 gstreamer1.0-plugins-base gstreamer1.0-plugins-good
cmake -B build && cmake --build build
```

It also needs the development packages of Qt SVG, FFmpeg, OpenSSL, ONNX Runtime and ZXing-C++. Version 1.4.2 hasn't been built on Linux yet.

Qt Multimedia needs the GStreamer plugins at runtime for video wallpapers.

## Screenshots without clicking through

Set `DUSKTUNE_SNAPSHOT` to a list of pages and image files, and the app saves them a few seconds after it starts, then quits:

```
QT_QPA_PLATFORM=offscreen DUSKTUNE_SNAPSHOT="4:playlists.png;nowplaying:np.png" ./dusktune
```

Each page is a tab index or `nowplaying`.

## Translations

Interface text is written in English inside `tr("...")`. Each `resources/i18n/<code>.json` file maps the English text to a translation, and anything missing shows in English. The Terms and Privacy pages are `resources/about/{terms,privacy}_<code>.md`. After changing interface text, run:

```
python scripts/i18n_check.py
```

It lists missing strings, unused entries and translations whose `%1`/`%2` placeholders don't match. `--keys` prints every English string as a template for a new language. Add the new language to `LanguageOptions()` in `common/src/translations.cpp` and to `resources/text.qrc`.

## Where settings are stored

On Windows in `%APPDATA%\Dusktune\Dusktune.ini`, and on Linux in `~/.config/Dusktune/Dusktune.ini`. Smart playlists, play counts, detected genres, wallpapers and the other JSON files sit in the same folder, along with `warnings.log`. The Musixmatch API key is encrypted with Windows DPAPI on Windows and stored as-is on Linux.

The first start moves the settings of AudioForge, the old name of this app, to that folder and keeps a copy of the settings files in `before-dusktune`.
