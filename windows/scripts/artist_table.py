#!/usr/bin/env python3
"""Builds resources/data/artists.names from the MusicBrainz database (CC0).

Smart title detection uses it to tell "Title - Artist" from "Artist - Title"
without internet: which names are artists and how well known they are, and
which artist made a single, EP or album of a given name. The app reads it in
qt_player/src/artist_table.cpp (Android: linkdownload/ArtistTable.kt); the key and the layout must match on both sides.

  python scripts/artist_table.py FOLDER

FOLDER holds four tables out of mbdump.tar.bz2, as they are in it: artist,
artist_alias, artist_credit and release_group. From
https://data.metabrainz.org/pub/musicbrainz/data/fullexport/ . The first three
are in the first 340 MB, so the whole 8 GB file isn't needed for them.

Only hashes are stored, never the names. Layout, little-endian:
  "AFN1", then for the names and again for the pairs:
  int count, int bits, int[2^bits + 1] bucket starts,
  short[count] the 16 bits of the hash after the bucket's, sorted per bucket;
  the names have byte[count] after that. Its low half: how well known the
  artist is, 1 to 15. Its high half: how many singles, EPs and albums by
  others are called that, 0 to 15 ("Lost" is a band, but mostly a title).
"""
import hashlib
import os
import re
import sys
import unicodedata

import numpy as np

OUT = os.path.join(os.path.dirname(__file__), "..", "resources", "data", "artists.names")
NAME_BITS, PAIR_BITS = 20, 21
LEGAL_NAME = "2"  # artist_alias.type: people's legal names say nothing about songs
GUEST = re.compile(r"\s+(?:feat\.?|ft\.?|featuring|with|vs\.?|&|x|and)\s+|\s*[,;、/]\s*", re.I)
BRACKET_END = re.compile(r"\s*[(\[（【][^()\[\]（）【】]*[)\]）】]\s*$")


def key(name):
    """The name as it's compared: no case, accents, spacing or punctuation, no "The"."""
    if name.isascii():
        text = name.lower()
    else:
        text = unicodedata.normalize("NFKD", name)
        text = "".join(c for c in text if unicodedata.category(c) != "Mn").lower().replace("ς", "σ")
    if text.startswith("the "):
        text = text[4:]
    if text.isascii():
        return re.sub("[^a-z0-9]", "", text)
    return "".join(c for c in text if unicodedata.category(c)[0] == "L" or unicodedata.category(c) == "Nd")


def hash64(text):
    return int.from_bytes(hashlib.md5(text.encode("utf-8")).digest()[:8], "big")


def rows(folder, table):
    path = os.path.join(folder, table)
    with open(path if os.path.exists(path) else path + ".tsv", encoding="utf-8", newline="\n") as f:
        for line in f:
            fields = line.rstrip("\n").split("\t")
            if len(fields) > 2:
                yield fields


def text(field):
    return field.replace("\\\\", "\\")


def level(count):
    """0 for none, then one more each time it doubles."""
    return min(15, count.bit_length())


def table(hashes, bits, values=None):
    order = np.argsort(hashes, kind="stable")
    hashes = hashes[order]
    starts = np.searchsorted(hashes >> np.uint64(64 - bits), np.arange((1 << bits) + 1, dtype=np.uint64)).astype("<i4")
    rest = ((hashes >> np.uint64(48 - bits)) & np.uint64(0xFFFF)).astype("<u2")
    out = [np.array([len(hashes), bits], "<i4").tobytes(), starts.tobytes(), rest.tobytes()]
    if values is not None:
        out.append(values[order].tobytes())
    return b"".join(out)


def main(folder):
    uses = {}  # key -> how often the name is credited
    main_key = {}  # credit id -> the first artist's key
    for f in rows(folder, "artist_credit"):  # id, name, artist_count, ref_count, ...
        name, count, refs = text(f[1]), int(f[2]), int(f[3])
        whole = key(name)
        if not whole:
            continue
        first = whole if count == 1 else key(GUEST.split(name, maxsplit=1)[0])
        main_key[int(f[0])] = (whole, first)
        if count == 1 or refs >= 3:
            uses[whole] = uses.get(whole, 0) + refs
    names = {}  # artist id -> key
    for f in rows(folder, "artist"):  # id, gid, name, ...
        k = key(text(f[2]))
        if k:
            names[int(f[0])] = k
            uses[k] = max(uses.get(k, 0), 1)
    others = {}  # key -> the same artist's other names
    for f in rows(folder, "artist_alias"):  # id, artist, name, locale, edits, updated, type, ...
        if f[6] == LEGAL_NAME:
            continue
        k, artist = key(text(f[2])), names.get(int(f[1]))
        if k and artist and k != artist:
            uses[k] = max(uses.get(k, 0), uses[artist] // 2, 1)
            if uses[artist] >= 20:
                others.setdefault(artist, set()).add(k)
    print(len(uses), "names")

    pairs = set()
    titled = {}  # key -> how many releases by others are called that
    for f in rows(folder, "release_group"):  # id, gid, name, artist_credit, type, ...
        credit = int(f[3])
        artists = main_key.get(credit)
        if credit == 1 or not artists:  # 1: Various Artists
            continue
        name = text(f[2])
        titles = {key(name), key(BRACKET_END.sub("", name))} - {""}
        for title in titles:
            if title in uses and title not in artists:
                titled[title] = titled.get(title, 0) + 1
        for artist in {*artists, *others.get(artists[1], ())}:
            for title in titles:
                pairs.add(hash64(artist + "\n" + title))
    print(len(pairs), "pairs")

    hashes = np.fromiter((hash64(k) for k in uses), np.uint64, len(uses))
    known = np.fromiter((level(n) + 16 * level(titled.get(k, 0)) for k, n in uses.items()), np.uint8, len(uses))
    data = b"AFN1" + table(hashes, NAME_BITS, known) + table(np.fromiter(pairs, np.uint64, len(pairs)), PAIR_BITS)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "wb") as f:
        f.write(data)
    print(len(data), "bytes ->", os.path.normpath(OUT))


if __name__ == "__main__":
    main(sys.argv[1])
