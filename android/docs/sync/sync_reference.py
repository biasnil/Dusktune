"""Dusktune Sync: reference for the parts both apps must do exactly alike.

    python sync_reference.py            writes sync_vectors.json
    python sync_reference.py --check    fails if sync_vectors.json is out of date

The rules are in SYNC_PROTOCOL.md (sections 4 and 8). Both apps' unit tests read
sync_vectors.json and must give the same answers.
"""
import base64, hashlib, hmac, json, os, re, struct, sys, unicodedata

ITERATIONS = 600_000
CODE_ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"  # no I, L, O, U


# --- Pairing (section 4) ---------------------------------------------------------

def clean_code(typed):
    """What the user typed -> the 8 characters, or None."""
    s = "".join(c for c in typed.upper() if c not in " -").replace("O", "0").replace("I", "1").replace("L", "1")
    return s if len(s) == 8 and all(c in CODE_ALPHABET for c in s) else None


def pairing(secret, fp_show, fp_join, nonce_show, nonce_join):
    t = hashlib.sha256(b"audioforge-pair-v1" + fp_show + fp_join + nonce_show + nonce_join).digest()
    k = hashlib.pbkdf2_hmac("sha256", secret.encode("ascii"), nonce_show + nonce_join, ITERATIONS, 32)
    return hmac.new(k, b"join" + t, hashlib.sha256).digest(), hmac.new(k, b"show" + t, hashlib.sha256).digest()


# --- Frames (section 5) ------------------------------------------------------------

def frame(kind, payload):
    return struct.pack(">IB", len(payload) + 1, kind) + payload


# --- Same song? (section 8) ----------------------------------------------------------

BRACKETED = re.compile(r"[(\[{（【「『]([^)\]}）】」』]*)[)\]}）】」』]")
# \b and \s mean different things in Python, Java, Android and Qt, so both are written out.
BLANKS = " \t\r\n\u00a0\u3000"  # not the language's own trim()
GAP = "[ \\t\u00a0\u3000]"
LETTER = "A-Za-z0-9\u00c0-\u024f\u0300-\u036f"
DASH_TAIL = re.compile(GAP + "[-–—]" + GAP + r"([\s\S]*)")  # no "." and no "$": line ends differ too
# Both cases written out: "ignore case" means something else in each language.
ARTIST_SPLIT = re.compile("[,;/&+、]|(?<![" + LETTER + "])(?:" + "|".join(
    "".join(f"[{c.upper()}{c}]" for c in word) for word in ("feat", "ft", "featuring", "and", "with", "x", "vs")) + ")(?![" + LETTER + "])")
# A different recording: these words, in brackets or after " - ", must be the same on both sides.
VERSION = {"live", "remix", "mix", "acoustic", "instrumental", "karaoke", "cover", "demo", "edit", "slowed",
           "sped", "reverb", "nightcore", "orchestral", "unplugged", "session", "reprise", "version"}
# Cut off after " - ", but still the same song.
SAME_SONG = {"remaster", "remastered"}
# A bracket with one of these says nothing about which recording it is.
NOISE = SAME_SONG | {"official", "video", "audio", "lyric", "lyrics", "mv", "feat", "ft", "featuring", "with"}


def norm(text):
    s = unicodedata.normalize("NFKD", text)
    s = "".join(c for c in s if not 0x300 <= ord(c) <= 0x36F)  # Latin accents only: か and が stay apart
    s = s.lower().replace("&", " and ")
    s = re.sub("['’`]", "", s)
    s = "".join(c if unicodedata.category(c)[0] == "L" or unicodedata.category(c) in ("Nd", "Mn", "Mc") else " " for c in s)
    return " ".join(s.split()).replace("ς", "σ")  # Qt has no final-sigma rule


def title_parts(title):
    """The plain name, its version words, and all other words that were beside the name."""
    extras = [m.group(1) for m in BRACKETED.finditer(title)]
    base = BRACKETED.sub(" ", title)
    tail = DASH_TAIL.search(base)
    if tail and (VERSION | SAME_SONG) & set(norm(tail.group(1)).split()):
        extras.append(tail.group(1))
        base = base[:tail.start()]
    if not norm(base):
        base, extras = title, []  # the whole title was in brackets
    words = [set(norm(e).split()) for e in extras]
    versions = VERSION & set().union(*words)
    if len(versions) > 1:
        versions.discard("version")  # "Acoustic Version" = "Acoustic"
    others = set().union(*(w for w in words if not w & NOISE)) - {"version"}
    return norm(base), sorted(versions), sorted(others)


def artist_names(artist):
    names = {n for n in (norm(p) for p in ARTIST_SPLIT.split(artist)) if n}
    return names or {norm(artist)} - {""}  # an artist called "X"


def compare(a, b):
    """'same', 'check' (ask the user) or 'different'. Entries: title, artist, durMs, size (0 = unknown)."""
    apart = abs(a["durMs"] - b["durMs"]) if a["durMs"] and b["durMs"] else None
    if a["size"] and a["size"] == b["size"] and (apart is None or apart <= 1000):
        return "same"  # the same file, whatever its tags say
    (name_a, version_a, words_a), (name_b, version_b, words_b) = title_parts(a["title"]), title_parts(b["title"])
    if name_a != name_b or version_a != version_b:
        return "different"
    if not name_a and a["title"].strip(BLANKS) != b["title"].strip(BLANKS):
        return "different"  # only symbols: "???" and "!!!"
    names_a, names_b = artist_names(a["artist"]), artist_names(b["artist"])
    known = bool(names_a and names_b)
    if known and not names_a & names_b:
        return "different"
    if apart is None:
        return "check"
    if apart > 10000:
        return "different"
    if apart > (3000 if known else 1000):
        return "check"
    if set(words_a) - set(words_b) and set(words_b) - set(words_a):
        return "check"  # "(Part 1)" and "(Part 2)", "(Clean)" and "(Explicit)"
    return "same"


def partners(pc, phone):
    """One-to-one pairs (pc id, phone id, result), the same on both devices. Entries also have "e".
    For playing, playlists and Loved see stand_ins()."""
    found = []
    for p in pc:
        for q in phone:
            result = compare(p, q)
            if result != "different":
                apart = abs(p["durMs"] - q["durMs"]) if p["durMs"] and q["durMs"] else 1 << 60
                found.append((result != "same", apart, p["e"], q["e"], result))
    used, pairs = set(), []
    for _, _, p, q, result in sorted(found):
        if ("pc", p) not in used and ("phone", q) not in used:
            used |= {("pc", p), ("phone", q)}
            pairs.append([p, q, result])
    return pairs


def stand_ins(pc, phone):
    """The song to use on the other device: {pc id: phone id}, {phone id: pc id}. Only "same", second copies
    too, and never a hidden song: if the one-to-one partner is hidden, the first shown "same" song."""
    pairs = [(p, q) for p, q, result in partners(pc, phone) if result == "same"]
    hidden = {s["e"] for s in pc + phone if s.get("hidden")}
    found = sorted((abs(p["durMs"] - q["durMs"]) if p["durMs"] and q["durMs"] else 1 << 60, p["e"], q["e"])
                   for p in pc for q in phone if compare(p, q) == "same")
    phone_of, pc_of = {}, {}
    for p, q in pairs + [(p, q) for _, p, q in found]:
        if p not in hidden and q not in hidden:
            phone_of.setdefault(p, q)
            pc_of.setdefault(q, p)
    return phone_of, pc_of


# --- Vectors --------------------------------------------------------------------------

def song(title, artist="", dur=200000, size=0):
    return {"title": title, "artist": artist, "durMs": dur, "size": size}


def vectors():
    fps, fpj = hashlib.sha256(b"certificate of the showing device").digest(), hashlib.sha256(b"certificate of the joining device").digest()
    ns, nj = bytes(range(16)), bytes(range(16, 32))
    pairs = []
    for secret in ("K7QF2M9X", base64.urlsafe_b64encode(bytes(range(100, 116))).rstrip(b"=").decode()):
        j, s = pairing(secret, fps, fpj, ns, nj)
        pairs.append({"secret": secret, "certShow": fps.hex(), "certJoin": fpj.hex(), "nonceShow": ns.hex(), "nonceJoin": nj.hex(),
                      "proofJoin": j.hex(), "proofShow": s.hex()})
    cases = [
        (song("Bye Bye Bye", "*NSYNC"), song("Bye Bye Bye", "NSYNC", 201500)),
        (song("Hello", "Adele"), song("Hello", "Lionel Richie")),
        (song("Hello", "Adele"), song("Hello (Live)", "Adele")),
        (song("Hello - Live at the Hall", "Adele"), song("Hello (Live)", "Adele")),
        (song("Perfect (Official Video)", "Ed Sheeran"), song("Perfect", "Ed Sheeran")),
        (song("Under Pressure", "Queen & David Bowie"), song("Under Pressure", "David Bowie")),
        (song("Under Pressure - Remastered 2011", "Queen"), song("Under Pressure", "Queen")),
        (song("Halo", "Beyoncé"), song("HALO", "Beyonce")),
        (song("Halo", ""), song("Halo", "Beyonce", 200800)),
        (song("Halo", ""), song("Halo", "Beyonce", 202000)),
        (song("Halo", "Beyonce", 0), song("Halo", "Beyonce")),
        (song("Halo", "Beyonce"), song("Halo", "Beyonce", 206000)),
        (song("Halo", "Beyonce"), song("Halo", "Beyonce", 240000)),
        (song("Halo", "A", 200000, 5123456), song("Halo", "B", 260000, 5123456)),
        (song("Track01", "", 200000, 5123456), song("Hello", "Adele", 200400, 5123456)),
        (song("Another Brick in the Wall (Part 1)", "Pink Floyd"), song("Another Brick in the Wall (Part 2)", "Pink Floyd", 202000)),
        (song("Song (Skrillex Remix)", "A"), song("Song (Cazzette Remix)", "A")),
        (song("Song (Clean)", "A"), song("Song (Explicit)", "A")),
        (song("Song (Explicit)", "A"), song("Song", "A")),
        (song("???", "A"), song("!!!", "A")),
        (song("???", "A"), song("\u00a0???", "A")),
        (song("Hello - x\u2028Live", "Adele"), song("Hello (x Live)", "Adele")),
        (song("ΟΔΟΣ", "Α"), song("Οδός", "Α")),
        (song("告白氣球", "周杰倫feat.蔡依林"), song("告白氣球", "蔡依林")),
        (song("Ñandú", "Ñandú"), song("Nandu", "Nandu")),
        (song("Hello\u00a0–\u00a0Live", "Adele"), song("Hello (Live)", "Adele")),
        (song("𠮷野家", "歌手"), song("𠮷野家", "歌手")),
        (song("稻香", "周杰倫"), song("稻香 (Live)", "周杰倫")),
        (song("かき", "歌手"), song("がき", "歌手")),
        (song("Ｈｅｌｌｏ", "Adele"), song("Hello", "ADELE")),
        (song("(I Can't Get No) Satisfaction", "The Rolling Stones"), song("Satisfaction", "The Rolling Stones")),
        (song("[Untitled]", "X"), song("Untitled", "X")),
        (song("한국어 노래", "가수"), song("한국어 노래", "가수", 202900)),
        (song("Creep (Acoustic Version)", "Radiohead"), song("Creep - Acoustic", "Radiohead")),
        (song("Love Story (Taylor's Version)", "Taylor Swift"), song("Love Story", "Taylor Swift")),
        (song("1", "X"), song("1", "Y")),
        (song("Believe (Club Remix)", "Cher"), song("Believe", "Cher")),
    ]
    pc = [dict(song("Halo", "Beyonce"), e="p1"), dict(song("Halo", "Beyonce", 201000), e="p2"), dict(song("Hello", "Adele", 206000), e="p3"),
          dict(song("Only PC", "A"), e="p4")]
    phone = [dict(song("Halo", "Beyonce", 201200), e="q1"), dict(song("Hello", "Adele"), e="q2"), dict(song("Only phone", "A"), e="q3")]
    # Hidden "h0" is the closest, but only the shown "h1" can be played.
    hidden_pc, hidden_phone = [dict(song("Halo", "Beyonce"), e="p1")], [dict(song("Halo", "Beyonce"), e="h0", hidden=True), dict(song("Halo", "Beyonce", 201000), e="h1")]
    second_pc = [dict(song("Halo", "Beyonce"), e="p1"), dict(song("Halo", "Beyonce", 202000), e="p2")]
    second_phone = [dict(song("Halo", "Beyonce"), e="q1"), dict(song("Halo", "Beyonce", 206000), e="q2")]
    typed = ["K7QF-2M9X", " k7qf 2m9x ", "KOQF-ILMX", "K7QF-2M9", "K7QF-2M9U", ""]
    return {
        "protocol": 1,
        "codes": [{"typed": t, "code": clean_code(t)} for t in typed],
        "pairing": {"iterations": ITERATIONS, "cases": pairs},
        "frames": [{"type": 1, "payloadUtf8": '{"t":"ping","id":1}', "hex": frame(1, b'{"t":"ping","id":1}').hex()},
                   {"type": 2, "payloadHex": "00000007aabbcc", "hex": frame(2, bytes.fromhex("00000007aabbcc")).hex()}],
        "norm": [{"text": t, "norm": norm(t)} for t in ["Beyoncé", "AC/DC", "Don’t Stop", "Simon & Garfunkel", "Ｈｅｌｌｏ", "がき", "İstanbul", "Ⅳ", "ไทย", "ΟΔΟΣ", "Ñandú"]],
        "artists": [{"artist": t, "names": sorted(artist_names(t))} for t in
                    ["Queen & David Bowie", "Eminem feat. Dido", "A WITH B", "əx B", "A wıth B", "X", "Lil Nas X", "Ñandú", ""]],
        "titles": [dict(zip(("title", "name", "versions", "words"), (t, *title_parts(t)))) for t in
                   ["Hello (Live)", "Hello - Live at the Hall", "Song - Other Part", "[Untitled]", "Creep [Acoustic Version]", "One (feat. Two) (Remix)", "Wall (Part 1)"]],
        "partners": {"pc": pc, "phone": phone, "pairs": partners(pc, phone)},
        "standIns": [dict(zip(("pc", "phone", "phoneOf", "pcOf"), (a, b, *stand_ins(a, b)))) for a, b in ((pc, phone), (hidden_pc, hidden_phone), (second_pc, second_phone))],
        "songs": [{"a": a, "b": b, "result": compare(a, b)} for a, b in cases],
    }


if __name__ == "__main__":
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sync_vectors.json")
    v = vectors()
    for c in v["songs"]:  # which side is which must never matter
        assert compare(c["b"], c["a"]) == c["result"], c
    text = json.dumps(v, ensure_ascii=False, indent=1) + "\n"
    if "--check" in sys.argv:
        ok = open(path, encoding="utf8").read() == text
        print("up to date" if ok else "OUT OF DATE")
        sys.exit(not ok)
    open(path, "w", encoding="utf8", newline="\n").write(text)
    sys.stdout.reconfigure(encoding="utf8")
    for c in v["songs"]:
        print(f"{c['result']:9}  {c['a']['title']} / {c['a']['artist']} / {c['a']['durMs']}   vs   {c['b']['title']} / {c['b']['artist']} / {c['b']['durMs']}")
    for c in v["codes"] + v["titles"] + v["norm"]:
        print(c)
