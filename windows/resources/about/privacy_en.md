# Privacy

Dusktune is a music player that works on your computer. It has no accounts, no ads, no analytics and no tracking.

## What the app reads

The music folders you add, and the files you open. The camera, only while you scan a pairing code for Sync; no pictures are kept.

## What stays on your computer

Your settings, playlists and smart playlists, queue, play counts and loved songs, library cache, Key/BPM analysis, detected genres, video wallpaper and visualizer choices and the warnings log, in `%APPDATA%\Dusktune`, and the lyrics cache in your temporary files folder. Your Musixmatch API key is encrypted with Windows, so only your Windows account can read it.

If you pair a phone for Sync: its name, the key that recognises it, which songs are the same on both devices, and the songs you chose not to be asked about again are kept in the same folder. This computer's own Sync key is encrypted with Windows. Forget this phone on the Sync page removes the pairing.

Uninstalling Dusktune keeps this folder, so a reinstall keeps your library and playlists. Delete the folder to remove it all.

## What leaves your computer, and only when needed

**LRCLIB** (lrclib.net): to find lyrics, the song's title and artist.

**Musixmatch**: the song's title and artist, and your API key. Only if you added a key.

**MusicBrainz** (musicbrainz.org): the song's title and artist, when you use Tag Music > MusicBrainz or Fill from internet.

**GitHub** (api.github.com): one request for the list of Dusktune releases, to tell you about updates. Only when you click Version in Settings, or turn on Check for Updates Automatically (off unless you turn it on).

**YouTube and the other sites you use with Download from link**: the words you search for or the link you paste, and then the download itself. A preview of a search result streams its picture and a little of its sound from YouTube. The free tool that does this, yt-dlp, comes from GitHub, and looks there once a day for a newer version while you use Download from link.

**Discord**: if you turn on Rich Presence, the song's title, artist and playing time go to the Discord app on your computer, which shows them on your Discord profile.

**Sync with your phone**, only after you pair the two: the names, artists, albums, lengths and sizes of your songs, whether you love them, your playlists, the songs you copy, and what is playing with its cover go directly to Dusktune on your phone over your own local network, encrypted. The same comes back from it. None of it goes over the internet, and no server is involved. While Sync is on, other devices on the same network can see the name of this computer and that Dusktune runs on it.

Genre detection runs entirely on your computer. Nothing is uploaded.

These services see your computer's IP address, as any website you visit does. Their own privacy policies apply.

## Report a Problem

Report a Problem opens an email in your email app with the app version, Windows version and language filled in. Nothing is sent until you send it yourself.

## Your files

The app changes a song's tags or cover only when you save, and moves a file to the Recycle Bin only after you confirm. Sync adds songs to the {sync folder} folder in your Music folder; it never deletes or replaces any. Playlists and loved songs are only added to.

## Contact

[workacckwanrong@gmail.com](mailto:workacckwanrong@gmail.com)
