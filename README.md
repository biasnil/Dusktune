# Dusktune

Formerly AudioForge. A free music player for Android, Windows, Linux and iPhone. No ads, no tracking, no account and no subscriptions.

<p>
<img src="android/fastlane/metadata/android/en-US/images/phoneScreenshots/1.jpg" width="160">
<img src="android/fastlane/metadata/android/en-US/images/phoneScreenshots/2.jpg" width="160">
<img src="android/fastlane/metadata/android/en-US/images/phoneScreenshots/3.jpg" width="160">
<img src="android/fastlane/metadata/android/en-US/images/phoneScreenshots/4.jpg" width="160">
<img src="android/fastlane/metadata/android/en-US/images/phoneScreenshots/5.jpg" width="160">
<img src="android/fastlane/metadata/android/en-US/images/phoneScreenshots/6.jpg" width="160">
<img src="android/fastlane/metadata/android/en-US/images/phoneScreenshots/7.jpg" width="160">
<img src="android/fastlane/metadata/android/en-US/images/phoneScreenshots/8.jpg" width="160">
</p>

Download the latest version from the [releases page](https://github.com/biasnil/Dusktune/releases). Android releases are tagged `Androidv...`, desktop releases with the plain version number.

## What it does

It plays the music already on your device and lets you organise it: songs, albums, artists, genres, folders and playlists, with crossfade, gapless playback, ReplayGain and volume up to 200%.

- A 10-band equalizer with presets. Each output (speakers, headphones, car) can keep its own EQ.
- Effects: bass, 3D surround, reverb, stereo width, karaoke (vocal removal and key change), mono and balance. On the desktop also headphone correction for about 8,800 models.
- Synced lyrics from LRCLIB, Musixmatch or a local .lrc file, with a timing editor and .lrc export.
- A song editor: cut, trim and change the volume on the waveform, then save.
- Tag and cover art editing.
- Smart playlists (for example "genre contains Rock and year is after 2010"), Loved songs, play counts and .m3u import and export.
- A duplicate finder, A-B repeat, sleep timer, playback speed and resume for long tracks.
- A Now Playing visualizer in the cover's colours, or a GIF or looping video of your own behind each song.
- Offline genre detection with Google's YAMNet model.
- Podcasts: search, subscribe and download, or mark any folder as a podcast folder.
- Free LibriVox audiobooks from the Internet Archive, and internet radio from Radio Browser.
- Sync: the desktop app and the Android app copy missing songs to each other over your own Wi-Fi, share playlists, and play or control music on either device. Needs desktop 1.4.2 and Android 1.4.4 or newer.
- Also Android only: home-screen widgets, Android Auto, listening stats with a yearly recap, and key/BPM analysis for beat-matched crossfades and harmonic shuffle.
- Windows only: media keys, the Windows media overlay, taskbar controls and a tray icon.
- Discord Rich Presence on desktop.

The interface is in English, Français, 简体中文, 繁體中文 and Bahasa Melayu.

## Repository layout

```
windows/      desktop app for Windows and Linux (C++, Qt), see windows/README.md
android/      Android app (Kotlin, Jetpack Compose)
ios/          iPhone app (SwiftUI), see ios/AudioForge/README.md
```

## Building the desktop app

Open the `windows/` folder in VS Code, or run CMake from inside it. [windows/README.md](windows/README.md) has the packages to install, how to make a folder that runs on other PCs, and how the code is laid out. [windows/docs/EXTENDING.md](windows/docs/EXTENDING.md) shows how to add a page, a setting or a button.

## Building the Android app

Android 12 or newer (minSdk 31), targeting API 36. Open the `android/` folder in Android Studio, let Gradle sync, and run the `app` configuration.

There are two build flavors. `github` has the update check in Settings > About, and `play` leaves it out because Google Play doesn't allow pointing users at updates from elsewhere. Pick one under Build > Select Build Variant.

- GitHub release: run `./gradlew assembleGithubRelease`, tag it `Androidv<versionName>` (for example `Androidv1.4.1`, matching `android/app/build.gradle.kts`) and attach the APK. The update check only looks at `Androidv*` releases.
- Google Play: run `./gradlew bundlePlayRelease`, upload the `.aab`, and raise `versionCode` each time.

To sign release builds, copy `android/keystore.properties.example` to `android/keystore.properties` and fill it in. The changes in each version are in [android/CHANGELOG.md](android/CHANGELOG.md).

The YAMNet model (`app/src/main/assets/yamnet.tflite`) is committed. `android/scripts/fetch_yamnet.sh` downloads it again and checks its SHA-256.

## iPhone app

`ios/AudioForge/` is a SwiftUI app for iOS 17 and newer. See [ios/AudioForge/README.md](ios/AudioForge/README.md) for the Xcode setup.

## License

Dusktune is free software under the [GNU General Public License v3.0](LICENSE). You can use it, change it and share it, as long as what you share stays GPL-3.0 with its source. The libraries it uses keep their own licences, listed in each app's Acknowledgements.
