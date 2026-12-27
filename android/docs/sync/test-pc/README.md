# TestPc

A stand-in for the PC app of AudioForge Sync, to test the Android app against. It is written from
`SYNC_PROTOCOL.md`, `sync_reference.py` and `sync_vectors.json` only, without looking at the Android
code. Java 21, one file, no libraries. It plays no sound: the player only counts.

## Start

    set J=%JAVA_HOME%\bin
    %J%\javac -d out TestPc.java
    %J%\java -cp out TestPc --data pcdata --name DESK-1

Windows may ask about the firewall at the first start; allow it for the network in use. Put mp3 and m4a
files in `pcdata\music`. Files copied from the phone go to `pcdata\music\AudioForge Sync`.

| Option | |
|---|---|
| `--data <folder>` | Certificate, pairing, lists, parts. Default `testpc-data`. |
| `--music <folder>` | Default `<data>/music`. **Synced songs are written into it.** |
| `--name <text>` `--port <n>` | Device name; TLS port (default 45833, any free one when taken). |
| `--allow-loopback` | Also accept 127.x.x.x (emulator, `adb forward`, `adb reverse`). |
| `--bind <address>` | Listen on one address only. |
| `--advertise <a,b>` | Addresses for the QR code and `pair.ok`, e.g. `10.0.2.2` for an emulator. |
| `--control <n>` | Command port on 127.0.0.1, default 45999, 0 = none (then the end of input quits). |
| `--exts mp3,m4a` | Endings it lists and names in `hello`. Others of the seven have no tags read. |
| `--throttle <KiB/s>` | Send files slowly. |
| `--free <bytes>` | Pretend this much free space. |
| `--deny` | "Allow control from the other device" is off. |
| `--no-udp` | Neither answer nor ask on UDP. |
| `--kind phone` | Play the phone's role instead: it connects, and listens only while it shows a code. |
| `--bad <kind,...>` | Hostile behaviour, see below. |
| `--vectors <file>` | Check `sync_vectors.json` and stop. |

An emulator gets no UDP broadcast: use `--allow-loopback --advertise 10.0.2.2` and the QR text. The other
way, forward the phone's port with adb and use `join <code> 127.0.0.1:<port>`.

## Commands

One line each, on standard input or on TCP port 127.0.0.1:45999. Every event is printed to all of them as
`HH:mm:ss.SSS event key=value ...`; text with other than simple characters is in JSON quotes.

| Command | |
|---|---|
| `show` / `hide` | Show a code (event `code`: typed code and QR text), a new one each minute / stop. |
| `join <code>[, <name>]`, `join <code> <address:port>`, `join <QR text>` | Join a phone's code. |
| `find` | Ask on UDP and list the answers. |
| `status`, `lib`, `lib other`, `lists` | |
| `sync` | Read, compare, show the plan. `sync auto` copies at once, `sync nolists` leaves the lists out. |
| `copy`, `copy all`, `copy none` | Go on from the plan: what is missing, also the songs to check, nothing. |
| `skip <id>` | "Don't ask again". |
| `stop` | Leave the plan, or stop the sync. |
| `play` `pause` `next` `prev` `seek <ms>` `volume <n>` `shuffle <v>` `repeat <v>` `open <n>` | **Own** player (while following: sent to the leader). `n` is the number from `lib`. |
| `other play`, `other open <n>`, ... | The same on the **phone**; `n` from `lib other`. |
| `me play`, ... | The own player, also while following. |
| `playon phone`, `playon pc`, `playon both` | `playon phone copy`: copy the song first when the phone lacks it. |
| `interrupt` | A phone call: only this device pauses. |
| `drift <ms>` | Move the own position without telling, to see a follower correct it. |
| `art <n>` | Ask for the cover of song n of `lib other`. |
| `allow on`, `allow off` | Control from the other device. |
| `drop`, `drop <seconds>` | Cut the connections; and refuse new ones for that time. |
| `throttle <KiB/s>`, `delay <ms>` | Slow files; hold back each JSON message. |
| `bad <kind,...>`, `bad off` | Change the hostile behaviour (not `cert`). |
| `forget`, `quit` | |

## Hostile kinds

| Kind | What the phone should do |
|---|---|
| `name` | `file.begin` with `../../../evil/..\..\CON`: a safe name inside `Music/AudioForge`. |
| `ext` | `ext` = `exe`: `file.cancel`, failed. |
| `long` | More bytes than `size`: stop at once, delete the part, failed. |
| `sha` | Wrong SHA-256: once more from 0, then failed. |
| `frame` | A frame of 2 GB, 1.5 seconds after `hello`: close, reserve nothing. |
| `cert` | Another certificate than the remembered one or the one in the QR code: close before any message. |
| `html` | A device name with HTML in `hello`, UDP and the QR code: shown as plain text. |

## Files in the data folder

- `names.json`: `{"file.mp3":{"title":"..","artist":"..","album":"..","durMs":200000,"hidden":true}}` replaces what the tags say.
- `lists.json`: `{"loved":["file.mp3"],"playlists":[{"name":"Gym","songs":["file.mp3"]}]}`, paths from the music folder with `/`.
- `paired.json`, `pairs.json`, `skipped.json`, `identity.p12`, `device.secret`, `parts/`.

Changes in the music folder and in the two lists are seen within 5 seconds, not while a sync runs.

This is a test tool: it prints codes, the key store has a fixed password, and a new pairing replaces the old one
without a question. The real app must not do these things.

## Self test

    sh selftest.sh

Two TestPc programs, one with `--kind phone`, on 127.0.0.1 and 127.0.0.2. It takes about 2.5 minutes, one of
them waiting for a code to end. `selftest-data/log.txt` has every line of both.
