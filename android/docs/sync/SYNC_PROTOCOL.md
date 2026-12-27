# Dusktune Sync: plan and protocol, version 1

Status: the Android side is built (not released). It was tried on an Android emulator against a
separate test program that plays the PC, over a real encrypted connection. Not yet tried: a real phone,
real Wi-Fi, and the real PC app. Section 15 has the exact rules that came out of that work: read it too.

This is the one description that the Android app and the PC app are both built
from. If the code and this file disagree, change one of them on purpose and tell
the other side. Words used below:

- **Show side**: the device that shows the QR code or the typed code.
- **Join side**: the device that scans or types it.
- **Must** is a rule. **Should** is advice.

Files next to this one: `sync_reference.py` (working code for the exact parts)
and `sync_vectors.json` (test values that both apps' unit tests must pass).

---

## 1. What the user gets

| Feature | Behaviour |
|---|---|
| Pairing | A QR code or a typed code, valid for 1 minute. Phone scans PC, or PC scans phone. Done once per pair of devices. |
| Sync | A button in Settings on both apps. It copies the songs each device is missing, both ways. Nothing starts by itself, and nothing is deleted or replaced. |
| Playlists and Loved | A switch on the Sync page: "Also sync playlists and loved songs". On by default. |
| Control | Either device controls the other: play, pause, next, previous, seek, volume, choose a song. |
| Play on | This device, the other device, or both. On both, the same song plays; exact timing is not needed. |

Not in version 1: podcasts, audiobooks, radio, wallpapers, equalizer settings,
play counts, more than one other device at a time, use over the internet,
Bluetooth, playing a song that only the other device has (it is copied first).

---

## 2. Decisions

1. **The PC listens, the phone connects.** A phone often sleeps and changes
   network. The only exception is pairing when the PC scans the phone (section 4.4).
2. **TLS with a self-made certificate on each side, remembered at pairing.** No
   accounts and no server. Each app accepts only the certificate it remembered.
3. **Small frames of JSON and bytes on that TLS connection.** No HTTP library and
   no WebSocket library, on either side.
4. **The receiver asks for files.** A file is only sent when the other side asks
   for one entry by its id. No path ever crosses the network.
5. **The device where Sync was tapped makes the plan** and shows it first.
6. **Each app's own player stays in charge of its own sound.** The other device
   sends requests and gets the state back.

---

## 3. Finding each other

UDP port **45832**, on the local network only.

- Ask: a broadcast to `255.255.255.255` and to each interface's own broadcast
  address, UTF-8 JSON: `{"af":"find","v":1}`
- Answer, sent straight back to the asker:
  `{"af":"here","v":1,"kind":"pc","name":"DESK-1","port":45833,"key":"9f2ac41b","pairing":true}`

`key` is the first 8 hex characters of the certificate fingerprint. `pairing` is
true while a code is on screen. `kind` is `pc` or `phone`.

Rules:

- Ask at 0, 1 and 3 seconds, then stop. Ask again only when the user asks, the
  network changes, or a paired phone tries to connect again (section 5.3).
- The PC answers while the app runs and Sync is turned on. The phone answers only
  while its code is on screen.
- Ask and answer only on network interfaces with a private address (section 11, rule 6).
- Answer at most 5 times a second. Ignore packets over 512 bytes and anything
  that is not exactly the ask above.
- An answer is only a hint. It proves nothing; TLS does (section 5.1).
- Keep all answers, one per address, at most 16. If a connection fails, has the wrong
  certificate or fails the proof, try the next answer with the same name (pairing)
  or the same `key` (paired) before showing an error.
- A paired phone tries the last address first, then asks.

The TLS port is **45833** if it is free, otherwise any free port. The answer and
the QR code always say which.

---

## 4. Pairing

### 4.1 Certificates

Each app makes one key and one certificate the first time Sync is opened, and
keeps them: EC P-256, self-signed, SHA-256, valid for 25 years, subject
`CN=AudioForge`. The **fingerprint** is SHA-256 over the whole DER certificate.

How each app does this: sections 12 and 13.

### 4.2 The code

Made by the show side with the system's secure random generator. It ends after
**60 seconds by the show side's clock**, after one right proof, or after 50 wrong
proofs with `how` = `code`. Then a new one appears while the page is open. Wrong QR
proofs are refused but not counted. One proof per connection. Proofs are checked one
at a time, and the code is used up in the same step that finds a proof right.

- **QR secret**: 16 random bytes, base64url without `=` (22 characters).
- **Typed code**: 8 characters from `0123456789ABCDEFGHJKMNPQRSTVWXYZ`, shown as
  `K7QF-2M9X`. When it is typed, ignore case, spaces and `-`, and read `O` as `0`,
  `I` and `L` as `1`.

The page shows the QR code, the typed code, and the seconds left.

QR text (one line, URL query style, values percent-encoded):

```
AFSYNC:1?n=DESK-1&k=pc&a=192.168.1.20:45833,10.0.0.4:45833&f=<fingerprint, base64url, 43 chars>&s=<QR secret>
```

`a` holds only private IPv4 addresses of interfaces that are up, those with a default
gateway first, at most 4. The join side tries all of them at the same time, 5 seconds
each, and keeps the first one whose certificate has the right fingerprint.

An app that reads a QR code without `AFSYNC:` says "This is not a Dusktune
code". With a higher version than it knows, it says to update.

### 4.3 The exchange

The join side opens a TLS connection to the show side. Both sides send their
certificate, and at this stage each accepts any certificate that is well formed.
A pairing connection starts with `pair.start`. It has **no** `hello`, carries only
`pair.*` and `error` (without `re`), and is closed after `pair.done` or any error.

- After a scan, the join side **must** stop if the certificate's fingerprint is
  not the one in the QR code.
- After a typed code, the join side finds show sides with section 3 (`pairing`
  true). With more than one, it asks the user which name.

Then, with messages as in section 5:

1. Join: `{"t":"pair.start","v":1,"name":"Pixel","kind":"phone","nonce":"<32 hex>","how":"qr"}` (`how` is `qr` or `code`)
2. Show: `{"t":"pair.nonce","v":1,"name":"DESK-1","kind":"pc","nonce":"<32 hex>"}`
3. Join: `{"t":"pair.proof","proof":"<64 hex>"}` = proofJoin
4. Show checks it. If it is right, the code is used up, and Show remembers Join's
   fingerprint, name and kind at once. Then:
   `{"t":"pair.ok","proof":"<64 hex>","port":45833,"addresses":["192.168.1.20"]}` = proofShow
5. Join checks proofShow. If it is right, Join remembers Show and sends
   `{"t":"pair.done"}`, which only closes the pairing page. The phone then opens
   `control` as usual (section 5).

A proof after the 60 seconds gets `expired`. The join side **must** close 30 seconds
after `pair.start`. The show side starts to compute K when it has sent `pair.nonce`.
While a code is on screen, `pair.start` is also accepted from a certificate that is
already remembered; it is then a new pairing.

The proofs (`||` joins bytes, fingerprints are the 32 raw bytes, nonces the 16 raw
bytes, secret is the ASCII text of the QR secret or the 8-character code):

```
T         = SHA-256("audioforge-pair-v1" || fpShow || fpJoin || nonceShow || nonceJoin)
K         = PBKDF2-HMAC-SHA256(secret, salt = nonceShow || nonceJoin, 600000 rounds, 32 bytes)
proofJoin = HMAC-SHA256(K, "join" || T)
proofShow = HMAC-SHA256(K, "show" || T)
```

Each side **must** use the fingerprints it really saw on this connection. Compare
proofs in constant time. The show side remembers nothing until proofJoin is right, and
the join side nothing until proofShow is right. Save it to disk at once.

Why this is safe with a short code: someone in the middle has another
certificate, so T is different and a passed-on proof is wrong. To make a right
one they must find 40 random bits, at 600,000 rounds a guess, before the join side
gives up. One fast graphics card then has a chance below 1 in a million.

### 4.4 When the PC scans the phone

The phone is the show side, so for up to 60 seconds it listens on a TLS port, and
the PC connects to it. The PC adds `"port"` and `"addresses"` of its own listener
to `pair.start`. After `pair.done` this connection closes, the phone stops
listening, and the phone connects to the PC as always.

### 4.5 Forgetting

"Forget this PC" / "Forget this phone" removes the remembered fingerprint and
closes the connection with `{"t":"bye","why":"not_paired"}`. The other side then
shows "Not paired any more" and offers to pair again. Songs that were copied stay.

---

## 5. The connection

### 5.1 TLS

TLS 1.2 or 1.3, certificates on both sides. After pairing, each side **must**
accept exactly the remembered fingerprint and close on anything else, before it
reads a single frame. Host names, dates and issuers are not checked.

- Check the fingerprint on the **finished** connection, from the other side's
  certificate, every time. A check only in Android's trust manager or in Qt's
  `sslErrors` is not enough: a resumed session or a certificate that the system
  already trusts skips it. No certificate: close.
- Use a separate TLS set-up for pairing, with session resumption off.
- One exception to closing at once, on the listening side only: if the certificate is not
  remembered, and no code is on screen or the first message is not `pair.start`, finish the
  handshake, send only `{"t":"bye","why":"not_paired"}` and close. The other side then shows
  "Not paired any more" and does not keep trying.

The phone opens two connections:

- `control`: all messages except `file.*`.
- `transfer`: `file.*`, so a big file never delays Pause. The phone opens it when it sends or
  answers `sync.start`, whenever it wants to send a `file.*` request and it is not open, and when
  the PC sends `{"t":"transfer.open","id":8}` on `control` (answer `ok`). The PC does that whenever it
  wants a file and `transfer` is not open, and sends its `file.get` after the `hello` on it. It closes it after 60 seconds without a file.

`hello`, `ping` and `pong` are used on both. A new connection with the same certificate
and channel replaces the old one.

### 5.2 Frames

```
4 bytes   length of what follows, big endian (type and payload)
1 byte    type: 1 = JSON (UTF-8 object), 2 = file bytes
n bytes   payload
```

- JSON payload: at most 1 MiB. File payload: 4 bytes transfer number (big endian),
  then at most 256 KiB of data.
- A longer length, another type, or JSON that is not an object: close.
- Check the length **before** reserving memory.
- Until the certificate is recognised or pairing is done: 4 KiB a frame, 10 seconds
  without a message (the TLS handshake counts), 30 seconds in total, at most 3
  connections at once from one address and 12 altogether.

### 5.3 Messages

Every JSON message has `"t"`. A request has an `"id"` (1, 2, 3...; each side counts
its own). The answer has `"re"` with that number. Unknown fields are ignored. An
unknown request is answered with the error `unknown`; an unknown message without an
id is ignored. A request without an answer in 15 seconds has failed.

Error: `{"t":"error","re":7,"code":"not_found"}`

| Code | Meaning | Text for the user |
|---|---|---|
| `unknown` | Message not known | The other app needs an update. |
| `bad` | Fields missing or wrong | Something went wrong. Try again. |
| `not_found` | No such entry | That song isn't there any more. |
| `busy` | A sync runs already | The other device is already syncing. |
| `space` | Not enough room | There isn't enough space on the other device. |
| `changed` | File changed during copying | (try once more, then "Couldn't copy") |
| `wrong_code` | Pairing proof wrong | That code isn't right. |
| `expired` | Pairing code ended | That code has expired. Use the new one. |
| `open_app` | The phone can't start a sync in the background | Open Dusktune on your phone, then tap Sync again. |
| `denied` | Turned off by the user | The other device doesn't allow this. |

First message on every connection except a pairing connection, from both sides,
without waiting for the other:

```json
{"t":"hello","v":1,"min":1,"app":"1.4.4","name":"Pixel","kind":"phone","channel":"control",
 "can":["library","sync","player","both","lists"],
 "exts":["mp3","m4a","aac","flac","ogg","opus","wav"]}
```

Only the phone, which opens the connection, decides `channel` (`control` or `transfer`) and must
send it. The PC leaves it out, and sends nothing but `hello` until it has read the phone's `hello`.

`exts` are the file endings this app can **list and play**, lower case, from the list in
section 7.2. A song whose ending the other side did not name is not missing there: never offer
it, and say "5 songs can't be played on DESK-1".

Use the highest version both know. With none in common, close and say which app
needs an update. Use a feature only when both list it in `can`.

`{"t":"ping","id":4}` every 10 seconds when nothing else was sent; the answer is
`{"t":"pong","re":4,"now":<ms>}`. After 25 seconds without anything the connection is
gone: show "Not connected". The phone then tries again after 1, 2, 5, 10 and 30 seconds, then every 30
seconds while its app is on screen or a sync is not finished, and otherwise on a network change,
when the app comes to the front, or when the user asks.

`now`, `at` and `startAt` are milliseconds of a clock that never jumps
(`elapsedRealtime`, `QElapsedTimer`), not the time of day.

---

## 6. Library

**Entry id**: 32 hex characters, `HMAC-SHA256(device secret, path or URI)` cut to 16
bytes. It is stable, says nothing about the path, and only the sender can turn it
back into a file, by looking it up in its own list.

Request `{"t":"lib.get","id":5,"from":0}`, answer, at most 500 entries
and at most 900 KiB, whichever comes first:

```json
{"t":"lib.page","re":5,"rev":"a81c","from":0,"total":1240,"next":500,"songs":[
 {"e":"<id>","title":"Hello","artist":"Adele","album":"25","durMs":295000,"size":7120331,
  "ext":"m4a","year":2015,"track":1001,"loved":true,"hidden":false}]}
```

- `next` is missing on the last page. If `rev` changes between pages, start again.
- `rev` is any text that changes when the list does. `{"t":"lib.changed","rev":"b002"}` is sent, at
  most once in 5 seconds, when it does.
- `title` is the tag. Without one it is the file name **without** its ending, on both apps.
  `artist` and `album` are empty when unknown, never "Unknown Artist" or "<unknown>".
- The list is the music in the Songs list, plus music the app has but does not show (left
  out for its length, hidden folder, folder marked podcast or audiobook) with
  `"hidden":true`. A hidden song counts as present in section 8, but is never copied,
  shown or played. Without this it would be copied again as a second file.
- `durMs` and `size` are 0 when unknown. `track` is disc x 1000 + track.
- At most 100,000 entries, and 500 characters a text. Cut longer texts.

---

## 7. Sync

### 7.1 Steps

The device where the user tapped Sync is the **driver**.

1. Driver sends `{"t":"sync.start","id":9,"lists":true}`. Answer `{"t":"sync.ready","re":9,"free":<bytes>}`,
   `busy` or `open_app`.
2. Driver reads the other library (section 6) and compares (section 8).
3. Driver shows the plan **before** anything is copied: "32 songs to this phone
   (210 MB), 8 songs to DESK-1 (51 MB), 3 to check". Everything missing is ticked.
   "To check" songs are not ticked. Not enough space: say how much is missing.
4. User taps **Copy all missing**. When no song is ticked, the button is "Continue" and the
   steps go on the same way.
5. Driver sends `{"t":"sync.want","id":10,"songs":["<driver's entry ids>"]}`, answer `ok`: the songs the other
   side should fetch. At most 20,000 ids a message, with `"more":true` on all but the last. It
   is always sent, with `"songs":[]` when the other side has nothing to fetch.
   At the same time the driver fetches its own.
6. Both send `{"t":"sync.progress","done":3,"failed":0,"total":8,"bytes":...,"of":...,"title":"Hello"}` at most twice a second,
   When its part is finished, each side scans the new songs, then sends
   `{"t":"sync.pairs","pairs":[["<id where the file came from>","<new id on the device that copied it>"]]}`
   (at most 5000 a message) and `{"t":"sync.done","copied":8,"failed":0}`. The device that copied the songs
   sends both. So for the device that receives `sync.pairs`, the first id is its own. Each side sends
   `sync.done` exactly once for its part, also when it had nothing to fetch; the other side
   only after the last `sync.want`.
7. With `lists`, playlists and Loved follow after **both** `sync.done` (section 7.4).
8. Driver sends `{"t":"sync.end"}`. Both show the result.

When a sync ends, on both sides: at `sync.end`; at `{"t":"sync.stop"}` from either side (no
`sync.end` follows); or 10 minutes after the connection was lost. Songs that arrived stay.

- A driver that leaves the plan page sends `sync.end`.
- After a reconnect the driver sends `sync.start` with `"resume":true`. If the other side still
  holds that sync, it answers `sync.ready`. The driver then sends the whole `sync.want` again; it
  replaces the old list, and songs copied already in this sync are not fetched again. Each side asks
  again for its open file with `at` and `ver`. A side whose part is finished sends all its `sync.pairs` and
  its `sync.done` again. If both `sync.done` had arrived, the driver starts step 7 from the beginning.
  Getting any of these twice does no harm. If the other side does not hold it, the answer is `not_found` and the driver makes a new plan.
- `sync.start` without `resume` from the current driver replaces the old sync.
- If both tapped: the PC answers the phone with `busy`; the phone drops its own request and
  answers the PC with `sync.ready`.

A song the user unticks can be left out for good with "Don't ask again". That list
is kept on the driver, by the other device's fingerprint and entry id.

### 7.2 One file

On the `transfer` connection. Either side may ask.

1. `{"t":"file.get","id":20,"e":"<id>","at":0}`. To go on with a part: `"at":4194304,"ver":"<from before>"`.
2. `{"t":"file.begin","re":20,"n":1,"size":7120331,"ver":"7120331-1766700000","ext":"m4a","name":"Adele - Hello"}`.
   `name` is "Artist - Title", or the own file name without its ending when the title tag is missing.
   `n` is the transfer number for the byte frames. `size` is always the whole file, also when `at` is not 0. `ver` changes when the file does; if it is not the asked one, the answer is `changed`.
3. Type 2 frames with `n`, in order, starting at byte `at` of the file.
4. `{"t":"file.end","n":1,"sha256":"<64 hex>"}`, over the **whole** file, also after a part.

Stop one: `{"t":"file.cancel","n":1}`. The sender stops at the next frame. If reading fails after
`file.begin`, the sender sends an error with the `re` of the `file.get`. `n` is never used twice on
a connection; ignore bytes and `file.end` with an `n` that is not open.

Rules:

- One file at a time in each direction.
- The sender keeps at most 4 MiB waiting in the socket.
- The receiver writes to a temporary place, checks size and SHA-256, and only then
  makes the song visible. A wrong checksum: delete, try once more from 0.
- Refuse a file over 2 GiB or, when the entry's size is known, bigger than it by more
  than 10%. Stop and delete the part as soon as it, counted from byte 0, is longer than `size`.
  Refuse with `space` when less than 500 MB would stay free.
- Only these endings: `mp3 m4a aac flac ogg opus wav`. The receiver **must** refuse a file (`bad`)
  unless `ext` is exactly one of them, in lower case, and equal to the `ext` of its library entry.
- To refuse or give up a file, the receiver sends `file.cancel` and deletes the part. It never sends
  `error` for its own request; `bad` and `space` here only choose the text on its own screen. The song
  counts as `failed`. After `space` it asks for no more files in this sync, counts the rest as
  failed, and sends `sync.pairs` and `sync.done` as usual.
- Parts are kept for 7 days.

### 7.3 Where songs go

| | Android | PC |
|---|---|---|
| Folder | `Music/AudioForge/` (MediaStore, `IS_PENDING` until done) | `Music\AudioForge Sync\`, added to the library's folders once |
| Name | `name` made safe + `.` + `ext` | the same |

Making a name safe **must** be done by the receiver, whatever it was sent: remove
`\ / : * ? " < > |` and control characters, no leading or trailing dots and spaces,
at most 120 characters and 200 bytes of UTF-8 (never cut a character in half), `Song` if
nothing is left, and on Windows not `CON`, `PRN`, `AUX`, `NUL`, `COM1`-`COM9`,
`LPT1`-`LPT9`, nor these with a superscript `¹`, `²` or `³` as the number. If the name exists, add ` (2)`. Never replace a file.

Scan once at the end. On the phone, each new song goes into `addedByHand` before it
becomes visible, so the length filter does not hide it.

### 7.4 Playlists and Loved

- Request `{"t":"lists.get","id":30}`, answer
  `{"t":"lists","re":30,"loved":["<id>"],"playlists":[{"name":"Gym","songs":["<id>"]}]}`.
- More than 20,000 ids: `lists.get` with `from`, and `next` in the answer, as in section 6;
  `lists.put` with `"more":true` on all but the last. A playlist cut in two has the same `name` twice.
- Each side merges the other's lists into its own, using the `same` pairs of section 8:
  - Loved: add only. Nothing becomes un-loved.
  - A playlist with the same name (ignoring case and outer spaces): add the songs it
    does not have, at the end, in the sent order. Otherwise make a new playlist.
  - Never remove a song, a playlist, or change an order.
- Songs that the receiver does not have are left out and counted: "2 songs of Gym
  aren't on this device".
- Smart playlists and covers are not sent.
- The driver sends its own lists first with `{"t":"lists.put","id":31,"loved":[...],"playlists":[...]}`, answer `{"t":"ok","re":31}`.

---

## 8. Is it the same song?

Exact rules: `compare()` and `partners()` in `sync_reference.py`. In words:

1. Same size in bytes, and lengths unknown or at most 1 second apart: **same**, whatever the titles say.
2. Split each title into its plain name, its version words (live, remix, acoustic, ...) and
   other words beside it, from brackets and from after " - ". "Remastered" is not a version word.
3. Different name or different version words: **different**.
4. Both artists known, and no name in common: **different**.
5. A length is unknown: **check**.
6. More than 10 seconds apart: **different**. More than 3 seconds (1 second when an artist
   is missing): **check**.
7. Each title has a word beside the name that the other lacks, such as "(Part 1)" and
   "(Part 2)": **check**.
8. Otherwise **same**.

Partners are one to one. List all `same` and `check` pairs and sort them by: `same` before
`check`, smaller length difference (unknown last), PC entry id, phone entry id. Take them in
that order and skip a pair when either song is used already. For each song not in a `same` pair
(it may be in a `check` pair):

- It is `same` as some song: not missing (a second copy). For playlists, Loved and playing it
  uses its first `same` pair in that order.
- Its best answer is `check`: shown under "To check".
- Otherwise: missing.

**Both** apps read the other library after `hello` on `control` and after each `lib.changed`, and
work out the pairs, off the UI thread. While files are being copied, wait until `sync.done`.
Only `same` pairs are used for playlists, Loved and playing. Pairs from `sync.pairs` are stored
and always count as `same` while both entries exist, whatever the tags say.

To be quick, group both libraries by size and by plain name first.

The rules must give the same answer in Kotlin, C++ and Python. So: lower-case without a locale,
go through code points and not UTF-16 units, use no "ignore case" flag and no built-in trim, and write
out `\b` and `\s` as the reference does. `versions` and `words` are sets: tests compare them as sets. The
test values were run in Java 21 and in C++ with Qt 6.11, and all of them passed.

Known limits: very new or rare characters can differ between Android versions. And a song tagged "Adele - Hello" by "AdeleVEVO" is not seen as "Hello" by
"Adele". The Sync page says: "Tidy names first with Clean up song names".

---

## 9. Player

### 9.1 State

Each side sends its state when it changes, and every 10 seconds while playing:

```json
{"t":"player.state","seq":41,"playing":true,"e":"<own id or missing>","title":"Hello","artist":"Adele",
 "durMs":295000,"posMs":61000,"at":<own clock, ms>,"volume":80,"shuffle":"off","repeat":"off",
 "next":true,"prev":true,"live":false,"rate":1.0,"group":"none"}
```

- The receiver counts the position on by itself between messages, at `rate` (missing means 1).
- `volume` is 0 to 200, as in both apps (over 100 is the boost). `shuffle`: `off`, `random`, `smart`.
  `repeat`: `off`, `all`, `one`. `group`: `none`, `leader`, `follower`.
- `seq` counts per connection. Ignore a state with a lower one. Each side sends its state on
  `control` once it has sent and received `hello`.
- Cover: `{"t":"art.get","id":50,"e":"<id>"}`, answer `{"t":"art","re":50,"jpeg":"<base64>"}`, at most 300 KB, longest side 512 px, or `not_found`.
  The receiver reads the size from the JPEG header first and ignores a cover over 1024 px.

### 9.2 Commands

`{"t":"player.do","id":60,"do":"pause"}`, answer `{"t":"ok","re":60}` or an error.

| `do` | Also |
|---|---|
| `play`, `pause`, `next`, `prev` | |
| `seek` | `"posMs"` |
| `volume` | `"value"` 0 to 200 |
| `shuffle`, `repeat` | `"value"` as in the state |
| `open` | `"songs":["<receiver's ids>"]` (at most 5000), `"index"`, `"posMs"`, `"play":true` |

`open` replaces the receiver's list **and** its hand-picked Up next. `songs` is in play order: the
shuffled order when shuffle is on, and the receiver plays it as sent. `index` counts in the list
that is sent. With more than 5000 songs, send the current one and those after it. `posMs` 0
means the start, also for a long song that was left half-way. A file that does not open gets
`not_found`, and no dialog appears on the receiver.

Use `play` and `pause`, never a toggle: a message that arrives late must not do the
opposite. While the user drags a slider, send at most 5 a second.

Each app has a setting "Allow control from the other device", on after pairing.
When it is off, the answer is `denied`. **A volume over 100 from the other device
is cut to 100**, so nobody gets a loud surprise.

### 9.3 Play on: this device, the other, or both

A "Play on" button in Now Playing opens the choice.

- **The other device**: send `open` with the current list as the receiver's ids and
  the position, and pause here once `ok` comes back. Songs without a partner are left
  out. If the current song has none: "DESK-1 doesn't have this song. Copy it and
  play?" copies that one song, then plays it. This is a normal sync with `"lists":false`: `sync.start`,
  `sync.want` with that one id, `sync.pairs`, `sync.done`, `sync.end`. The id for `open` comes from `sync.pairs`.
- **Back to this device**: use the last state received. Go to that song in the list that was paused
  here, or play it alone if it is not in it. Then send `pause`.
- **Both**: the device where it was chosen is the **leader**.

### 9.4 Both

1. Leader: `{"t":"group.start","id":70}`. Follower: `ok`, and `group` becomes `follower`. If both send
   it at once, the PC leads: it answers `busy`, the phone answers `ok`.
2. Clock difference: 5 pings, take the one with the shortest round trip:
   `offset = theirNow - (sent + received) / 2`.
3. At each song start, seek and resume, leader sends
   `{"t":"group.play","id":71,"e":"<follower's id>","posMs":0,"startAt":<follower's clock>}`, answer `ok` or `not_found`.
   `startAt` is 500 ms ahead, and `posMs` is where the leader will be then; the leader itself
   does not wait. If the time has passed, the follower starts at once at the right position. For a
   song without a partner on the follower, the leader sends `group.play` without `e`.
4. Pause: `{"t":"group.pause","posMs":61000}`.
5. The follower never goes to the next song by itself. At the end of the song it waits.
6. Buttons on the follower, also on its lock screen and headset, are sent to the leader as
   `player.do`. Volume stays local.
7. The follower corrects its position only when it is more than 2 seconds off, by one seek.
   While Both is on, the leader plays at speed 1.
8. The follower does not have the song (`e` is missing or not known): it stops its current song,
   answers `not_found`, stays quiet for that song, and both show "DESK-1 doesn't have this one".
9. End: `{"t":"group.stop"}` from either side. A lost connection also ends it, on both sides, and it
   does not start again by itself: the follower finishes its song and stops, the leader plays on.
10. A phone call or another app takes the sound on one device: only that device pauses. Until the
    user presses play there, it only remembers what `group.play` says. On the follower, that press is
    local: it joins at the leader's position.
11. After the end, the follower has its own list back, paused.

Gapless and crossfade work on the leader; the follower just starts the next song.
Podcasts, audiobooks and radio cannot be played on both.

---

## 10. When it works, and when not

| Situation | What happens |
|---|---|
| Phone app open, playing music, or paused for less than 10 minutes | Connected; both ways work. |
| Phone app closed and not playing | Android stops it. The PC shows "Open Dusktune on your phone". |
| A sync is running | The phone keeps going with a notification and Stop, also with the screen off. |
| PC app closed or asleep | The phone shows "Open Dusktune on your PC". |
| Guest Wi-Fi, VPN, or a router that separates devices | Not found. The page says: same Wi-Fi, not a guest network, VPN off. |
| Windows asks about the firewall, or blocked it before | The PC page says before it listens: "Allow Dusktune on the network you use now (Windows may call it public)". If the phone has not connected 15 seconds after pairing, it says "Windows Firewall may be blocking Dusktune", with a button to the firewall settings. |

---

## 11. Security rules, short list

1. No library, state, file or command before the remembered certificate is seen.
2. Ids only, never paths. The receiver makes every file name safe itself.
3. Check all lengths, counts and numbers before use, also from a paired device.
4. Pairing only while its page is open. 60 seconds, 50 tries, one use.
5. Never write codes, secrets, proofs or keys to a log.
6. Accept connections and UDP only from private addresses, and connect only to private addresses:
   10/8, 172.16/12, 192.168/16, 169.254/16. IPv4 only in version 1. This also goes for addresses from a
   QR code or `pair.*`. Read `::ffff:192.168.1.5` as the IPv4 address in it.
7. Nothing in Sync can delete, overwrite or rename a song on the other device.
8. One paired device at a time in version 1. Pairing a new one asks to replace the old one.
9. Text from the other device or from UDP is always shown as plain text (Qt:
   `setTextFormat(Qt::PlainText)`, escaped in tooltips and message boxes), without control
   characters. A device name is at most 40 characters.

---

## 12. PC work

The PC code today (1.4.1): Qt 6 with Network and Multimedia, OpenSSL files present in MSYS2.

1. **Show M4A and the others as music.** `MusicLibrary::ScanFolders` only finds `*.mp3` for music, and
   `MusicLibrary::rebuildIndex` removes every M4A/AAC outside podcast folders again. Change **both**:
   scan `mp3 m4a aac flac wav ogg opus`, and keep only `.m4b`, `.mp4` and the Audiobooks folder out of
   Songs. The phone saves its downloads as M4A, so without this synced songs do not appear and are
   copied again each time. FLAC and WAV already play. Add `ogg` and `opus` to `IsFfmpegAudioFile`, and make
   `ReadMpegExtras` open only m4a/aac as MP4. Name only what really works in `exts`.
2. `common`: frames, messages, pairing, `compare()`, `partners()`. Plain code, tested with
   `sync_vectors.json`. PBKDF2 is `QPasswordDigestor::deriveKeyPbkdf2` (about 0.6 s: on a worker thread).
3. Certificate: Qt can use one but not make one. Make it with OpenSSL (`libcrypto`). Give
   `ProtectSecret` the key as PEM text, not DER, and do not save it if the result lacks the
   `dpapi:` prefix. Use Qt's OpenSSL TLS backend, not Schannel, and copy `qopensslbackend.dll`,
   `libssl-3-x64.dll` and `libcrypto-3-x64.dll` by name in `windows/scripts/deploy_windows.sh`: they are loaded at run
   time, so its check with `ldd` does not find them, and today's installer does not have them.
4. `QSslServer` with `VerifyPeer`. In `sslErrors` (direct connection) call `ignoreSslErrors()` only so that the
   handshake can finish. The real check is in **one** place, after `encrypted` and before the first
   read, for server and client sockets: `peerCertificate()` is not null, and SHA-256 of `toDer()` is the
   remembered fingerprint. No certificate: `abort()`. Another certificate on the server: with a code
   on screen allow only `pair.*`; otherwise send `bye` / `not_paired`, read nothing, and use
   `disconnectFromHost()`, so that it is really sent. Another certificate on a client socket: `abort()`,
   except in pairing (section 4.3).
5. Waiting data is `bytesToWrite() + encryptedBytesToWrite()`; send the next piece on
   `encryptedBytesWritten` when that is under 4 MiB. `setReadBufferSize()` on every socket: 8 KiB before
   pairing is done, 1 MiB + 64 KiB after.
6. One network thread owns the server and all sockets. It never touches `MusicLibrary`, `SongDataStore`
   or `PlaybackQueue`: the UI thread gives it a copy of the song list when that changes, and commands
   go to the UI thread with `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`.
7. `saveSettings()` only runs at exit. Write the key, the certificate and the paired device at once
   (`QSettings::sync()`), and save the playlists right after a merge.
8. `open` and `group.play` need their own function in `PlayerWindow`: clear Playing Next, `m_queue.setQueue`, then
   `loadTrack(track, play, posMs / 1000)` with the position always given. `loadTrack` must return success
   and show no dialog when the request came from the other device. `shuffle` and `repeat` only have
   cycle functions: add setters.
9. Both: as leader, send `group.play` from `loadTrack`, `finalizeCrossfade` (with the position at that
   moment), `seekTo` and the Repeat One restart. As follower, `updatePlayback` must skip `prepareHandOff` and `next(true)`.
10. QR code: show with a small generator (Nayuki's qrcodegen, MIT) or zxing-cpp; scan with `QCamera` and
    zxing-cpp (MSYS2: `mingw-w64-ucrt-x86_64-zxing-cpp`). No camera: only show, or type the code.
11. Titles without a tag have the file ending in `ReadTrackInfo` today: cut it for `lib.page`. `track` is 0,
    and `size` comes from the file.
12. Sync page in Settings, and "Play on" in the player bar.

## 13. Android work

1. `sync/` package: frames, messages, pairing, `compare()`, `partners()`; plain Kotlin, tested with the same file.
2. Key in the Android Keystore: `PURPOSE_SIGN`, digests `DIGEST_NONE` **and** `DIGEST_SHA256` (TLS signs with
   NONEwithECDSA; with SHA-256 alone every handshake fails), no user authentication, no attestation; set
   subject and end date. Own `X509ExtendedKeyManager` that always returns this key. As server, `needClientAuth = true`.
   Keep the pairing, the device secret and "Don't ask again" in `noBackupFilesDir`. No Keystore key: not paired.
3. UDP ask and answer. Hold a `MulticastLock` only while the phone's code is on screen. Get the Wi-Fi or
   Ethernet `Network` with `registerNetworkCallback`, and bind the UDP and TCP sockets to it, or a phone
   with mobile data or a VPN looks in the wrong place.
4. QR code: ZXing core for both; camera with CameraX. `CAMERA` is asked when Scan is tapped; typing works without it.
5. A foreground service while syncing, type `connectedDevice` for both the GitHub and the Play version,
   because `dataSync` is limited in time and the Play version has it removed. Start it **before**
   answering `sync.ready`. If Android refuses (`ForegroundServiceStartNotAllowedException`, app in the
   background), answer `open_app`; never crash. While files are copied, hold a `PARTIAL_WAKE_LOCK`.
6. Manifest: `FOREGROUND_SERVICE_CONNECTED_DEVICE`, `CHANGE_WIFI_MULTICAST_STATE`, `CAMERA`, and the camera features with
   `required="false"`. Ask for `POST_NOTIFICATIONS` at the first Sync; Sync works without it. The Play
   Console wants a declaration for `connectedDevice`, with a video of pairing and syncing.
7. From target SDK 37 (Android 17) the app must ask for `ACCESS_LOCAL_NETWORK`. The app targets 36 now, and
   for 36 it must not be declared; the page should have a place for the question.
8. Files to `Music/AudioForge` as in `LibraryRepository.importFiles`, but with `MIME_TYPE` from `MimeTypeMap` for `ext`
   (never the `audio/mpeg` default, or a song becomes `Song.m4a.mp3`). Add `scanUri(target)` to `addedByHand`
   **before** `IS_PENDING` becomes 0. `refresh()` once at the end.
9. `PlaybackManager` (main thread only): `setShuffleMode`, `setRepeatMode`; `playQueue` with `play` and an exact
   start position; a follower mode that plays one song, ignores repeat, shuffle, crossfade and
   auto-advance, sends its buttons (also from `QueueForwardingPlayer`) to the leader, does not save its
   queue, and brings the user's own queue back, paused, at the end.
10. Sync page in Settings and in Settings search, "Play on" in Now Playing, five languages, privacy text.

---

## 14. Order of work

| Step | Done when |
|---|---|
| 1. Shared parts on both sides | Both apps' tests pass with `sync_vectors.json` |
| 2. TLS trial | A phone and the PC say `hello` to each other with checked certificates |
| 3. Pairing | All four ways work: each side shows, each side scans or types |
| 4. Library and plan | Both apps make the same plan for the same two libraries |
| 5. Copying | 500 songs both ways, with Wi-Fi turned off in the middle |
| 6. Playlists and Loved | A second sync changes nothing |
| 7. Control, then Play on, then Both | |

Do step 2 early. It is the part most likely to bring a surprise.

### Must be tested on real devices

- Pair, forget on one side while the other is off, pair again. A code after 61 seconds. A wrong code.
- A second phone that is not paired gets nothing.
- PC network set to Public; firewall question dismissed; Wi-Fi without internet and mobile data on.
- Sync tapped on the PC while the phone is locked, with and without music.
- Wi-Fi off during a file; phone locked during a sync; PC to sleep.
- Phone full; PC full.
- Two songs with the same name; a name that Windows does not allow; Chinese, Arabic and emoji names.
- A second sync right after the first copies nothing, also with songs that have no tags.
- Next pressed ten times quickly from the other device.
- Both: pause on one, next on the other, take the phone out of the Wi-Fi.

---

## 15. Clarifications

Exact rules for places where the sections above leave a choice. If a rule here and the text
above differ, this rule counts. The number in brackets is the section it belongs to.

### Pairing

1. (4.1) The certificate **must** have an EC P-256 key. Any other kind is refused in the handshake.
2. (4.2) In the QR text a space **must** be written `%20` and a plus sign `%2B`, never a bare `+`. The reader
   **must** decode every value and accept `:` and `,` in `a` both plain and percent-encoded, and the
   fields in any order.
3. (4.2) The join side **must** try all addresses in `a` at the same time. Addresses of virtual adapters may be among them.
4. (4.2) After a right proof the show side **must not** make a new code. The code counts as used until `pair.done`
   comes, the connection ends, or 10 seconds have passed. Then the page shows "Paired".
5. (4.2, 4.3) The show side **must** keep the secrets of the one code before the current one. A proof that is
   wrong for the current code but right for that one gets `expired`, not `wrong_code`, and does not count
   as a wrong try. It never pairs. A proof for a code that ended while the exchange was going on also gets `expired`.
6. (4.3) The show side **must** answer a `pair.start` with missing or wrong fields, or from a device of its own `kind`, with
   the error `bad`. The join side **must** leave out found devices of its own kind, and refuse a QR code or a `pair.nonce` of its own kind.
7. (4.3) `v` in `pair.nonce` **must** be the highest version both sides know: a version 1 app answers `1` to any
   `v` of 1 or more. A join side that gets a `v` it does not know stops and says that this app needs an update.
8. (4.3) Before it has read the first message, the listening side **must not** send anything, not even `hello`. The first
   message says what the connection is: `pair.start` or `hello`. The only exception is the `bye` of rule 10.
9. (4.3) The join side **must** send `pair.proof` within 10 seconds after `pair.nonce`. It waits for `pair.ok` until its own 30 seconds are over.
10. (4.3) An unknown device that comes when no code is on screen gets `bye` with `not_paired`, also when it wanted to pair. The join
    side **must** show a `bye` during pairing as "That code has expired".
11. (4.3) A remembered device that sends `pair.start` when no code is on screen **must** get the error `expired`. Its old pairing stays.
12. (4.3) If `pair.done` is lost, both sides are paired all the same. The show side **must not** undo it.
13. (4.3, 4.4) `port` and `addresses` in `pair.ok` are for a phone that joined. When the phone is the show side,
    the PC **must** ignore them: the phone does not listen afterwards.
14. (4.4) A PC that scanned or typed the phone's code **must** save the pairing before it sends `pair.done` or closes. The phone **must not** open
    `control` before the pairing connection has ended or 10 seconds have passed.
15. (11, rule 8) The question whether to replace the paired device **must** come before a code is shown, scanned or
    typed. The old device stays paired until the new pairing is saved. Then, if it is connected, it gets `bye` with `not_paired`.
16. (3) After a failed proof the join side tries the same code with the other devices that answered with the name the user knows, and
    with no others.

### Connection

17. (3) The ask is any JSON object with exactly the two fields `"af":"find"` and `"v":1`, in any order. The
    answering side **must** answer it and ignore everything else.
18. (5.1) TLS session resumption **must** be off on every connection, not only in pairing.
19. (5.3) On a normal connection the phone sends its `hello` first. The PC **must** send its `hello` only after it has read the phone's.
    With no version in common it still sends its `hello`, then closes, so that both sides know which app is too old.
20. (4.5, 5.1) `not_paired` is the only `why`. For every other end (app closed, connection replaced, no common version)
    the socket is closed without `bye`. A `bye` with another `why` **must** be read as a plain close.
21. (5.1) Whoever sends a last message (`bye`, or `error` in pairing) **must** then close only its sending direction, read and
    throw away what still comes (at most 64 KiB, at most 2 seconds), and then close. A socket that is closed with unread data can
    lose that last message. The reader **must** accept an end of the connection without a TLS close message.
22. (4.5, 5.1) A device that gets `bye` with `not_paired` **must** keep its saved pairing, show "Not paired any more" and stop
    trying. It tries once more each time the user asks for it or opens the Sync page. Only "Forget" or a new pairing removes the saved one.
23. (4.4) The phone's own listener is only for pairing. It closes any other connection from the remembered PC, without `bye`.
24. (5.1) Only the phone closes `transfer` when it is idle. The PC **must not** close it for that reason.
25. (5.1) If `transfer` breaks during a file while `control` still works, the phone closes `control` too and connects again. The PC
    **must** treat this like any lost connection and go on after the `sync.start` with `resume`.
26. (5.3) `ping` **must** be answered on both connections, also while a file is sent or a checksum is worked out. The 25 seconds count for each connection by itself.

### Library

27. (6) If a device cannot read its music now (no permission, not scanned yet), it **must not** answer `lib.get` with an empty list: everything
    would be copied again. The phone answers `open_app`, the PC answers `bad`. For `open_app` here the PC says "Open Dusktune on
    your phone and allow access to its music".
28. (6) `from` missing means 0. A `from` that is below 0 or past the end gets `bad`.
29. (6, 7.3) "Characters" in a length limit are UTF-16 units. Never cut a surrogate pair in half.
30. (8) Pairs from `sync.pairs` take part in the one-to-one order as `same` pairs. They are sorted with the others, by the same rules,
    and do not come first.
31. (8) A stored pair **must** count at once, before the new song is in the copy of the other library. An entry in `sync.pairs`
    whose first id is not in the receiver's own list is ignored.
32. (8) A pair with a hidden song means "not missing", but it is never used for playing, playlists or Loved. If the
    one-to-one partner of a shown song is hidden, its first `same` pair with a shown song, in the sort order, **must** be used instead. This is `stand_ins()` in `sync_reference.py`, with `standIns` in the test values.
33. (7.1, 8) "To check" counts songs, not pairs: each song that is left over with `check` as its best answer is one line, on
    whichever device it is. A doubtful pair is two lines. A tick copies that one song to the other device.

### Copying

34. (7.1) `free` is the real free space in bytes, with nothing taken off. The driver **must** take off the 500 MB itself, and
    "how much is missing" includes them.
35. (7.1, 7.2) 500 MB is 524,288,000 bytes, in the plan and in the receiver.
36. (7.1) The button says "Copy all missing" only when exactly all missing songs are ticked. Otherwise it says "Copy 12 songs". With
    nothing missing, nothing to check and `lists` off it says "Done" and sends `sync.end`.
37. (7.1) A device whose own `sync.start` was already answered with `sync.ready` **must** answer `busy`, also while it shows its
    plan. When both are still waiting for an answer, the PC wins as in 7.1.
38. (7.1) `sync.start` without `resume` **must** replace a sync that the other device started and that is still held, also when the connection was
    lost and `sync.stop` could not be sent. A user can also stop a held sync on their own device.
    Before it compares, each side **must** look at its music files again: the driver before the plan, the other side before `sync.ready`.
    The other side **must** still send `sync.ready` within 10 seconds, also when that look is not finished. A `lib.get` that comes during it
    waits for it and is not answered with `bad`; the 15 seconds of 5.3 count for it as for any request.
    A device that cannot read a part of its music now (a folder or a card is out of reach) answers `sync.start` with `bad`.
39. (7.1) `sync.want` when no sync from the other side is running gets `not_found`. `lists.put` and `lists.get` get `bad` then.
40. (7.1) The receiver of `sync.want` **must** read the other library again if its `rev` has changed. An id it still does not know counts as `failed`.
41. (7.1) After `resume` the receiver stops its part and waits for the new `sync.want`. It **must** accept `sync.want` after
    its own `sync.done`, and then sends all its `sync.pairs` and its `sync.done` again. The driver always sends `sync.want`, its
    `sync.pairs` and its `sync.done` again, also when only step 7 is left.
42. (7.1) After `resume` the driver starts step 7 when its own part is finished and it has ever had `sync.done` in this sync. The other side **must** accept
    `lists.put` then, also when its own second `sync.done` has not been sent yet.
43. (7.1) A song that failed is not tried again in the same sync, also not after `resume`. `copied` and `failed` in `sync.done` count the whole sync.
44. (7.2) After `file.begin` one more answer with the same `re` is allowed: `error`. The receiver **must** handle it in order with the byte
    frames, and give up that file. The code is `changed` when the file changed or became shorter, and `not_found` when it could not be read.
45. (7.2) The sender **must** send `file.begin` before it reads the file. With a large `at` the first bytes can take
    long, because the checksum covers the whole file. The receiver **must** wait 60 seconds without new bytes before it gives up.
46. (7.2) After 60 seconds without bytes, or when only `transfer` was lost, the receiver asks again with `at` and `ver`, at
    most 5 times for one file. After that it asks for no more files in this sync and counts the rest as failed.
47. (7.2) A new `file.get` means that the one before was given up. The sender **must** stop the old file without `file.end`
    and send the new one. A request that was still waiting for its turn gets `busy`.
48. (7.2) `at` over 0 without `ver`, or `at` below 0, gets `bad`. `at` past the end of the file gets `changed`.
49. (7.2) `name` is "Artist - Title" only when both tags are there. When one is missing it is the own file name without its ending.
50. (7.3) The 120 characters and 200 bytes are for the name without ` (2)` and without the ending. On Windows a name whose
    part before the first dot is a reserved name **must** get `_` in front.

### Lists

51. (7.1, 7.4) `lists` in `sync.start` is the driver's switch. If the switch on the other device is off, that device still answers:
    `lists.put` with `ok`, but it takes nothing, and `lists.get` with empty `loved` and `playlists`.
52. (7.1, 7.4) With `lists`, the other side **must** read the driver's library and work out the pairs before it sends `sync.done`, also when
    it has nothing to fetch. Then it can answer each `lists.put` within 15 seconds.
53. (7.4) All ids in `lists` and `lists.put` are the sender's own entry ids. Hidden songs are left out.
54. (7.4) `next` in `lists` is a whole number, larger than the `from` that was asked. It has no other meaning: the reader
    **must** send it back unchanged as `from`. A `from` that was not given out gets `bad`. A missing `from` is 0, and starts again with a fresh list.
55. (7.4) One `lists` or `lists.put` has at most 20,000 ids and at most 900 KiB, whichever comes first.
56. (7.4) A playlist with a new name is made also when it is empty or none of its songs are here. If the receiver has several
    playlists with that name, the first one gets the songs. Each song is added once.
57. (7.4) If `lists.put` comes again after `resume`, the counts of songs that are not here **must** start again from 0.

### Player

58. (9.1) The state and covers are sent also when "Allow control" is off. The switch is only for `player.do`, `group.start` and `group.play`.
59. (9.1) A cover is at most 307,200 bytes as a JPEG, before base64. Base64 is the standard kind with `=` and without line breaks.
60. (9.2) `open` **must** turn the receiver's shuffle off, because `songs` is already in play order. Its repeat stays as it is.
    The sender then sets repeat with its own `repeat` command if it is different.
61. (9.2) In `open`, unknown ids are left out. If the song at `index` is unknown or does not open, the answer is `not_found` and nothing
    changes on the receiver. `play` missing means true.
62. (9.2) `play`, `next`, `prev` and `seek` with nothing loaded are answered `ok` and do nothing. `prev` more than 3 seconds into a song goes to its start.
63. (9.2) Commands **must** be carried out in the order they came. The sender waits for each answer before the next command.
64. (9.2) While dragging, only the newest `volume` or `seek` value is kept, and one is sent at most every 200 ms. The value at the end of the drag **must** be sent.
65. (9.3) If this device is paused and the other one is already playing, choosing the other device **must** only move the control
    there. The list here is not sent, and the music there is not replaced.
66. (9.3) "Back to this device" works also without a connection, from the last state. `pause` is sent only when connected and the other device plays.
    If the user starts music on this device while it only controls the other one, this device sends `pause` to the other one.

### Both

67. (9.4) With "Allow control" off, `group.start` and `group.play` get `denied`, and so do the follower's buttons on a leader with it off.
68. (9.4) A follower **must** answer `player.do` from the leader with `bad`, except `volume` and `open`. Sent on, it would go round in a circle. `open` ends Both and plays there.
69. (9.4) A song chosen on the follower is sent to the leader as `open`, with the leader's ids. The leader plays it and Both goes on: the leader **must not** end the group.
70. (9.4) If the leader is paused when Both starts, it sends only `group.pause`. The follower gets the song with the next `group.play`.
71. (9.4) `startAt` missing, more than 60 seconds in the past or more than 5 seconds ahead means "now". `group.play` without a running group gets `bad`.
72. (9.4) For `not_found` the leader goes on with Both. For any other error to `group.play` it ends Both. So a follower **must** use `not_found` only for a song it lacks or cannot open.
73. (9.4, step 8) `group.play` without `e` has no title. The leader **must** send its `player.state` at every song change, also then. The
    follower takes the title from it, and waits up to 400 ms for it.
74. (9.4, step 7) During Both the leader **must** send `player.state` every 10 seconds. The follower corrects its position only from a state with
    `"playing":true` about the song of the last `group.play`, and not in the first second after a `group.play`. All other states change nothing in its playing.
75. (9.4, step 7) A `player.state` with `"playing":false` **must not** pause the follower. Only `group.pause` does.
76. (9.4, step 2) The follower measures the clock difference itself too, with its own 5 pings, to use `at`. Without a result it counts from when the message arrived.
77. (9.4) `player.state` and `group.play` for the same change can come in either order.
78. (9.4, steps 4 and 9) `group.pause` and `group.stop` have no `id`. With an `id` they are answered `ok`.
79. (9.4, steps 9 and 11) At `group.stop` the follower **must** stop at once and get its own list back, paused. Only after a lost connection does it finish its song first.
