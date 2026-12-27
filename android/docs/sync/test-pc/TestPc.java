import javax.crypto.Mac;
import javax.crypto.SecretKeyFactory;
import javax.crypto.spec.PBEKeySpec;
import javax.crypto.spec.SecretKeySpec;
import javax.net.ssl.*;
import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.security.*;
import java.security.cert.X509Certificate;
import java.text.Normalizer;
import java.time.LocalTime;
import java.time.format.DateTimeFormatter;
import java.util.*;
import java.util.concurrent.*;
import java.util.function.Consumer;
import java.util.regex.*;
import java.util.stream.Collectors;

/**
 * Stand-in for the PC app of Dusktune Sync, written from SYNC_PROTOCOL.md alone. See README.md.
 *
 * Threads: all state is guarded by the lock of the TestPc object. Reader threads take it for each
 * message, so messages of one connection are handled in order. Nothing that can block on the network
 * runs under it: frames go to a queue per connection and a writer thread sends them.
 */
public class TestPc {

    // ---------------------------------------------------------------- JSON

    static final class Json {
        final String s;
        int i;

        Json(String s) { this.s = s; }

        static Object parse(String s) {
            Json j = new Json(s);
            Object v = j.value(0);
            j.blanks();
            if (j.i != s.length()) throw new IllegalArgumentException("text after the value");
            return v;
        }

        static Map<String, Object> object(String s) {
            Object v = parse(s);
            if (!(v instanceof Map)) throw new IllegalArgumentException("not an object");
            return cast(v);
        }

        void blanks() {
            while (i < s.length() && " \t\r\n".indexOf(s.charAt(i)) >= 0) i++;
        }

        IllegalArgumentException bad() { return new IllegalArgumentException("bad JSON at " + i); }

        Object value(int depth) {
            if (depth > 32) throw bad();
            blanks();
            if (i >= s.length()) throw bad();
            char c = s.charAt(i);
            if (c == '{') {
                Map<String, Object> m = new LinkedHashMap<>();
                i++;
                blanks();
                if (peek('}')) return m;
                while (true) {
                    blanks();
                    if (i >= s.length() || s.charAt(i) != '"') throw bad();
                    String k = string();
                    blanks();
                    if (!peek(':')) throw bad();
                    m.put(k, value(depth + 1));
                    blanks();
                    if (peek('}')) return m;
                    if (!peek(',')) throw bad();
                }
            }
            if (c == '[') {
                List<Object> l = new ArrayList<>();
                i++;
                blanks();
                if (peek(']')) return l;
                while (true) {
                    l.add(value(depth + 1));
                    blanks();
                    if (peek(']')) return l;
                    if (!peek(',')) throw bad();
                }
            }
            if (c == '"') return string();
            for (String w : new String[]{"true", "false", "null"})
                if (s.startsWith(w, i)) {
                    i += w.length();
                    return w.equals("null") ? null : (Object) w.equals("true");
                }
            Matcher m = NUMBER.matcher(s).region(i, s.length());
            if (!m.lookingAt()) throw bad();
            i = m.end();
            String n = m.group();
            if (n.matches("-?\\d{1,18}")) return Long.parseLong(n);
            return Double.parseDouble(n);
        }

        static final Pattern NUMBER = Pattern.compile("-?(?:0|[1-9]\\d*)(?:\\.\\d+)?(?:[eE][+-]?\\d+)?");

        boolean peek(char c) {
            if (i < s.length() && s.charAt(i) == c) {
                i++;
                return true;
            }
            return false;
        }

        String string() {
            StringBuilder b = new StringBuilder();
            i++;
            while (true) {
                if (i >= s.length()) throw bad();
                char c = s.charAt(i++);
                if (c == '"') return b.toString();
                if (c < 0x20) throw bad();
                if (c != '\\') {
                    b.append(c);
                    continue;
                }
                if (i >= s.length()) throw bad();
                c = s.charAt(i++);
                int at = "\"\\/bfnrt".indexOf(c);
                if (at >= 0) b.append("\"\\/\b\f\n\r\t".charAt(at));
                else if (c == 'u' && i + 4 <= s.length() && s.substring(i, i + 4).matches("[0-9a-fA-F]{4}")) {
                    b.append((char) Integer.parseInt(s.substring(i, i + 4), 16));
                    i += 4;
                } else throw bad();
            }
        }

        static String write(Object v) {
            StringBuilder b = new StringBuilder();
            write(v, b);
            return b.toString();
        }

        static void write(Object v, StringBuilder b) {
            if (v instanceof Map<?, ?> m) {
                b.append('{');
                boolean first = true;
                for (Map.Entry<?, ?> e : m.entrySet()) {
                    if (!first) b.append(',');
                    first = false;
                    write(e.getKey().toString(), b);
                    b.append(':');
                    write(e.getValue(), b);
                }
                b.append('}');
            } else if (v instanceof Collection<?> l) {
                b.append('[');
                boolean first = true;
                for (Object o : l) {
                    if (!first) b.append(',');
                    first = false;
                    write(o, b);
                }
                b.append(']');
            } else if (v instanceof CharSequence s) {
                b.append('"');
                for (int i = 0; i < s.length(); i++) {
                    char c = s.charAt(i);
                    if (c == '"' || c == '\\') b.append('\\').append(c);
                    else if (c == '\n') b.append("\\n");
                    else if (c < 0x20 || c == 0x7f) b.append(String.format("\\u%04x", (int) c));
                    else b.append(c);
                }
                b.append('"');
            } else b.append(v);
        }
    }

    @SuppressWarnings("unchecked")
    static <T> T cast(Object o) { return (T) o; }

    static Map<String, Object> obj(Object... kv) {
        Map<String, Object> m = new LinkedHashMap<>();
        for (int i = 0; i < kv.length; i += 2) if (kv[i + 1] != null) m.put((String) kv[i], kv[i + 1]);
        return m;
    }

    /** A field was missing or had the wrong type: the answer is "bad". */
    static final class Bad extends RuntimeException {
        Bad(String m) { super(m); }
    }

    static String str(Map<String, Object> m, String k) {
        if (m.get(k) instanceof String s) return s;
        throw new Bad(k);
    }

    static String str(Map<String, Object> m, String k, String def) { return m.get(k) instanceof String s ? s : def; }

    static long num(Map<String, Object> m, String k) {
        if (m.get(k) instanceof Long n) return n;
        if (m.get(k) instanceof Double d && d == Math.rint(d) && Math.abs(d) < 9e15) return d.longValue();
        throw new Bad(k);
    }

    static long num(Map<String, Object> m, String k, long def) {
        try {
            return num(m, k);
        } catch (Bad e) {
            return def;
        }
    }

    static boolean is(Map<String, Object> m, String k) { return Boolean.TRUE.equals(m.get(k)); }

    static List<Object> list(Map<String, Object> m, String k) {
        if (m.get(k) instanceof List<?> l) return cast(l);
        throw new Bad(k);
    }

    static List<String> ids(Map<String, Object> m, String k, int most) {
        List<Object> l = list(m, k);
        if (l.size() > most) throw new Bad(k + " too long");
        for (Object o : l) if (!(o instanceof String s) || !ID.matcher(s).matches()) throw new Bad(k + " has a wrong id");
        return cast(l);
    }

    static final Pattern ID = Pattern.compile("[0-9a-f]{32}");

    // ---------------------------------------------------------------- Exact parts (sections 4, 5.2, 8)

    static final HexFormat HEX = HexFormat.of();
    static final SecureRandom RANDOM = new SecureRandom();
    static final int ROUNDS = 600_000;
    static final String CODE_LETTERS = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

    static byte[] sha256(byte[]... parts) {
        MessageDigest d = sha();
        for (byte[] p : parts) d.update(p);
        return d.digest();
    }

    static MessageDigest sha() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (GeneralSecurityException e) {
            throw new IllegalStateException(e);
        }
    }

    static byte[] hmac(byte[] key, byte[]... parts) {
        try {
            Mac m = Mac.getInstance("HmacSHA256");
            m.init(new SecretKeySpec(key, "HmacSHA256"));
            for (byte[] p : parts) m.update(p);
            return m.doFinal();
        } catch (GeneralSecurityException e) {
            throw new IllegalStateException(e);
        }
    }

    static byte[] utf8(String s) { return s.getBytes(StandardCharsets.UTF_8); }

    static byte[] random(int n) {
        byte[] b = new byte[n];
        RANDOM.nextBytes(b);
        return b;
    }

    static byte[] concat(byte[] a, byte[] b) {
        byte[] r = Arrays.copyOf(a, a.length + b.length);
        System.arraycopy(b, 0, r, a.length, b.length);
        return r;
    }

    static String cleanCode(String typed) {
        StringBuilder b = new StringBuilder();
        for (char c : typed.toUpperCase(Locale.ROOT).toCharArray()) {
            if (c == ' ' || c == '-') continue;
            b.append(c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c);
        }
        String s = b.toString();
        return s.length() == 8 && s.chars().allMatch(c -> CODE_LETTERS.indexOf(c) >= 0) ? s : null;
    }

    /** {proofJoin, proofShow}. */
    static byte[][] proofs(String secret, byte[] fpShow, byte[] fpJoin, byte[] nonceShow, byte[] nonceJoin) {
        byte[] t = sha256(utf8("audioforge-pair-v1"), fpShow, fpJoin, nonceShow, nonceJoin);
        try {
            byte[] k = SecretKeyFactory.getInstance("PBKDF2WithHmacSHA256")
                    .generateSecret(new PBEKeySpec(secret.toCharArray(), concat(nonceShow, nonceJoin), ROUNDS, 256)).getEncoded();
            return new byte[][]{hmac(k, utf8("join"), t), hmac(k, utf8("show"), t)};
        } catch (GeneralSecurityException e) {
            throw new IllegalStateException(e);
        }
    }

    static byte[] frame(int type, byte[] payload) {
        return ByteBuffer.allocate(5 + payload.length).putInt(payload.length + 1).put((byte) type).put(payload).array();
    }

    static final Pattern BRACKETED = Pattern.compile("[(\\[{\uFF08\u3010\u300C\u300E]([^)\\]}\uFF09\u3011\u300D\u300F]*)[)\\]}\uFF09\u3011\u300D\u300F]");
    static final String BLANKS = " \t\r\n\u00a0\u3000";
    static final String GAP = "[ \\t\u00a0\u3000]";
    static final String LETTER = "A-Za-z0-9\u00c0-\u024f\u0300-\u036f";
    static final Pattern DASH_TAIL = Pattern.compile(GAP + "[-\u2013\u2014]" + GAP + "([\\s\\S]*)");
    static final Pattern ARTIST_SPLIT = Pattern.compile("[,;/&+\u3001]|(?<![" + LETTER + "])(?:"
            + Arrays.stream("feat ft featuring and with x vs".split(" "))
            .map(w -> w.chars().mapToObj(c -> "[" + (char) (c - 32) + (char) c + "]").collect(Collectors.joining()))
            .collect(Collectors.joining("|")) + ")(?![" + LETTER + "])");
    static final Set<String> VERSION = Set.of("live", "remix", "mix", "acoustic", "instrumental", "karaoke", "cover", "demo", "edit",
            "slowed", "sped", "reverb", "nightcore", "orchestral", "unplugged", "session", "reprise", "version");
    static final Set<String> SAME_SONG = Set.of("remaster", "remastered");
    static final Set<String> NOISE = Set.of("remaster", "remastered", "official", "video", "audio", "lyric", "lyrics", "mv", "feat",
            "ft", "featuring", "with");

    static String norm(String text) {
        String s = Normalizer.normalize(text, Normalizer.Form.NFKD);
        StringBuilder b = new StringBuilder();
        s.codePoints().filter(c -> c < 0x300 || c > 0x36F).forEach(b::appendCodePoint);
        s = b.toString().toLowerCase(Locale.ROOT).replace("&", " and ").replace("'", "").replace("\u2019", "").replace("`", "");
        StringBuilder r = new StringBuilder();
        s.codePoints().forEach(c -> {
            int t = Character.getType(c);
            boolean keep = Character.isLetter(c) || t == Character.DECIMAL_DIGIT_NUMBER || t == Character.NON_SPACING_MARK
                    || t == Character.COMBINING_SPACING_MARK;
            r.appendCodePoint(keep ? c : ' ');
        });
        return Arrays.stream(r.toString().split(" ")).filter(w -> !w.isEmpty()).collect(Collectors.joining(" ")).replace('\u03c2', '\u03c3');
    }

    static Set<String> words(String normed) {
        Set<String> w = new TreeSet<>(Arrays.asList(normed.split(" ")));
        w.remove("");
        return w;
    }

    static boolean meet(Set<String> a, Set<String> b) { return a.stream().anyMatch(b::contains); }

    record Title(String name, Set<String> versions, Set<String> words) {
        static Title of(String title) {
            List<String> extras = new ArrayList<>();
            Matcher m = BRACKETED.matcher(title);
            while (m.find()) extras.add(m.group(1));
            String base = BRACKETED.matcher(title).replaceAll(" ");
            Matcher tail = DASH_TAIL.matcher(base);
            if (tail.find()) {
                Set<String> w = TestPc.words(norm(tail.group(1)));
                if (meet(w, VERSION) || meet(w, SAME_SONG)) {
                    extras.add(tail.group(1));
                    base = base.substring(0, tail.start());
                }
            }
            if (norm(base).isEmpty()) {
                base = title;
                extras.clear();
            }
            Set<String> versions = new TreeSet<>(), others = new TreeSet<>();
            for (String e : extras) {
                Set<String> w = TestPc.words(norm(e));
                w.stream().filter(VERSION::contains).forEach(versions::add);
                if (!meet(w, NOISE)) others.addAll(w);
            }
            if (versions.size() > 1) versions.remove("version");
            others.remove("version");
            return new Title(norm(base), versions, others);
        }
    }

    static Set<String> artistNames(String artist) {
        Set<String> names = new TreeSet<>();
        for (String p : ARTIST_SPLIT.split(artist)) names.add(norm(p));
        names.remove("");
        if (names.isEmpty()) names.add(norm(artist));
        names.remove("");
        return names;
    }

    static String strip(String s) {
        int a = 0, b = s.length();
        while (a < b && BLANKS.indexOf(s.charAt(a)) >= 0) a++;
        while (b > a && BLANKS.indexOf(s.charAt(b - 1)) >= 0) b--;
        return s.substring(a, b);
    }

    static final class Song {
        String e = "", title = "", artist = "", album = "", ext = "";
        long durMs, size, mtime;
        long year, track;
        boolean loved, hidden, titleTag;
        String rel;
        Path path;
        private Title parts;
        private Set<String> names;

        Title parts() { return parts == null ? parts = Title.of(title) : parts; }

        Set<String> names() { return names == null ? names = artistNames(artist) : names; }

        static Song read(Map<String, Object> m) {
            Song s = new Song();
            s.e = str(m, "e", "");
            s.title = cut(str(m, "title", ""), 500);
            s.artist = cut(str(m, "artist", ""), 500);
            s.album = cut(str(m, "album", ""), 500);
            s.ext = str(m, "ext", "");
            s.durMs = Math.max(0, num(m, "durMs", 0));
            s.size = Math.max(0, num(m, "size", 0));
            s.year = num(m, "year", 0);
            s.track = num(m, "track", 0);
            s.loved = is(m, "loved");
            s.hidden = is(m, "hidden");
            return s;
        }

        Map<String, Object> json() {
            return obj("e", e, "title", cut(title, 500), "artist", cut(artist, 500), "album", cut(album, 500), "durMs", durMs, "size", size,
                    "ext", ext, "year", year, "track", track, "loved", loved, "hidden", hidden);
        }

        String label() { return artist.isEmpty() ? title : artist + " - " + title; }
    }

    static String cut(String s, int codePoints) {
        return s.codePointCount(0, s.length()) <= codePoints ? s : s.substring(0, s.offsetByCodePoints(0, codePoints));
    }

    static long apart(Song a, Song b) { return a.durMs != 0 && b.durMs != 0 ? Math.abs(a.durMs - b.durMs) : -1; }

    static String compare(Song a, Song b) {
        long apart = apart(a, b);
        if (a.size != 0 && a.size == b.size && apart <= 1000) return "same";
        Title x = a.parts(), y = b.parts();
        if (!x.name.equals(y.name) || !x.versions.equals(y.versions)) return "different";
        if (x.name.isEmpty() && !strip(a.title).equals(strip(b.title))) return "different";
        boolean known = !a.names().isEmpty() && !b.names().isEmpty();
        if (known && !meet(a.names(), b.names())) return "different";
        if (apart < 0) return "check";
        if (apart > 10000) return "different";
        if (apart > (known ? 3000 : 1000)) return "check";
        if (!y.words.containsAll(x.words) && !x.words.containsAll(y.words)) return "check";
        return "same";
    }

    /** What section 8 says about two libraries. Ids of both sides go through separate maps. */
    static final class Match {
        final List<String[]> pairs = new ArrayList<>();
        final Map<String, String> pcSame = new HashMap<>(), phoneSame = new HashMap<>();
        final Set<String> pcCheck = new HashSet<>(), phoneCheck = new HashSet<>();

        record Pair(Song pc, Song phone, String result, long apart) {}

        Match(List<Song> pc, List<Song> phone, List<List<String>> stored) {
            Map<String, Song> pcById = new HashMap<>(), phoneById = new HashMap<>();
            pc.forEach(s -> pcById.put(s.e, s));
            phone.forEach(s -> phoneById.put(s.e, s));
            Map<Long, List<Song>> bySize = new HashMap<>();
            Map<String, List<Song>> byName = new HashMap<>();
            for (Song q : phone) {
                if (q.size != 0) bySize.computeIfAbsent(q.size, k -> new ArrayList<>()).add(q);
                byName.computeIfAbsent(q.parts().name, k -> new ArrayList<>()).add(q);
            }
            List<Pair> found = new ArrayList<>();
            for (Song p : pc) {
                Set<Song> near = new LinkedHashSet<>(byName.getOrDefault(p.parts().name, List.of()));
                if (p.size != 0) near.addAll(bySize.getOrDefault(p.size, List.of()));
                for (Song q : near) {
                    String r = compare(p, q);
                    if (!r.equals("different")) found.add(new Pair(p, q, r, apart(p, q) < 0 ? Long.MAX_VALUE : apart(p, q)));
                }
            }
            found.sort(Comparator.<Pair, Boolean>comparing(x -> !x.result.equals("same")).thenComparing(Pair::apart)
                    .thenComparing(x -> x.pc.e).thenComparing(x -> x.phone.e));
            List<Pair> all = new ArrayList<>();
            for (List<String> s : stored) {
                Song p = pcById.get(s.get(0)), q = phoneById.get(s.get(1));
                if (p != null && q != null) all.add(new Pair(p, q, "same", 0));
            }
            all.addAll(found);
            Set<String> usedPc = new HashSet<>(), usedPhone = new HashSet<>();
            Map<String, Song> onePc = new HashMap<>(), onePhone = new HashMap<>();
            for (Pair x : all) {
                if (usedPc.contains(x.pc.e) || usedPhone.contains(x.phone.e)) continue;
                usedPc.add(x.pc.e);
                usedPhone.add(x.phone.e);
                pairs.add(new String[]{x.pc.e, x.phone.e, x.result});
                if (x.result.equals("same")) {
                    onePc.put(x.pc.e, x.phone);
                    onePhone.put(x.phone.e, x.pc);
                }
            }
            // A hidden song is never played, so a visible second copy goes before a hidden partner.
            for (Pair x : all) {
                if (!x.result.equals("same")) {
                    if (!pcSame.containsKey(x.pc.e)) pcCheck.add(x.pc.e);
                    if (!phoneSame.containsKey(x.phone.e)) phoneCheck.add(x.phone.e);
                    continue;
                }
                choose(pcSame, onePc, x.pc.e, x.phone, phoneById);
                choose(phoneSame, onePhone, x.phone.e, x.pc, pcById);
            }
        }

        static void choose(Map<String, String> same, Map<String, Song> one, String id, Song other, Map<String, Song> others) {
            Song o = one.get(id);
            if (o != null && !o.hidden) {
                same.put(id, o.e);
                return;
            }
            String now = same.get(id);
            if (now == null || others.get(now).hidden && !other.hidden) same.put(id, other.e);
        }
    }

    static int vectors(Path file) throws IOException {
        Map<String, Object> v = Json.object(Files.readString(file));
        int[] n = {0, 0};
        java.util.function.BiConsumer<String, Boolean> check = (what, ok) -> {
            n[0]++;
            if (!ok) {
                n[1]++;
                System.out.println("WRONG " + what);
            }
        };
        for (Map<String, Object> c : TestPc.<List<Map<String, Object>>>cast(v.get("codes")))
            check.accept("code " + c, Objects.equals(cleanCode(str(c, "typed")), c.get("code")));
        Map<String, Object> pairing = cast(v.get("pairing"));
        check.accept("iterations", num(pairing, "iterations") == ROUNDS);
        for (Map<String, Object> c : TestPc.<List<Map<String, Object>>>cast(pairing.get("cases"))) {
            byte[][] p = proofs(str(c, "secret"), HEX.parseHex(str(c, "certShow")), HEX.parseHex(str(c, "certJoin")),
                    HEX.parseHex(str(c, "nonceShow")), HEX.parseHex(str(c, "nonceJoin")));
            check.accept("proofJoin " + c, HEX.formatHex(p[0]).equals(c.get("proofJoin")));
            check.accept("proofShow " + c, HEX.formatHex(p[1]).equals(c.get("proofShow")));
        }
        for (Map<String, Object> c : TestPc.<List<Map<String, Object>>>cast(v.get("frames"))) {
            byte[] p = c.containsKey("payloadUtf8") ? utf8(str(c, "payloadUtf8")) : HEX.parseHex(str(c, "payloadHex"));
            check.accept("frame " + c, HEX.formatHex(frame((int) num(c, "type"), p)).equals(c.get("hex")));
        }
        for (Map<String, Object> c : TestPc.<List<Map<String, Object>>>cast(v.get("norm")))
            check.accept("norm " + c, norm(str(c, "text")).equals(c.get("norm")));
        for (Map<String, Object> c : TestPc.<List<Map<String, Object>>>cast(v.get("artists")))
            check.accept("artist " + c, artistNames(str(c, "artist")).equals(new HashSet<>(list(c, "names"))));
        for (Map<String, Object> c : TestPc.<List<Map<String, Object>>>cast(v.get("titles"))) {
            Title t = Title.of(str(c, "title"));
            check.accept("title " + c, t.name.equals(c.get("name")) && t.versions.equals(new HashSet<>(list(c, "versions")))
                    && t.words.equals(new HashSet<>(list(c, "words"))));
        }
        Map<String, Object> part = cast(v.get("partners"));
        List<List<Song>> libs = new ArrayList<>();
        for (String k : new String[]{"pc", "phone"})
            libs.add(TestPc.<List<Map<String, Object>>>cast(part.get(k)).stream().map(Song::read).toList());
        List<List<String>> got = new Match(libs.get(0), libs.get(1), List.of()).pairs.stream().map(Arrays::asList).toList();
        check.accept("partners " + got, got.equals(part.get("pairs")));
        for (Map<String, Object> c : TestPc.<List<Map<String, Object>>>cast(v.get("songs"))) {
            Song a = Song.read(cast(c.get("a"))), b = Song.read(cast(c.get("b")));
            check.accept("song " + c, compare(a, b).equals(c.get("result")) && compare(b, a).equals(c.get("result")));
        }
        System.out.println("vectors: " + n[0] + " checked, " + n[1] + " wrong");
        return n[1];
    }

    // ---------------------------------------------------------------- Tags

    static final class Tags {
        String title = "", artist = "", album = "";
        long year, track, disc, durMs;
        byte[] cover;

        static Tags read(Path p, String ext, boolean wantCover) {
            Tags t = new Tags();
            try (RandomAccessFile f = new RandomAccessFile(p.toFile(), "r")) {
                if (ext.equals("mp3")) t.mp3(f, wantCover);
                else if (ext.equals("m4a")) t.atoms(f, 0, f.length(), "", wantCover, 0);
            } catch (IOException | RuntimeException e) {
                // A file with a broken tag is still a song, with its file name as title.
            }
            return t;
        }

        static long leading(String s) {
            Matcher m = Pattern.compile("\\d{1,9}").matcher(s);
            return m.lookingAt() ? Long.parseLong(m.group()) : 0;
        }

        static int synchsafe(byte[] b, int i) { return (b[i] & 127) << 21 | (b[i + 1] & 127) << 14 | (b[i + 2] & 127) << 7 | b[i + 3] & 127; }

        static byte[] deunsync(byte[] b) {
            ByteArrayOutputStream o = new ByteArrayOutputStream(b.length);
            for (int i = 0; i < b.length; i++) {
                o.write(b[i]);
                if (b[i] == (byte) 0xff && i + 1 < b.length && b[i + 1] == 0) i++;
            }
            return o.toByteArray();
        }

        static String text(byte[] b, int from, int to, int enc) {
            java.nio.charset.Charset c = enc == 0 ? StandardCharsets.ISO_8859_1 : enc == 1 ? StandardCharsets.UTF_16
                    : enc == 2 ? StandardCharsets.UTF_16BE : StandardCharsets.UTF_8;
            if (enc == 1 && to - from >= 2 && b[from] == (byte) 0xff && b[from + 1] == (byte) 0xfe) {
                from += 2;
                c = StandardCharsets.UTF_16LE;
            }
            String s = new String(b, from, Math.max(0, to - from), c);
            return Arrays.stream(s.split("\0")).filter(x -> !x.isEmpty() && !x.equals("\ufeff")).map(x -> x.replace("\ufeff", ""))
                    .collect(Collectors.joining(", ")).strip();
        }

        void mp3(RandomAccessFile f, boolean wantCover) throws IOException {
            byte[] h = new byte[10];
            long audio = 0;
            if (f.length() > 10) f.readFully(h);
            if (h[0] == 'I' && h[1] == 'D' && h[2] == '3') {
                int size = synchsafe(h, 6);
                audio = 10L + size + ((h[5] & 0x10) != 0 ? 10 : 0);
                byte[] b = new byte[(int) Math.min(size, Math.min(32 << 20, f.length() - 10))];
                f.readFully(b);
                if (h[3] == 3 && (h[5] & 0x80) != 0) b = deunsync(b);
                int i = 0;
                if ((h[5] & 0x40) != 0) i = h[3] == 4 ? synchsafe(b, 0) : 4 + ByteBuffer.wrap(b).getInt(0);
                while ((h[3] == 3 || h[3] == 4) && i + 10 <= b.length && b[i] != 0) {
                    String id = new String(b, i, 4, StandardCharsets.ISO_8859_1);
                    int n = h[3] == 4 ? synchsafe(b, i + 4) : ByteBuffer.wrap(b).getInt(i + 4);
                    int from = i + 10, to = from + n;
                    if (n <= 0 || to > b.length || to < from) break;
                    frame(id, h[3] == 4 && (b[i + 9] & 2) != 0 ? deunsync(Arrays.copyOfRange(b, from, to)) : Arrays.copyOfRange(b, from, to), wantCover);
                    i = to;
                }
            }
            mp3Length(f, audio);
        }

        void frame(String id, byte[] b, boolean wantCover) {
            String s = id.startsWith("T") && !id.equals("TXXX") ? text(b, 1, b.length, b[0]) : "";
            switch (id) {
                case "TIT2" -> title = s;
                case "TPE1" -> artist = s;
                case "TALB" -> album = s;
                case "TYER", "TDRC" -> year = leading(s);
                case "TRCK" -> track = leading(s);
                case "TPOS" -> disc = leading(s);
                case "APIC" -> {
                    if (!wantCover || cover != null) return;
                    int i = 1;
                    while (b[i] != 0) i++;
                    i += 2;
                    if (b[0] == 1 || b[0] == 2) {
                        while (b[i] != 0 || b[i + 1] != 0) i += 2;
                        i += 2;
                    } else {
                        while (b[i] != 0) i++;
                        i++;
                    }
                    cover = Arrays.copyOfRange(b, i, b.length);
                }
                default -> { }
            }
        }

        static final int[][] KBPS = {{0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
                {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}};

        /** From the Xing/Info frame count, or from the bit rate of the first frame. */
        void mp3Length(RandomAccessFile f, long at) throws IOException {
            if (at >= f.length()) return;
            f.seek(at);
            byte[] b = new byte[(int) Math.min(8192, f.length() - at)];
            f.readFully(b);
            for (int i = 0; i + 200 < b.length; i++) {
                if (b[i] != (byte) 0xff || (b[i + 1] & 0xe6) != 0xe2) continue;
                int ver = b[i + 1] >> 3 & 3, rate = b[i + 2] >> 4 & 15, hz = b[i + 2] >> 2 & 3;
                if (ver == 1 || rate == 0 || rate == 15 || hz == 3) continue;
                int kbps = KBPS[ver == 3 ? 0 : 1][rate];
                int sample = new int[]{44100, 48000, 32000}[hz] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
                boolean mono = (b[i + 3] >> 6 & 3) == 3;
                int x = i + 4 + (ver == 3 ? mono ? 17 : 32 : mono ? 9 : 17);
                String mark = new String(b, x, 4, StandardCharsets.ISO_8859_1);
                if ((mark.equals("Xing") || mark.equals("Info")) && (b[x + 7] & 1) != 0) {
                    long frames = ByteBuffer.wrap(b).getInt(x + 8) & 0xffffffffL;
                    durMs = frames * (ver == 3 ? 1152 : 576) * 1000 / sample;
                } else durMs = (f.length() - at - i) * 8 / kbps;
                return;
            }
        }

        void atoms(RandomAccessFile f, long from, long to, String in, boolean wantCover, int depth) throws IOException {
            while (from + 8 <= to && depth < 8) {
                f.seek(from);
                long n = f.readInt() & 0xffffffffL;
                byte[] t = new byte[4];
                f.readFully(t);
                String type = new String(t, StandardCharsets.ISO_8859_1);
                long head = 8;
                if (n == 1) {
                    n = f.readLong();
                    head = 16;
                } else if (n == 0) n = to - from;
                if (n < head || from + n > to) return;
                long a = from + head, z = from + n;
                switch (type) {
                    case "moov", "udta", "ilst" -> atoms(f, a, z, type, wantCover, depth + 1);
                    case "meta" -> atoms(f, a + 4, z, type, wantCover, depth + 1);
                    case "mvhd" -> {
                        f.seek(a);
                        int v = f.readInt() >>> 24;
                        f.skipBytes(v == 1 ? 16 : 8);
                        long scale = f.readInt() & 0xffffffffL, d = v == 1 ? f.readLong() : f.readInt() & 0xffffffffL;
                        if (scale > 0) durMs = d * 1000 / scale;
                    }
                    default -> {
                        if (!in.equals("ilst")) break;
                        long size = z - a - 16;
                        if (size < 0 || size > 32 << 20 || type.equals("covr") && !wantCover) break;
                        f.seek(a + 16);
                        byte[] b = new byte[(int) size];
                        f.readFully(b);
                        String s = new String(b, StandardCharsets.UTF_8);
                        switch (type) {
                            case "\u00a9nam" -> title = s.strip();
                            case "\u00a9ART" -> artist = s.strip();
                            case "\u00a9alb" -> album = s.strip();
                            case "\u00a9day" -> year = leading(s);
                            case "trkn" -> track = b.length >= 4 ? (b[2] & 255) << 8 | b[3] & 255 : 0;
                            case "disk" -> disc = b.length >= 4 ? (b[2] & 255) << 8 | b[3] & 255 : 0;
                            case "covr" -> cover = b;
                            default -> { }
                        }
                    }
                }
                from += n;
            }
        }
    }

    // ---------------------------------------------------------------- Options, events, start

    static final List<String> ALL_EXTS = List.of("mp3", "m4a", "aac", "flac", "ogg", "opus", "wav");
    static final long RESERVE = 524_288_000L, BIGGEST = 2L << 30;
    static final int UDP = 45832, JSON_MAX = 1 << 20, DATA_MAX = 256 << 10;
    static final String BAD_NAME = "<b>PC</b><img src=x onerror=alert(1)>";

    final Path data;
    final Map<String, String> opt;
    final String kind;
    final boolean pc, loopback;
    final Set<String> bad = ConcurrentHashMap.newKeySet();
    final List<String> exts;
    final Path music;
    final InetAddress bind;
    String name;
    int port;
    volatile long throttle;
    long pretendFree = -1;
    /** Milliseconds that each JSON frame waits before it is sent, like a slow Wi-Fi. */
    volatile long delay;
    boolean allow = true;
    final Set<PrintWriter> watchers = ConcurrentHashMap.newKeySet();
    static final DateTimeFormatter CLOCK = DateTimeFormatter.ofPattern("HH:mm:ss.SSS");

    static long now() { return System.nanoTime() / 1_000_000; }

    static String clean(String s, int most) {
        return cut(s.codePoints().filter(c -> !Character.isISOControl(c)).collect(StringBuilder::new, StringBuilder::appendCodePoint, StringBuilder::append).toString(), most);
    }

    void event(String what, Object... kv) {
        StringBuilder b = new StringBuilder(LocalTime.now().format(CLOCK)).append(' ').append(what);
        for (int i = 0; i < kv.length; i += 2) {
            Object v = kv[i + 1];
            if (v == null) continue;
            b.append(' ').append(kv[i]).append('=');
            if (v instanceof String s && !s.matches("[\\w.:/,+*-]+")) Json.write(s, b);
            else b.append(v);
        }
        String line = b.toString();
        synchronized (watchers) {
            System.out.println(line);
            for (PrintWriter w : watchers) {
                w.println(line);
                if (w.checkError()) watchers.remove(w);
            }
        }
    }

    public static void main(String[] args) throws Exception {
        System.setProperty("java.net.preferIPv4Stack", "true");
        // One listener serves pairing and normal connections, so resumption is off for both.
        System.setProperty("jdk.tls.server.enableSessionTicketExtension", "false");
        System.setProperty("jdk.tls.client.enableSessionTicketExtension", "false");
        System.setProperty("jdk.tls.server.newSessionTicketCount", "0");
        System.setOut(new PrintStream(new FileOutputStream(FileDescriptor.out), true, StandardCharsets.UTF_8));
        Map<String, String> o = new HashMap<>();
        for (int i = 0; i < args.length; i++) {
            if (!args[i].startsWith("--")) throw new IllegalArgumentException("not an option: " + args[i]);
            String k = args[i].substring(2);
            if (k.equals("allow-loopback") || k.equals("deny") || k.equals("no-udp")) o.put(k, "yes");
            else o.merge(k, args[++i], (a, b) -> a + "," + b);
        }
        if (o.containsKey("vectors")) System.exit(vectors(Path.of(o.get("vectors"))) == 0 ? 0 : 1);
        new TestPc(o).run();
    }

    TestPc(Map<String, String> o) throws Exception {
        opt = o;
        kind = o.getOrDefault("kind", "pc");
        if (!kind.equals("pc") && !kind.equals("phone")) throw new IllegalArgumentException("--kind pc|phone");
        pc = kind.equals("pc");
        data = Path.of(o.getOrDefault("data", "testpc-data")).toAbsolutePath();
        Files.createDirectories(data.resolve("parts"));
        music = o.containsKey("music") ? Path.of(o.get("music")).toAbsolutePath() : data.resolve("music");
        Files.createDirectories(music);
        loopback = o.containsKey("allow-loopback");
        name = clean(o.getOrDefault("name", pc ? "TEST-PC" : "Test phone"), 40);
        port = Integer.parseInt(o.getOrDefault("port", "45833"));
        bind = InetAddress.getByName(o.getOrDefault("bind", "0.0.0.0"));
        exts = List.of(o.getOrDefault("exts", "mp3,m4a").split(","));
        throttle = Long.parseLong(o.getOrDefault("throttle", "0"));
        if (o.containsKey("free")) pretendFree = Long.parseLong(o.get("free"));
        if (o.containsKey("bad")) bad.addAll(List.of(o.get("bad").split(",")));
        allow = !o.containsKey("deny");
    }

    // ---------------------------------------------------------------- Certificate and disk

    SSLContext tls, tlsWrong;
    byte[] myFp, deviceSecret;

    KeyStore keyStore(String file) throws Exception {
        Path p = data.resolve(file);
        char[] pass = "audioforge-test".toCharArray();
        if (!Files.exists(p)) {
            Process k = new ProcessBuilder(Path.of(System.getProperty("java.home"), "bin", "keytool").toString(), "-genkeypair", "-alias", "af",
                    "-keyalg", "EC", "-groupname", "secp256r1", "-sigalg", "SHA256withECDSA", "-validity", "9131", "-dname", "CN=AudioForge",
                    "-storetype", "PKCS12", "-keystore", p.toString(), "-storepass", new String(pass)).redirectErrorStream(true).start();
            String said = new String(k.getInputStream().readAllBytes());
            if (k.waitFor() != 0) throw new IOException("keytool: " + said);
        }
        KeyStore s = KeyStore.getInstance("PKCS12");
        try (InputStream in = Files.newInputStream(p)) {
            s.load(in, pass);
        }
        return s;
    }

    /** Accepts any certificate: the one real check is on the finished session. */
    static SSLContext context(KeyStore s) throws Exception {
        PrivateKey key = (PrivateKey) s.getKey("af", "audioforge-test".toCharArray());
        X509Certificate[] chain = {(X509Certificate) s.getCertificate("af")};
        X509ExtendedKeyManager keys = new X509ExtendedKeyManager() {
            public String[] getClientAliases(String t, Principal[] i) { return new String[]{"af"}; }
            public String chooseClientAlias(String[] t, Principal[] i, Socket s) { return "af"; }
            public String[] getServerAliases(String t, Principal[] i) { return new String[]{"af"}; }
            public String chooseServerAlias(String t, Principal[] i, Socket s) { return t.startsWith("EC") ? "af" : null; }
            public String chooseEngineClientAlias(String[] t, Principal[] i, SSLEngine e) { return "af"; }
            public String chooseEngineServerAlias(String t, Principal[] i, SSLEngine e) { return t.startsWith("EC") ? "af" : null; }
            public X509Certificate[] getCertificateChain(String a) { return chain; }
            public PrivateKey getPrivateKey(String a) { return key; }
        };
        X509ExtendedTrustManager trust = new X509ExtendedTrustManager() {
            public void checkClientTrusted(X509Certificate[] c, String t) { }
            public void checkServerTrusted(X509Certificate[] c, String t) { }
            public void checkClientTrusted(X509Certificate[] c, String t, Socket s) { }
            public void checkServerTrusted(X509Certificate[] c, String t, Socket s) { }
            public void checkClientTrusted(X509Certificate[] c, String t, SSLEngine e) { }
            public void checkServerTrusted(X509Certificate[] c, String t, SSLEngine e) { }
            public X509Certificate[] getAcceptedIssuers() { return new X509Certificate[0]; }
        };
        SSLContext c = SSLContext.getInstance("TLS");
        c.init(new KeyManager[]{keys}, new TrustManager[]{trust}, RANDOM);
        return c;
    }

    static byte[] seen(SSLSocket s) throws IOException {
        try {
            return sha256(s.getSession().getPeerCertificates()[0].getEncoded());
        } catch (SSLPeerUnverifiedException | java.security.cert.CertificateEncodingException e) {
            throw new IOException("no certificate");
        }
    }

    Object load(String file, Object def) {
        try {
            return Json.parse(Files.readString(data.resolve(file)));
        } catch (NoSuchFileException e) {
            return def;
        } catch (Exception e) {
            event("bad-file", "file", file, "why", String.valueOf(e.getMessage()));
            return def;
        }
    }

    void save(String file, Object v) {
        try {
            Path t = data.resolve(file + ".tmp");
            try (FileOutputStream o = new FileOutputStream(t.toFile())) {
                o.write(utf8(Json.write(v)));
                o.getFD().sync();
            }
            Files.move(t, data.resolve(file), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
        } catch (IOException e) {
            event("save-failed", "file", file, "why", e.toString());
        }
    }

    // ---------------------------------------------------------------- Paired device

    static final class Paired {
        String fp, name, kind, last;
        List<String> addresses = new ArrayList<>();
        int port;

        Map<String, Object> json() { return obj("fp", fp, "name", name, "kind", kind, "port", port, "addresses", addresses, "last", last); }
    }

    Paired paired;
    Map<String, List<List<String>>> storedPairs;
    Map<String, List<String>> skipped;

    void loadState() {
        Map<String, Object> m = cast(load("paired.json", null));
        if (m != null) {
            paired = new Paired();
            paired.fp = str(m, "fp");
            paired.name = str(m, "name");
            paired.kind = str(m, "kind");
            paired.port = (int) num(m, "port", 45833);
            paired.last = str(m, "last", null);
            paired.addresses = cast(list(m, "addresses"));
        }
        storedPairs = cast(load("pairs.json", new LinkedHashMap<>()));
        skipped = cast(load("skipped.json", new LinkedHashMap<>()));
    }

    synchronized void remember(byte[] fp, String name, String kind, String last, List<String> addresses, int port) {
        String hex = HEX.formatHex(fp);
        if (paired != null && !paired.fp.equals(hex)) {
            event("replaced", "name", paired.name, "key", paired.fp.substring(0, 8));
            sayBye();
        }
        Paired p = new Paired();
        p.fp = hex;
        p.name = clean(name, 40);
        p.kind = kind;
        p.last = last;
        p.addresses = new ArrayList<>(addresses);
        p.port = port;
        paired = p;
        save("paired.json", p.json());
        matchCache = null;
        event("paired", "name", p.name, "kind", kind, "key", hex.substring(0, 8), "fingerprint", hex);
    }

    void unpair() {
        paired = null;
        remote = null;
        matchCache = null;
        try {
            Files.deleteIfExists(data.resolve("paired.json"));
        } catch (IOException e) {
            event("save-failed", "file", "paired.json", "why", e.toString());
        }
    }

    void sayBye() {
        for (Conn c : new Conn[]{control, transfer})
            if (c != null) {
                if (c == control) c.send(obj("t", "bye", "why", "not_paired"));
                c.finish();
            }
        if (sync != null) endSync("forgotten");
        control = transfer = null;
    }

    // ---------------------------------------------------------------- Addresses

    boolean okAddress(InetAddress a) {
        if (!(a instanceof Inet4Address)) return false;
        byte[] b = a.getAddress();
        int x = b[0] & 255, y = b[1] & 255;
        return x == 10 || x == 172 && y >= 16 && y < 32 || x == 192 && y == 168 || x == 169 && y == 254 || loopback && x == 127;
    }

    /** Only number addresses: a name would go to a name server. */
    InetAddress address(String s) {
        if (s == null || !s.matches("\\d{1,3}(\\.\\d{1,3}){3}")) return null;
        for (String p : s.split("\\.")) if (Integer.parseInt(p) > 255) return null;
        try {
            InetAddress a = InetAddress.getByName(s);
            return okAddress(a) ? a : null;
        } catch (UnknownHostException e) {
            return null;
        }
    }

    record Net(InetAddress address, InetAddress broadcast) {}

    List<Net> interfaces() throws SocketException {
        List<Net> l = new ArrayList<>();
        // Only 127.0.0.1 is listed as an address of the loopback interface, but all of 127/8 works.
        if (bind.isLoopbackAddress()) return List.of(new Net(bind, null));
        for (NetworkInterface n : Collections.list(NetworkInterface.getNetworkInterfaces())) {
            if (!n.isUp()) continue;
            for (InterfaceAddress a : n.getInterfaceAddresses())
                if (okAddress(a.getAddress()) && (bind.isAnyLocalAddress() || bind.equals(a.getAddress()))) l.add(new Net(a.getAddress(), a.getBroadcast()));
        }
        return l;
    }

    Set<String> withGateway() {
        Set<String> s = new HashSet<>();
        try {
            Process p = new ProcessBuilder("route", "print", "-4", "0.0.0.0").redirectErrorStream(true).start();
            for (String line : new String(p.getInputStream().readAllBytes()).split("\\R")) {
                String[] w = line.trim().split("\\s+");
                if (w.length >= 5 && w[0].equals("0.0.0.0") && w[1].equals("0.0.0.0")) s.add(w[3]);
            }
        } catch (IOException e) {
            event("no-route-list", "why", e.toString());
        }
        return s;
    }

    List<String> myAddresses() {
        if (opt.containsKey("advertise")) return List.of(opt.get("advertise").split(","));
        if (!bind.isAnyLocalAddress()) return List.of(bind.getHostAddress());
        try {
            Set<String> gate = withGateway();
            return interfaces().stream().map(a -> a.address.getHostAddress()).filter(a -> !a.startsWith("127."))
                    .sorted(Comparator.comparing(a -> !gate.contains(a))).limit(4).toList();
        } catch (SocketException e) {
            return List.of();
        }
    }

    // ---------------------------------------------------------------- Finding (section 3)

    static final String ASK = "{\"af\":\"find\",\"v\":1}";

    record Answer(InetAddress from, int port, String kind, String name, String key, boolean pairing) {}

    void answerAsks() {
        try (DatagramSocket s = new DatagramSocket(null)) {
            s.setReuseAddress(true);
            s.bind(new InetSocketAddress(bind, UDP));
            Deque<Long> sent = new ArrayDeque<>();
            byte[] b = new byte[513];
            while (true) {
                DatagramPacket p = new DatagramPacket(b, b.length);
                s.receive(p);
                if (p.getLength() > 512 || !okAddress(p.getAddress())) continue;
                String text = new String(p.getData(), 0, p.getLength(), StandardCharsets.UTF_8);
                if (!text.equals(ASK)) {
                    boolean close;
                    try {
                        close = Json.object(text).equals(obj("af", "find", "v", 1L));
                    } catch (RuntimeException e) {
                        close = false;
                    }
                    event("ask-not-exact", "from", p.getAddress().getHostAddress(), "text", clean(text, 100), "answered", close);
                    if (!close) continue;
                }
                byte[] answer;
                synchronized (this) {
                    if (!pc && code == null || listener == null) continue;
                    long t = now();
                    while (!sent.isEmpty() && t - sent.peek() >= 1000) sent.poll();
                    if (sent.size() >= 5) continue;
                    sent.add(t);
                    answer = utf8(Json.write(obj("af", "here", "v", 1, "kind", kind, "name", myName(), "port", listener.getLocalPort(),
                            "key", HEX.formatHex(myFp).substring(0, 8), "pairing", code != null)));
                }
                s.send(new DatagramPacket(answer, answer.length, p.getSocketAddress()));
                event("asked", "from", p.getAddress().getHostAddress());
            }
        } catch (IOException e) {
            event("no-udp", "why", e.toString());
        }
    }

    /** Asks at 0, 1 and 3 seconds. Stops early when enough says so. */
    List<Answer> find(java.util.function.Predicate<Collection<Answer>> enough) throws IOException {
        Map<InetAddress, Answer> got = new LinkedHashMap<>();
        List<Thread> readers = new ArrayList<>();
        List<DatagramSocket> sockets = new ArrayList<>();
        Map<DatagramSocket, List<InetAddress>> to = new HashMap<>();
        try {
            for (Net a : interfaces()) {
                DatagramSocket s = new DatagramSocket(new InetSocketAddress(a.address, 0));
                s.setBroadcast(true);
                sockets.add(s);
                List<InetAddress> l = new ArrayList<>();
                if (a.address.isLoopbackAddress())
                    for (String x : new String[]{"127.0.0.1", "127.0.0.2"}) l.add(InetAddress.getByName(x));
                else {
                    l.add(InetAddress.getByName("255.255.255.255"));
                    if (a.broadcast != null) l.add(a.broadcast);
                }
                to.put(s, l);
                readers.add(Thread.startVirtualThread(() -> {
                    byte[] b = new byte[513];
                    while (true) {
                        DatagramPacket p = new DatagramPacket(b, b.length);
                        try {
                            s.receive(p);
                        } catch (IOException e) {
                            return;
                        }
                        if (p.getLength() > 512 || !okAddress(p.getAddress())) continue;
                        try {
                            Map<String, Object> m = Json.object(new String(b, 0, p.getLength(), StandardCharsets.UTF_8));
                            if (!"here".equals(m.get("af")) || num(m, "v") != 1) continue;
                            long port = num(m, "port");
                            String key = str(m, "key");
                            if (port < 1 || port > 65535 || !key.matches("[0-9a-f]{8}")) continue;
                            synchronized (got) {
                                if (got.size() < 16)
                                    got.putIfAbsent(p.getAddress(), new Answer(p.getAddress(), (int) port, str(m, "kind"),
                                            clean(str(m, "name"), 40), key, is(m, "pairing")));
                            }
                        } catch (RuntimeException e) {
                            event("bad-answer", "from", p.getAddress().getHostAddress());
                        }
                    }
                }));
            }
            long start = now();
            int asks = 0;
            while (now() - start < 5000) {
                if (asks < 3 && now() - start >= new long[]{0, 1000, 3000}[asks]) {
                    asks++;
                    byte[] ask = utf8(ASK);
                    for (DatagramSocket s : sockets)
                        for (InetAddress a : to.get(s))
                            try {
                                s.send(new DatagramPacket(ask, ask.length, a, UDP));
                            } catch (IOException e) {
                                // This interface cannot broadcast; the others are still asked.
                            }
                }
                Thread.sleep(50);
                synchronized (got) {
                    if (enough.test(got.values())) break;
                }
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        } finally {
            sockets.forEach(DatagramSocket::close);
        }
        synchronized (got) {
            return new ArrayList<>(got.values());
        }
    }

    // ---------------------------------------------------------------- Connections (section 5)

    ServerSocket listener;
    Conn control, transfer;
    final Set<Conn> conns = new LinkedHashSet<>();
    long refuseUntil;

    String myName() { return bad.contains("html") ? BAD_NAME : name; }

    static ServerSocket listen(InetAddress bind, int port) throws IOException {
        try {
            return new ServerSocket(port, 50, bind);
        } catch (BindException e) {
            return new ServerSocket(0, 50, bind);
        }
    }

    void startListening() throws IOException {
        ServerSocket l = listen(bind, port);
        synchronized (this) {
            listener = l;
        }
        event("listening", "address", bind.getHostAddress(), "port", l.getLocalPort());
        Thread.startVirtualThread(() -> {
            while (true) {
                Socket s;
                try {
                    s = l.accept();
                } catch (IOException e) {
                    return;
                }
                accept(s);
            }
        });
    }

    void accept(Socket s) {
        InetAddress from = s.getInetAddress();
        synchronized (this) {
            long all = conns.stream().filter(c -> !c.known).count();
            long same = conns.stream().filter(c -> !c.known && c.raw.getInetAddress().equals(from)).count();
            if (!okAddress(from) || now() < refuseUntil || same >= 3 || all >= 12) {
                event("refused", "from", from.getHostAddress(), "waiting", all);
                cutSocket(s);
                return;
            }
        }
        try {
            s.setTcpNoDelay(true);
            SSLSocket t = (SSLSocket) (bad.contains("cert") ? tlsWrong : tls).getSocketFactory().createSocket(s, null, true);
            t.setUseClientMode(false);
            t.setNeedClientAuth(true);
            new Conn(s, t, true, null).start();
        } catch (IOException e) {
            cutSocket(s);
        }
    }

    static void cutSocket(Socket s) {
        try {
            s.setSoLinger(true, 0);
        } catch (IOException e) {
            // Already closed.
        }
        try {
            s.close();
        } catch (IOException e) {
            // Already closed.
        }
    }

    record Waiting(Consumer<Map<String, Object>> then, long until, String what) {}

    record Out(byte[] frame, long due) {}

    final class Conn implements Runnable {
        final Socket raw;
        final SSLSocket ssl;
        final boolean server;
        final long born = now();
        String channel, fp;
        /** The certificate is the remembered one (server side: and the first message showed that this is no pairing). */
        boolean known, helloSent, helloGot, closed;
        volatile boolean finishing;
        volatile long lastSent = now(), lastGot = now();
        long finishBy;
        Pairing pairing;
        long nextId = 1, seqOut, seqIn = -1;
        final Map<Long, Waiting> waiting = new HashMap<>();
        final LinkedBlockingQueue<Out> queue = new LinkedBlockingQueue<>();
        final Semaphore room = new Semaphore(2 << 20);
        Sending sending;
        long lastFile = now();
        int nextTransfer = 1;

        Conn(Socket raw, SSLSocket ssl, boolean server, String channel) {
            this.raw = raw;
            this.ssl = ssl;
            this.server = server;
            this.channel = channel;
        }

        void start() {
            synchronized (TestPc.this) {
                conns.add(this);
            }
            Thread.startVirtualThread(this);
        }

        void send(Map<String, Object> m) {
            if (!closed && !finishing) queue.add(new Out(frame(1, utf8(Json.write(m))), now() + delay));
        }

        void request(Map<String, Object> m, Consumer<Map<String, Object>> then) {
            if (closed || finishing) {
                then.accept(null);
                return;
            }
            long id = nextId++;
            Map<String, Object> q = new LinkedHashMap<>();
            q.put("t", m.get("t"));
            q.put("id", id);
            q.putAll(m);
            waiting.put(id, new Waiting(then, now() + 15000, (String) m.get("t")));
            send(q);
        }

        void answer(Map<String, Object> q, Object... kv) {
            Map<String, Object> a = new LinkedHashMap<>();
            a.put("t", kv.length == 0 ? "ok" : kv[1]);
            a.put("re", num(q, "id"));
            for (int i = 2; i < kv.length; i += 2) if (kv[i + 1] != null) a.put((String) kv[i], kv[i + 1]);
            send(a);
        }

        void error(Map<String, Object> q, String code) {
            event("answer-error", "to", q.get("t"), "code", code);
            answer(q, "t", "error", "code", code);
        }

        /** Sends what is queued, then closes. Reads and drops what still comes: closing with unread data would destroy the last message. */
        void finish() {
            if (finishing) return;
            finishing = true;
            finishBy = now() + 3000;
            queue.add(new Out(new byte[0], now() + delay));
        }

        void cut() { cutSocket(raw); }

        void write() {
            try {
                OutputStream out = ssl.getOutputStream();
                while (true) {
                    Out o = queue.take();
                    byte[] f = o.frame;
                    if (o.due > now()) Thread.sleep(o.due - now());
                    if (f.length == 0) {
                        ssl.shutdownOutput();
                        return;
                    }
                    out.write(f);
                    lastSent = now();
                    if (f.length > 5 && f[4] == 2) room.release(f.length);
                }
            } catch (IOException | InterruptedException e) {
                cut();
            }
        }

        public void run() {
            String why = "closed";
            try {
                raw.setSoTimeout(10000);
                ssl.startHandshake();
                fp = HEX.formatHex(seen(ssl));
                Thread.startVirtualThread(this::write);
                synchronized (TestPc.this) {
                    opened(this);
                }
                DataInputStream in = new DataInputStream(new BufferedInputStream(ssl.getInputStream(), 1 << 16));
                while (true) {
                    if (finishing) {
                        in.skipBytes(1 << 16);
                        if (in.read() < 0) break;
                        continue;
                    }
                    long len = in.readInt() & 0xffffffffL;
                    if (len < 1 || len > (known ? JSON_MAX + 1 : 4096)) throw new IOException("frame length " + len);
                    int type = in.read();
                    if (type != 1 && type != 2) throw new IOException("frame type " + type);
                    if (type == 2 && (!known || len < 5 || len > DATA_MAX + 5)) throw new IOException("byte frame length " + len);
                    byte[] b = new byte[(int) len - 1];
                    in.readFully(b);
                    lastGot = now();
                    if (finishing) continue;
                    if (type == 2) {
                        synchronized (TestPc.this) {
                            fileBytes(this, b);
                        }
                        continue;
                    }
                    Map<String, Object> m;
                    try {
                        m = Json.object(StandardCharsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT).decode(ByteBuffer.wrap(b)).toString());
                    } catch (IllegalArgumentException e) {
                        throw new IOException("not a JSON object");
                    }
                    synchronized (TestPc.this) {
                        if (!closed) message(this, m);
                    }
                }
            } catch (EOFException e) {
                why = "closed by the other side";
            } catch (SocketTimeoutException e) {
                why = "nothing came";
            } catch (IOException e) {
                why = String.valueOf(e.getMessage());
            } catch (RuntimeException e) {
                why = "fault: " + e;
                e.printStackTrace();
            }
            cut();
            synchronized (TestPc.this) {
                gone(this, why);
            }
        }
    }

    void opened(Conn c) throws IOException {
        boolean match = paired != null && MessageDigest.isEqual(utf8(paired.fp), utf8(c.fp));
        event("connected", "from", c.raw.getInetAddress().getHostAddress(), "key", c.fp.substring(0, 8), "remembered", match,
                "tls", c.ssl.getSession().getProtocol(), "way", c.server ? "in" : "out", "channel", c.channel);
        if (!c.server) {
            if (!match) throw new IOException("wrong certificate");
            recognise(c);
            return;
        }
        if (code != null) return;  // the first message decides
        if (match) recognise(c);
        else {
            c.send(obj("t", "bye", "why", "not_paired"));
            c.finish();
        }
    }

    void recognise(Conn c) throws IOException {
        c.known = true;
        c.raw.setSoTimeout(25000);
        c.helloSent = true;
        c.send(obj("t", "hello", "v", 1, "min", 1, "app", "testpc-1", "name", myName(), "kind", kind, "channel", pc ? null : c.channel,
                "can", List.of("library", "sync", "player", "both", "lists"), "exts", exts));
    }

    synchronized void gone(Conn c, String why) {
        if (c.closed) return;
        c.closed = true;
        conns.remove(c);
        if (c.sending != null) c.sending.cancelled = true;
        c.room.release(1 << 24);
        event("disconnected", "key", c.fp == null ? null : c.fp.substring(0, 8), "channel", c.channel, "why", why);
        if (c.pairing != null) pairingClosed(c);
        List<Waiting> w = new ArrayList<>(c.waiting.values());
        c.waiting.clear();
        if (c == transfer) {
            transfer = null;
            transferLost();
        }
        if (c == control) {
            control = null;
            peerExts = null;
            remoteState = null;
            if (transfer != null) {
                Conn t = transfer;
                t.cut();
                gone(t, "control is gone");
            }
            groupLost();
            if (sync != null) {
                // Nothing is fetched until the sync is resumed; fetch() then works out again what is left.
                sync.fetching = fetchAsked = false;
                sync.lostAt = now();
                event("sync-waiting", "why", "connection lost");
            }
            nextTry = now() + RETRY[Math.min(tries, RETRY.length - 1)];
        }
        w.forEach(x -> x.then.accept(null));
    }

    // Phone role: open the connections.

    static final long[] RETRY = {1000, 2000, 5000, 10000, 30000};
    int tries;
    long nextTry;
    boolean connecting, openingTransfer;

    Socket connect(InetAddress a, int port, int ms) throws IOException {
        Socket s = new Socket();
        try {
            if (!bind.isAnyLocalAddress()) s.bind(new InetSocketAddress(bind, 0));
            s.connect(new InetSocketAddress(a, port), ms);
            s.setTcpNoDelay(true);
            return s;
        } catch (IOException e) {
            s.close();
            throw e;
        }
    }

    SSLSocket client(Socket s) throws IOException {
        // A context of its own for each connection keeps no session to resume.
        try {
            SSLSocket t = (SSLSocket) (bad.contains("cert") ? context(wrongKeys) : context(keys)).getSocketFactory()
                    .createSocket(s, s.getInetAddress().getHostAddress(), s.getPort(), true);
            t.setUseClientMode(true);
            return t;
        } catch (IOException e) {
            throw e;
        } catch (Exception e) {
            throw new IOException(e);
        }
    }

    void connectControl() {
        Paired p;
        synchronized (this) {
            p = paired;
        }
        List<InetSocketAddress> to = new ArrayList<>();
        List<String> first = new ArrayList<>(p.addresses);
        if (p.last != null) first.add(0, p.last);
        for (String s : new LinkedHashSet<>(first)) if (address(s) != null) to.add(new InetSocketAddress(address(s), p.port));
        boolean asked = false;
        try {
            for (int i = 0; ; i++) {
                if (i == to.size()) {
                    if (asked || opt.containsKey("no-udp")) break;
                    asked = true;
                    find(l -> l.stream().anyMatch(a -> p.fp.startsWith(a.key))).stream().filter(a -> p.fp.startsWith(a.key))
                            .forEach(a -> to.add(new InetSocketAddress(a.from, a.port)));
                    if (i == to.size()) break;
                }
                InetSocketAddress a = to.get(i);
                try {
                    Socket s = connect(a.getAddress(), a.getPort(), 5000);
                    Conn c = new Conn(s, client(s), false, "control");
                    c.start();
                    long until = now() + 10000;
                    while (now() < until && !c.closed && !c.helloGot) Thread.sleep(20);
                    synchronized (this) {
                        if (c.closed || !c.helloGot) {
                            if (paired == null) return;
                            continue;
                        }
                        p.last = a.getAddress().getHostAddress();
                        p.port = a.getPort();
                        if (paired == p) save("paired.json", p.json());
                        tries = 0;
                        return;
                    }
                } catch (IOException e) {
                    event("no-connection", "to", a.getAddress().getHostAddress() + ":" + a.getPort(), "why", e.getMessage());
                }
            }
        } catch (IOException | InterruptedException e) {
            event("no-connection", "why", e.toString());
        } finally {
            synchronized (this) {
                connecting = false;
                if (control == null) {
                    tries++;
                    nextTry = now() + RETRY[Math.min(tries, RETRY.length - 1)];
                }
            }
        }
    }

    /** Phone: opens it. PC: asks the phone to. */
    void ensureTransfer() {
        if (transfer != null || openingTransfer || control == null) return;
        openingTransfer = true;
        if (pc) {
            control.request(obj("t", "transfer.open"), a -> {
                if (err(a) != null) event("transfer-open-failed", "why", err(a));
                later(a == null || err(a) != null ? 2000 : 5000, () -> {
                    openingTransfer = false;
                    if (fetchWaiting()) ensureTransfer();
                });
            });
            return;
        }
        InetAddress a = control.raw.getInetAddress();
        int port = control.raw.getPort();
        Thread.startVirtualThread(() -> {
            try {
                Socket s = connect(a, port, 5000);
                Conn c = new Conn(s, client(s), false, "transfer");
                c.start();
            } catch (IOException e) {
                event("no-connection", "channel", "transfer", "why", e.getMessage());
            }
            later(2000, () -> {
                openingTransfer = false;
                if (fetchWaiting()) ensureTransfer();
            });
        });
    }

    // ---------------------------------------------------------------- Messages

    List<String> peerExts;
    Set<String> peerCan = Set.of();
    boolean can(String what) { return peerCan.contains(what); }

    static String err(Map<String, Object> a) {
        return a == null ? "no_answer" : "error".equals(a.get("t")) ? str(a, "code", "bad") : null;
    }

    static final Map<String, String> TEXTS = Map.of(
            "unknown", "The other app needs an update.", "bad", "Something went wrong. Try again.",
            "not_found", "That song isn't there any more.", "busy", "The other device is already syncing.",
            "space", "There isn't enough space on the other device.", "wrong_code", "That code isn't right.",
            "expired", "That code has expired. Use the new one.", "open_app", "Open Dusktune on your phone, then tap Sync again.",
            "denied", "The other device doesn't allow this.", "no_answer", "No answer.");

    static String text(String code) { return TEXTS.getOrDefault(code, code); }

    void message(Conn c, Map<String, Object> m) throws IOException {
        String t = m.get("t") instanceof String s ? s : "";
        if (c.pairing != null) {
            pairMessage(c, t, m);
            return;
        }
        if (!c.known) {
            boolean match = paired != null && paired.fp.equals(c.fp);
            if (t.equals("pair.start") && code != null) {
                pairStart(c, m);
                return;
            }
            if (!match) {
                c.send(obj("t", "bye", "why", "not_paired"));
                c.finish();
                return;
            }
            if (!pc) throw new IOException("the PC never opens a connection to use");
            recognise(c);
        }
        if (t.equals("bye")) {
            event("bye", "why", clean(str(m, "why", ""), 40));
            if ("not_paired".equals(m.get("why"))) {
                event("not-paired-any-more", "text", "Not paired any more");
                sayByeNothing();
                unpair();
            }
            c.finish();
            return;
        }
        if (!c.helloGot) {
            if (t.equals("pair.start")) {
                c.send(obj("t", "error", "code", "expired"));
                c.finish();
                return;
            }
            if (!t.equals("hello")) throw new IOException("no hello but " + clean(t, 30));
            hello(c, m);
            return;
        }
        if (m.get("re") != null) {
            Waiting w = c.waiting.remove(num(m, "re", -1));
            if (w != null) {
                try {
                    w.then.accept(m);
                } catch (Bad e) {
                    event("bad-answer", "to", w.what, "field", e.getMessage());
                    w.then.accept(obj("t", "error", "code", "bad"));
                }
            } else if (t.equals("error")) fileError(c, m);
            return;
        }
        boolean asks = m.get("id") instanceof Long;
        try {
            if (c.channel.equals("transfer") ? !t.startsWith("file.") && !t.equals("ping") : t.startsWith("file.")) {
                event("wrong-channel", "t", clean(t, 40), "channel", c.channel);
                if (asks) c.error(m, "bad");
                return;
            }
            switch (t) {
                case "ping" -> c.answer(m, "t", "pong", "now", now());
                case "lib.get" -> libGet(c, m);
                case "lib.changed" -> {
                    event("other-library-changed", "rev", clean(str(m, "rev", ""), 40));
                    if (sync != null && sync.phase.equals("copying")) libOld = true;
                    else readLib(null);
                }
                case "transfer.open" -> {
                    if (pc) c.error(m, "bad");
                    else {
                        c.answer(m);
                        ensureTransfer();
                    }
                }
                case "file.get" -> fileGet(c, m);
                case "file.end" -> fileEnd(c, m);
                case "file.cancel" -> {
                    if (c.sending != null && c.sending.n == num(m, "n")) {
                        event("file-cancelled-by-other", "n", num(m, "n"));
                        c.sending.cancelled = true;
                        c.sending = null;
                    }
                }
                case "sync.start" -> syncStart(c, m);
                case "sync.want" -> syncWant(c, m);
                case "sync.progress" -> event("other-progress", "done", num(m, "done"), "failed", num(m, "failed"), "total", num(m, "total"),
                        "bytes", m.get("bytes"), "of", m.get("of"), "title", clean(str(m, "title", ""), 100));
                case "sync.pairs" -> syncPairs(m);
                case "sync.done" -> syncDone(m);
                case "sync.end" -> endSync("end");
                case "sync.stop" -> endSync("stopped by the other side");
                case "lists.get" -> listsGet(c, m);
                case "lists.put" -> listsPut(c, m);
                case "player.state" -> otherState(c, m);
                case "player.do" -> playerDo(c, m);
                case "art.get" -> artGet(c, m);
                case "group.start" -> groupStart(c, m);
                case "group.play" -> groupPlayed(c, m);
                case "group.pause" -> groupPaused(m);
                case "group.stop" -> groupStopped();
                default -> {
                    event("unknown-message", "t", clean(t, 40), "request", asks);
                    if (asks) c.error(m, "unknown");
                }
            }
        } catch (Bad e) {
            event("bad-message", "t", clean(t, 40), "field", e.getMessage());
            if (asks) c.error(m, "bad");
        }
    }

    void sayByeNothing() {
        if (transfer != null) transfer.finish();
        if (sync != null) endSync("not paired any more");
    }

    void hello(Conn c, Map<String, Object> m) throws IOException {
        long v = num(m, "v", 0), min = num(m, "min", v);
        if (v < 1 || min > 1) {
            event("version", "text", v < 1 ? "The other app needs an update" : "This app needs an update");
            throw new IOException("no common version");
        }
        if (pc) {
            c.channel = str(m, "channel", "");
            if (!c.channel.equals("control") && !c.channel.equals("transfer")) throw new IOException("no channel");
        }
        c.helloGot = true;
        List<String> x = new ArrayList<>(), k = new ArrayList<>();
        if (m.get("exts") instanceof List<?> l) l.stream().filter(e -> ALL_EXTS.contains(e)).forEach(e -> x.add((String) e));
        if (m.get("can") instanceof List<?> l) l.stream().filter(e -> e instanceof String).limit(50).forEach(e -> k.add((String) e));
        event("hello", "channel", c.channel, "name", clean(str(m, "name", ""), 40), "kind", str(m, "kind", ""), "app", clean(str(m, "app", ""), 40),
                "can", String.join(",", k), "exts", String.join(",", x));
        if (c.channel.equals("control")) {
            Conn old = control;
            if (old != null) {
                event("replaced-connection", "channel", "control");
                old.cut();
                gone(old, "replaced");
            }
            control = c;
            peerExts = x;
            peerCan = new HashSet<>(k);
            String n = clean(str(m, "name", ""), 40);
            if (!n.isEmpty() && !n.equals(paired.name)) {
                paired.name = n;
                save("paired.json", paired.json());
            }
            pairedAt = 0;
            sendState();
            if (bad.contains("frame")) later(1500, () -> {
                event("bad-sent", "kind", "frame");
                c.queue.add(new Out(new byte[]{0x7f, -1, -1, -16, 1, '{'}, 0));
            });
            if (sync != null && sync.driver) resumeSync();
            else if (sync == null || remote == null) readLib(null);
        } else {
            Conn old = transfer;
            if (old != null) {
                event("replaced-connection", "channel", "transfer");
                old.cut();
                gone(old, "replaced");
            }
            transfer = c;
            c.lastFile = now();
            kick();
        }
    }

    // ---------------------------------------------------------------- Pairing, show side (section 4)

    static final class Code {
        final String qr = Base64.getUrlEncoder().withoutPadding().encodeToString(random(16));
        final String typed;
        final long until = now() + 60000;
        int wrong;
        boolean used;

        Code() {
            StringBuilder b = new StringBuilder();
            for (int i = 0; i < 8; i++) b.append(CODE_LETTERS.charAt(RANDOM.nextInt(32)));
            typed = b.toString();
        }
    }

    static final class Pairing {
        Code code;
        String how, name, kind, got;
        List<String> addresses = List.of();
        int port;
        byte[][] proofs;
        boolean late, done, ok;
    }

    Code code;
    boolean pageOpen;
    long pairedAt;

    static String percent(String s) {
        StringBuilder b = new StringBuilder();
        for (byte x : utf8(s)) {
            char c = (char) (x & 255);
            if (c < 128 && (Character.isLetterOrDigit(c) || "-._~".indexOf(c) >= 0)) b.append(c);
            else b.append(String.format("%%%02X", (int) c));
        }
        return b.toString();
    }

    static String unpercent(String s) {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] b = utf8(s);
        for (int i = 0; i < b.length; i++) {
            if (b[i] == '%' && i + 2 < b.length && Character.digit(b[i + 1], 16) >= 0 && Character.digit(b[i + 2], 16) >= 0) {
                o.write(Character.digit(b[i + 1], 16) << 4 | Character.digit(b[i + 2], 16));
                i += 2;
            } else o.write(b[i]);
        }
        return o.toString(StandardCharsets.UTF_8);
    }

    void newCode() {
        code = new Code();
        String a = myAddresses().stream().map(x -> x + ":" + listener.getLocalPort()).collect(Collectors.joining(","));
        event("code", "typed", code.typed.substring(0, 4) + "-" + code.typed.substring(4), "seconds", 60, "qr", "AFSYNC:1?n=" + percent(myName()) + "&k=" + kind + "&a=" + a
                + "&f=" + Base64.getUrlEncoder().withoutPadding().encodeToString(myFp) + "&s=" + code.qr);
    }

    void show() throws IOException {
        if (listener == null) startListening();
        synchronized (this) {
            pageOpen = true;
            newCode();
        }
    }

    synchronized void hide() {
        if (!pageOpen) return;
        pageOpen = false;
        code = null;
        event("code-hidden");
        if (!pc) stopListening();
    }

    void stopListening() {
        try {
            if (listener != null) listener.close();
        } catch (IOException e) {
            // Closed anyway.
        }
        listener = null;
    }

    void pairStart(Conn c, Map<String, Object> m) {
        try {
            if (num(m, "v") < 1) throw new Bad("v");
            Pairing p = new Pairing();
            p.name = str(m, "name");
            p.kind = str(m, "kind");
            p.how = str(m, "how");
            if (!p.how.equals("qr") && !p.how.equals("code")) throw new Bad("how");
            if (!p.kind.equals(pc ? "phone" : "pc")) throw new Bad("kind");
            String nonce = str(m, "nonce");
            if (!ID.matcher(nonce).matches()) throw new Bad("nonce");
            if (m.containsKey("port")) {
                p.port = (int) num(m, "port");
                p.addresses = goodAddresses(m);
            }
            p.code = code;
            c.pairing = p;
            byte[] mine = random(16);
            c.send(obj("t", "pair.nonce", "v", 1, "name", myName(), "kind", kind, "nonce", HEX.formatHex(mine)));
            event("pairing", "with", clean(p.name, 40), "how", p.how, "from", c.raw.getInetAddress().getHostAddress());
            String secret = p.how.equals("qr") ? p.code.qr : p.code.typed;
            byte[] theirs = HEX.parseHex(c.fp);
            Thread.startVirtualThread(() -> {
                byte[][] r = proofs(secret, myFp, theirs, mine, HEX.parseHex(nonce));
                synchronized (this) {
                    p.proofs = r;
                    checkProof(c);
                }
            });
        } catch (Bad e) {
            event("bad-message", "t", "pair.start", "field", e.getMessage());
            c.send(obj("t", "error", "code", "bad"));
            c.finish();
        }
    }

    List<String> goodAddresses(Map<String, Object> m) {
        List<String> l = new ArrayList<>();
        if (m.get("addresses") instanceof List<?> a)
            for (Object o : a) if (o instanceof String s && address(s) != null && l.size() < 4) l.add(s);
        return l;
    }

    void pairMessage(Conn c, String t, Map<String, Object> m) {
        Pairing p = c.pairing;
        if (t.equals("pair.proof") && p.got == null && m.get("proof") instanceof String s && s.matches("[0-9a-f]{64}")) {
            p.got = s;
            p.late = now() >= p.code.until || p.code.used || p.code != code;
            checkProof(c);
        } else if (t.equals("pair.done") && p.ok) {
            p.done = true;
            event("pair-done");
            c.finish();
            hide();
            pairedAt = now();
            if (!pc) nextTry = 0;
        } else if (t.equals("error")) {
            event("pairing-failed", "code", clean(str(m, "code", ""), 40));
            c.finish();
        } else {
            c.send(obj("t", "error", "code", "bad"));
            c.finish();
        }
    }

    void checkProof(Conn c) {
        Pairing p = c.pairing;
        if (p.got == null || p.proofs == null || c.closed || p.ok) return;
        String e = null;
        if (p.late || p.code.used || p.code != code) e = "expired";
        else if (!MessageDigest.isEqual(HEX.parseHex(p.got), p.proofs[0])) {
            e = "wrong_code";
            if (p.how.equals("code") && ++p.code.wrong >= 50) newCode();
        }
        if (e != null) {
            event("pairing-failed", "code", e);
            c.send(obj("t", "error", "code", e));
            c.finish();
            return;
        }
        p.code.used = true;
        p.ok = true;
        remember(HEX.parseHex(c.fp), p.name, p.kind, c.raw.getInetAddress().getHostAddress(), p.addresses, p.port == 0 ? 45833 : p.port);
        // A phone has no listener after pairing, so it has nothing to say here.
        c.send(obj("t", "pair.ok", "proof", HEX.formatHex(p.proofs[1]), "port", pc ? listener.getLocalPort() : null, "addresses", pc ? myAddresses() : null));
    }

    void pairingClosed(Conn c) {
        Pairing p = c.pairing;
        if (!p.ok || p.done) return;
        event("pair-done-missing");
        hide();
        nextTry = 0;
    }

    // ---------------------------------------------------------------- Pairing, join side

    static void writeFrame(SSLSocket s, Map<String, Object> m) throws IOException { s.getOutputStream().write(frame(1, utf8(Json.write(m)))); }

    static Map<String, Object> readFrame(DataInputStream in) throws IOException {
        while (true) {
            long n = in.readInt() & 0xffffffffL;
            if (n < 1 || n > 4096) throw new IOException("frame length " + n);
            if (in.read() != 1) throw new IOException("frame type");
            byte[] b = new byte[(int) n - 1];
            in.readFully(b);
            Map<String, Object> m;
            try {
                m = Json.object(new String(b, StandardCharsets.UTF_8));
            } catch (IllegalArgumentException e) {
                throw new IOException("not a JSON object");
            }
            // The show side cannot know that a remembered certificate comes to pair, so its hello may come first.
            if (!"hello".equals(m.get("t"))) return m;
        }
    }

    /** Null when paired, otherwise an error code or a reason. The socket is open and its handshake done. */
    String join(SSLSocket s, Socket raw, String secret, String how) {
        ScheduledFuture<?> stop = timer.schedule(() -> cutSocket(raw), 30, TimeUnit.SECONDS);
        try {
            byte[] fpShow = seen(s), nonce = random(16);
            raw.setSoTimeout(30000);
            writeFrame(s, obj("t", "pair.start", "v", 1, "name", myName(), "kind", kind, "nonce", HEX.formatHex(nonce), "how", how,
                    "port", pc ? listener.getLocalPort() : null, "addresses", pc ? myAddresses() : null));
            DataInputStream in = new DataInputStream(s.getInputStream());
            Map<String, Object> m = readFrame(in);
            if (!"pair.nonce".equals(m.get("t"))) return "bye".equals(m.get("t")) ? "expired" : err(m) == null ? "bad" : err(m);
            String other = str(m, "name"), otherKind = str(m, "kind"), theirs = str(m, "nonce");
            if (!otherKind.equals(pc ? "phone" : "pc")) return "both devices are a " + kind;
            if (!ID.matcher(theirs).matches()) return "bad";
            byte[][] p = proofs(secret, fpShow, myFp, HEX.parseHex(theirs), nonce);
            writeFrame(s, obj("t", "pair.proof", "proof", HEX.formatHex(p[0])));
            m = readFrame(in);
            if (!"pair.ok".equals(m.get("t"))) return err(m) == null ? "bad" : err(m);
            String proof = str(m, "proof");
            if (!proof.matches("[0-9a-f]{64}") || !MessageDigest.isEqual(HEX.parseHex(proof), p[1])) return "the other side does not know the code";
            remember(fpShow, other, otherKind, raw.getInetAddress().getHostAddress(), goodAddresses(m), (int) num(m, "port", raw.getPort()));
            writeFrame(s, obj("t", "pair.done"));
            s.shutdownOutput();
            raw.setSoTimeout(2000);
            try {
                while (in.read() >= 0) ;
            } catch (IOException e) {
                // Only waiting for the other side to close.
            }
            synchronized (this) {
                pairedAt = now();
                nextTry = 0;
                tries = 0;
            }
            return null;
        } catch (EOFException e) {
            return "closed by the other side";
        } catch (Bad e) {
            return "bad";
        } catch (IOException e) {
            return String.valueOf(e.getMessage());
        } finally {
            stop.cancel(false);
            cutSocket(raw);
        }
    }

    void joinFailed(String why) { event("join-failed", "code", why, "text", text(why)); }

    void joinQr(String qr) {
        Matcher v = Pattern.compile("AFSYNC:(\\d{1,6})\\?(.*)").matcher(qr);
        if (!v.matches()) {
            joinFailed("This is not a Dusktune code");
            return;
        }
        if (Integer.parseInt(v.group(1)) > 1) {
            joinFailed("Update this app to use that code");
            return;
        }
        Map<String, String> q = new HashMap<>();
        for (String p : v.group(2).split("&")) {
            int i = p.indexOf('=');
            if (i > 0) q.putIfAbsent(p.substring(0, i), unpercent(p.substring(i + 1)));
        }
        byte[] fp;
        String secret = q.getOrDefault("s", "");
        try {
            fp = Base64.getUrlDecoder().decode(q.getOrDefault("f", ""));
        } catch (IllegalArgumentException e) {
            fp = new byte[0];
        }
        List<InetSocketAddress> to = new ArrayList<>();
        for (String a : q.getOrDefault("a", "").split(",")) {
            int i = a.lastIndexOf(':');
            if (i < 0 || !a.substring(i + 1).matches("\\d{1,5}")) continue;
            int port = Integer.parseInt(a.substring(i + 1));
            InetAddress x = address(a.substring(0, i));
            if (x == null || port < 1 || port > 65535) event("address-refused", "address", clean(a, 40));
            else if (to.size() < 4) to.add(new InetSocketAddress(x, port));
        }
        if (fp.length != 32 || secret.length() != 22 || to.isEmpty()) {
            joinFailed("bad");
            return;
        }
        if (kind.equals(q.get("k"))) {
            joinFailed("both devices are a " + kind);
            return;
        }
        event("joining", "how", "qr", "name", clean(q.getOrDefault("n", ""), 40));
        record Open(Socket raw, SSLSocket ssl) {}
        BlockingQueue<Object> results = new LinkedBlockingQueue<>();
        java.util.concurrent.atomic.AtomicBoolean taken = new java.util.concurrent.atomic.AtomicBoolean();
        byte[] want = fp;
        for (InetSocketAddress a : to)
            Thread.startVirtualThread(() -> {
                Socket s = null;
                try {
                    long start = now();
                    s = connect(a.getAddress(), a.getPort(), 5000);
                    s.setSoTimeout((int) Math.max(500, 5000 - (now() - start)));
                    SSLSocket t = client(s);
                    t.startHandshake();
                    if (!MessageDigest.isEqual(seen(t), want)) throw new IOException("wrong certificate");
                    if (!taken.compareAndSet(false, true)) throw new IOException("another address was first");
                    results.add(new Open(s, t));
                } catch (IOException e) {
                    if (s != null) cutSocket(s);
                    results.add(a.getAddress().getHostAddress() + ": " + e.getMessage());
                }
            });
        try {
            for (int i = 0; i < to.size(); i++) {
                Object r = results.take();
                if (r instanceof Open o) {
                    String e = join(o.ssl, o.raw, secret, "qr");
                    if (e != null) joinFailed(e);
                    return;
                }
                event("address-failed", "why", r);
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
        joinFailed("not found");
    }

    void joinCode(String typed, String more) throws IOException {
        String secret = cleanCode(typed);
        if (secret == null) {
            joinFailed("wrong_code");
            return;
        }
        List<Answer> found;
        if (more != null && more.matches("[\\d.]+:\\d+")) {
            InetAddress a = address(more.substring(0, more.indexOf(':')));
            if (a == null) {
                joinFailed("not a private address");
                return;
            }
            found = List.of(new Answer(a, Integer.parseInt(more.substring(more.indexOf(':') + 1)), pc ? "phone" : "pc", "?", "00000000", true));
        } else {
            long start = now();
            String want = pc ? "phone" : "pc";
            found = find(l -> now() - start > 1500 && l.stream().anyMatch(a -> a.pairing && a.kind.equals(want)))
                    .stream().filter(a -> a.pairing && a.kind.equals(want) && (more == null || a.name.equals(more))).toList();
        }
        if (found.isEmpty()) {
            joinFailed("not found");
            return;
        }
        Set<String> names = new LinkedHashSet<>();
        found.forEach(a -> names.add(a.name));
        if (names.size() > 1) {
            event("choose", "names", String.join(" | ", names), "text", "join <code> <name>");
            return;
        }
        event("joining", "how", "code", "name", names.iterator().next(), "answers", found.size());
        String e = "not found";
        for (Answer a : found) {
            Socket s = null;
            try {
                s = connect(a.from, a.port, 5000);
                s.setSoTimeout(10000);
                SSLSocket t = client(s);
                t.startHandshake();
                e = join(t, s, secret, "code");
            } catch (IOException x) {
                if (s != null) cutSocket(s);
                e = String.valueOf(x.getMessage());
            }
            if (e == null) return;
            event("address-failed", "why", a.from.getHostAddress() + ": " + e);
        }
        joinFailed(e);
    }

    // ---------------------------------------------------------------- Library (section 6)

    List<Song> songs = List.of(), remote;
    Map<String, Song> mine = Map.of(), theirs = Map.of();
    String rev = "", remoteRev;
    long lastChangedSent = -5000;
    boolean changedWaiting, libOld, libReading, libAgain;
    final List<Consumer<Boolean>> libWaiters = new ArrayList<>();
    Match matchCache;
    /** Tag cache by relative path; a file is read again when its size or time changes. */
    final Map<String, Song> tagCache = new HashMap<>();
    Set<String> loved = new LinkedHashSet<>();
    List<Map<String, Object>> playlists = new ArrayList<>();
    String folderSeen = "";

    String idOf(String rel) { return HEX.formatHex(hmac(deviceSecret, utf8(rel)), 0, 16); }

    static String extOf(String file) {
        int i = file.lastIndexOf('.');
        return i < 0 ? "" : file.substring(i + 1).toLowerCase(Locale.ROOT);
    }

    void loadLists() {
        Map<String, Object> m = cast(load("lists.json", new LinkedHashMap<>()));
        loved = new LinkedHashSet<>();
        playlists = new ArrayList<>();
        if (m.get("loved") instanceof List<?> l) l.forEach(x -> loved.add((String) x));
        if (m.get("playlists") instanceof List<?> l) l.forEach(x -> playlists.add(cast(x)));
    }

    void saveLists() { save("lists.json", obj("loved", loved, "playlists", playlists)); }

    /** lists.json and names.json hold paths relative to the music folder, so they can be written by hand. */
    synchronized void scan() {
        List<Song> l = new ArrayList<>();
        Map<String, Object> names = cast(load("names.json", new LinkedHashMap<>()));
        try (var walk = Files.walk(music)) {
            for (Path p : (Iterable<Path>) walk.sorted()::iterator) {
                String file = p.getFileName().toString();
                if (!exts.contains(extOf(file)) || !Files.isRegularFile(p) || l.size() >= 100_000) continue;
                String rel = music.relativize(p).toString().replace('\\', '/');
                long size = Files.size(p), time = Files.getLastModifiedTime(p).toMillis();
                Song s = tagCache.get(rel);
                if (s == null || s.size != size || s.mtime != time) {
                    Tags t = Tags.read(p, extOf(file), false);
                    s = new Song();
                    s.rel = rel;
                    s.path = p;
                    s.e = idOf(rel);
                    s.ext = extOf(file);
                    s.size = size;
                    s.mtime = time;
                    s.titleTag = !t.title.isEmpty();
                    s.title = s.titleTag ? t.title : file.substring(0, file.lastIndexOf('.'));
                    s.artist = t.artist;
                    s.album = t.album;
                    s.year = t.year;
                    s.track = t.disc * 1000 + t.track;
                    s.durMs = t.durMs;
                    tagCache.put(rel, s);
                }
                Object o = names.containsKey(rel) ? names.get(rel) : names.get(file);
                if (o instanceof Map<?, ?> x) {
                    Map<String, Object> n = cast(x);
                    s.title = str(n, "title", s.title);
                    s.artist = str(n, "artist", s.artist);
                    s.album = str(n, "album", s.album);
                    s.durMs = num(n, "durMs", s.durMs);
                    s.hidden = is(n, "hidden");
                }
                s.parts = null;
                s.names = null;
                s.loved = loved.contains(rel);
                l.add(s);
            }
        } catch (IOException e) {
            event("scan-failed", "why", e.toString());
        }
        songs = l;
        Map<String, Song> m = new HashMap<>();
        l.forEach(s -> m.put(s.e, s));
        mine = m;
        matchCache = null;
        folderSeen = folderNow();
        String r = HEX.formatHex(sha256(utf8(Json.write(l.stream().map(Song::json).toList()))), 0, 4);
        if (!r.equals(rev)) {
            rev = r;
            changedWaiting = true;
            event("library", "songs", l.size(), "rev", rev);
        }
    }

    String folderNow() {
        try (var walk = Files.walk(music)) {
            StringBuilder b = new StringBuilder();
            for (Path p : (Iterable<Path>) walk.sorted()::iterator)
                if (Files.isRegularFile(p)) b.append(p).append(Files.size(p)).append(Files.getLastModifiedTime(p).toMillis());
            for (String f : new String[]{"names.json", "lists.json"})
                if (Files.exists(data.resolve(f))) b.append(Files.getLastModifiedTime(data.resolve(f)).toMillis());
            return HEX.formatHex(sha256(utf8(b.toString())));
        } catch (IOException | UncheckedIOException e) {
            return folderSeen;
        }
    }

    void libGet(Conn c, Map<String, Object> m) {
        long from = num(m, "from", 0);
        if (from < 0) throw new Bad("from");
        List<Object> page = new ArrayList<>();
        int i = (int) Math.min(from, songs.size());
        long bytes = 0;
        for (; i < songs.size() && page.size() < 500; i++) {
            Map<String, Object> s = songs.get(i).json();
            bytes += utf8(Json.write(s)).length + 1;
            if (bytes > 900 << 10) break;
            page.add(s);
        }
        c.answer(m, "t", "lib.page", "rev", rev, "from", from, "total", songs.size(), "next", i < songs.size() ? i : null, "songs", page);
    }

    void readLib(Consumer<Boolean> then) {
        if (then != null) libWaiters.add(then);
        if (libReading) {
            libAgain = true;
            return;
        }
        if (control == null) {
            libRead(false);
            return;
        }
        libReading = true;
        libOld = false;
        libPage(control, 0, new ArrayList<>(), new String[1], 0);
    }

    void libRead(boolean ok) {
        libReading = false;
        if (libAgain && ok) {
            libAgain = false;
            readLib(null);
            return;
        }
        libAgain = false;
        List<Consumer<Boolean>> w = new ArrayList<>(libWaiters);
        libWaiters.clear();
        w.forEach(x -> x.accept(ok));
    }

    void libPage(Conn c, long from, List<Song> got, String[] rev, int restarts) {
        c.request(obj("t", "lib.get", "from", from), a -> {
            if (err(a) != null) {
                event("other-library-failed", "why", err(a));
                libRead(false);
                return;
            }
            String r = str(a, "rev");
            if (rev[0] != null && !rev[0].equals(r)) {
                if (restarts >= 5) libRead(false);
                else libPage(c, 0, new ArrayList<>(), new String[1], restarts + 1);
                return;
            }
            rev[0] = r;
            List<Object> l = list(a, "songs");
            if (l.size() > 500) throw new Bad("songs");
            for (Object o : l) {
                if (!(o instanceof Map)) throw new Bad("songs");
                Song s = Song.read(cast(o));
                if (ID.matcher(s.e).matches()) got.add(s);
                else event("bad-entry", "id", clean(s.e, 60));
            }
            if (a.containsKey("next")) {
                long next = num(a, "next");
                if (next <= from || got.size() > 100_000) throw new Bad("next");
                libPage(c, next, got, rev, restarts);
                return;
            }
            remote = got;
            remoteRev = r;
            Map<String, Song> m = new HashMap<>();
            got.forEach(s -> m.put(s.e, s));
            theirs = m;
            matchCache = null;
            event("other-library", "songs", got.size(), "hidden", got.stream().filter(s -> s.hidden).count(), "rev", clean(r, 40), "same", match().pairs.stream().filter(p -> p[2].equals("same")).count());
            libRead(true);
        });
    }

    Match match() {
        if (matchCache == null) {
            List<List<String>> stored = paired == null ? List.of() : storedPairs.getOrDefault(paired.fp, List.of());
            List<Song> r = remote == null ? List.of() : remote;
            matchCache = pc ? new Match(songs, r, stored) : new Match(r, songs, stored);
        }
        return matchCache;
    }

    Map<String, String> toTheirs() { return pc ? match().pcSame : match().phoneSame; }
    Map<String, String> toMine() { return pc ? match().phoneSame : match().pcSame; }
    Set<String> myChecks() { return pc ? match().pcCheck : match().phoneCheck; }
    Set<String> theirChecks() { return pc ? match().phoneCheck : match().pcCheck; }

    void storePair(String my, String their) {
        List<List<String>> l = storedPairs.computeIfAbsent(paired.fp, k -> new ArrayList<>());
        List<String> p = pc ? List.of(my, their) : List.of(their, my);
        if (!l.contains(p)) l.add(p);
        matchCache = null;
    }

    // ---------------------------------------------------------------- Sync (section 7.1)

    static final class Sync {
        boolean driver, lists, auto, wantSent, wantSending, bothDone;
        String phase = "start";  // start, reading, plan, copying, lists
        String single;
        Consumer<String> singleThen;
        List<String> toMe = new ArrayList<>(), toOther = new ArrayList<>(), checkMine = new ArrayList<>(), checkTheirs = new ArrayList<>();
        List<String> incoming;
        final List<String> ids = new ArrayList<>();
        final ArrayDeque<String> todo = new ArrayDeque<>();
        final Map<String, String> copied = new LinkedHashMap<>();
        int failed, theirCopied, theirFailed;
        long bytes, of, lostAt, free = -1, lastProgress;
        boolean fetching, partDone, peerDone, full;
    }

    Sync sync;

    long free() {
        if (pretendFree >= 0) return pretendFree;
        try {
            return Files.getFileStore(music).getUsableSpace();
        } catch (IOException e) {
            return 0;
        }
    }

    synchronized void startSync(boolean lists, boolean auto, String single, Consumer<String> singleThen) {
        if (control == null) {
            event("sync-failed", "code", "not connected");
            return;
        }
        if (sync != null && (sync.driver || sync.lostAt == 0)) {
            event("sync-failed", "code", "busy", "text", "A sync runs already");
            return;
        }
        endSync("replaced");
        Sync s = new Sync();
        s.driver = true;
        s.lists = lists && can("lists");
        s.auto = auto;
        s.single = single;
        s.singleThen = singleThen;
        sync = s;
        event("sync-start", "driver", "me", "lists", s.lists);
        control.request(obj("t", "sync.start", "lists", s.lists), a -> {
            if (sync != s) return;
            if (err(a) != null) {
                event("sync-failed", "code", err(a), "text", text(err(a)));
                sync = null;
                return;
            }
            s.free = num(a, "free", -1);
            event("sync-ready", "free", s.free);
            if (!pc) ensureTransfer();
            s.phase = "reading";
            readForPlan(s);
        });
    }

    void readForPlan(Sync s) {
        readLib(ok -> {
            if (sync != s || !s.phase.equals("reading")) return;
            if (!ok) {
                if (control != null) stopSync();
                return;
            }
            if (s.single != null) s.toOther.add(s.single);
            else plan(s);
            s.phase = "plan";
            if (s.auto || s.single != null) copy("");
        });
    }

    void plan(Sync s) {
        List<String> no = skipped.getOrDefault(paired.fp, List.of());
        Map<String, String> a = toTheirs(), b = toMine();
        int there = 0, here = 0;
        long toMe = 0, toOther = 0;
        for (Song x : songs) {
            if (x.hidden || a.containsKey(x.e) || no.contains(x.e)) continue;
            if (!peerExts.contains(x.ext)) there++;
            else if (myChecks().contains(x.e)) s.checkMine.add(x.e);
            else {
                s.toOther.add(x.e);
                toOther += x.size;
            }
        }
        for (Song x : remote) {
            if (x.hidden || b.containsKey(x.e) || no.contains(x.e)) continue;
            if (!exts.contains(x.ext)) here++;
            else if (theirChecks().contains(x.e)) s.checkTheirs.add(x.e);
            else {
                s.toMe.add(x.e);
                toMe += x.size;
            }
        }
        event("plan", "to-me", s.toMe.size(), "to-me-bytes", toMe, "to-other", s.toOther.size(), "to-other-bytes", toOther,
                "check", s.checkMine.size() + s.checkTheirs.size(), "not-playable-there", there, "not-playable-here", here);
        s.toMe.stream().limit(30).forEach(e -> event("plan-song", "way", "to-me", "id", e, "song", clean(theirs.get(e).label(), 200)));
        s.toOther.stream().limit(30).forEach(e -> event("plan-song", "way", "to-other", "id", e, "song", clean(mine.get(e).label(), 200)));
        s.checkMine.stream().limit(30).forEach(e -> event("plan-song", "way", "check-to-other", "id", e, "song", clean(mine.get(e).label(), 200)));
        s.checkTheirs.stream().limit(30).forEach(e -> event("plan-song", "way", "check-to-me", "id", e, "song", clean(theirs.get(e).label(), 200)));
        if (toMe > 0 && free() - RESERVE < toMe) event("plan-space", "where", "here", "missing", toMe - free() + RESERVE);
        if (s.free >= 0 && toOther > 0 && s.free - RESERVE < toOther) event("plan-space", "where", "there", "missing", toOther - s.free + RESERVE);
    }

    /** "" copies all missing, "all" also the songs to check, "none" nothing. */
    synchronized void copy(String what) {
        Sync s = sync;
        if (s == null || !s.driver || !s.phase.equals("plan")) {
            event("no-plan");
            return;
        }
        if (what.equals("all")) {
            s.toMe.addAll(s.checkTheirs);
            s.toOther.addAll(s.checkMine);
        }
        if (what.equals("none")) {
            s.toMe.clear();
            s.toOther.clear();
        }
        s.phase = "copying";
        event("copying", "to-me", s.toMe.size(), "to-other", s.toOther.size());
        sendWant(s, 0);
        fetch(s, s.toMe);
    }

    void sendWant(Sync s, int from) {
        int to = Math.min(s.toOther.size(), from + 20000);
        boolean more = to < s.toOther.size();
        control.request(obj("t", "sync.want", "songs", new ArrayList<>(s.toOther.subList(from, to)), "more", more ? true : null), a -> {
            if (sync != s || a == null && control == null) return;
            if (err(a) != null) {
                event("sync-failed", "code", err(a), "text", text(err(a)));
                stopSync();
            } else if (more) sendWant(s, to);
        });
    }

    synchronized void stopSync() {
        Sync s = sync;
        if (s == null) return;
        boolean planning = s.driver && !s.phase.equals("copying") && !s.phase.equals("lists");
        if (control != null) control.send(obj("t", planning ? "sync.end" : "sync.stop"));
        endSync(planning ? "left the plan" : "stopped");
    }

    void endSync(String why) {
        Sync s = sync;
        if (s == null) return;
        sync = null;
        if (receiving != null) giveUp(receiving, true, "stop");
        fetchId = null;
        fetchAsked = false;
        if (!s.copied.isEmpty() && !s.partDone) {
            s.copied.forEach((e, n) -> storePair(n, e));
            save("pairs.json", storedPairs);
            scan();
        }
        event("sync-end", "why", why, "copied", s.copied.size(), "failed", s.failed, "other-copied", s.theirCopied, "other-failed", s.theirFailed);
        if (libOld) readLib(null);
        if (s.singleThen != null && why.equals("end") && !s.toOther.isEmpty()) s.singleThen.accept(s.toOther.get(0));
    }

    void syncStart(Conn c, Map<String, Object> m) {
        num(m, "id");
        boolean resume = is(m, "resume");
        Sync s = sync;
        if (s != null && s.driver) {
            if (pc || !s.phase.equals("start")) {
                c.error(m, resume ? "not_found" : "busy");
                return;
            }
            event("sync-yield", "text", "both started; the PC drives");
            sync = s = null;
        }
        if (resume) {
            if (s == null) {
                c.error(m, "not_found");
                return;
            }
            s.lostAt = 0;
            s.incoming = null;
            event("sync-resumed", "driver", "other");
        } else {
            if (s != null) endSync("replaced");
            sync = s = new Sync();
            s.lists = is(m, "lists");
            s.phase = "copying";
            event("sync-start", "driver", "other", "lists", s.lists);
        }
        c.answer(m, "t", "sync.ready", "free", free());
        if (!pc) ensureTransfer();
        if (remote == null) readLib(null);
    }

    void syncWant(Conn c, Map<String, Object> m) {
        Sync s = sync;
        if (s == null || s.driver) throw new Bad("no sync");
        List<String> l = ids(m, "songs", 20000);
        if (s.incoming == null) s.incoming = new ArrayList<>();
        s.incoming.addAll(l);
        if (s.incoming.size() > 100_000) throw new Bad("songs");
        c.answer(m);
        if (is(m, "more")) return;
        List<String> all = s.incoming;
        s.incoming = null;
        event("want", "songs", all.size());
        if (remote != null && theirs.keySet().containsAll(all)) fetch(s, all);
        else readLib(ok -> {
            if (sync == s) fetch(s, all);
        });
    }

    void resumeSync() {
        Sync s = sync;
        control.request(obj("t", "sync.start", "lists", s.lists, "resume", true), a -> {
            if (sync != s || a == null) return;
            String e = err(a);
            if (e != null) {
                event("sync-resume-refused", "code", e);
                boolean lists = s.lists, auto = s.auto;
                endSync("not held by the other side");
                if (e.equals("not_found") && s.single == null) startSync(lists, auto, null, null);
                return;
            }
            s.lostAt = 0;
            event("sync-resumed", "driver", "me");
            if (!pc) ensureTransfer();
            switch (s.phase) {
                case "reading" -> readForPlan(s);
                case "copying" -> {
                    sendWant(s, 0);
                    fetch(s, s.toMe);
                }
                case "lists" -> {
                    sendWant(s, 0);
                    sendPairsAndDone(s);
                    driverLists(s);
                }
                default -> { }
            }
        });
    }

    void sendPairsAndDone(Sync s) {
        if (control == null) return;
        List<List<String>> pairs = new ArrayList<>();
        s.copied.forEach((e, n) -> pairs.add(List.of(e, n)));
        for (int i = 0; i < pairs.size(); i += 5000)
            control.send(obj("t", "sync.pairs", "pairs", pairs.subList(i, Math.min(pairs.size(), i + 5000))));
        control.send(obj("t", "sync.done", "copied", s.copied.size(), "failed", s.failed));
    }

    void syncPairs(Map<String, Object> m) {
        List<Object> l = list(m, "pairs");
        if (l.size() > 5000 || paired == null) throw new Bad("pairs");
        for (Object o : l)
            if (!(o instanceof List<?> p) || p.size() != 2 || !(p.get(0) instanceof String a) || !(p.get(1) instanceof String b)
                    || !ID.matcher(a).matches() || !ID.matcher(b).matches()) throw new Bad("pairs");
        for (Object o : l) {
            List<String> p = cast(o);
            storePair(p.get(0), p.get(1));
            // Known at once, before the new list of the other side is read: playing and the playlists need it.
            Song from = mine.get(p.get(0));
            if (from == null || remote == null || theirs.containsKey(p.get(1))) continue;
            Map<String, Object> copy = from.json();
            copy.put("e", p.get(1));
            copy.put("loved", false);
            Song s = Song.read(copy);
            remote.add(s);
            theirs.put(s.e, s);
        }
        save("pairs.json", storedPairs);
        event("pairs", "count", l.size());
    }

    void syncDone(Map<String, Object> m) {
        if (sync == null) return;
        sync.theirCopied = (int) num(m, "copied", 0);
        sync.theirFailed = (int) num(m, "failed", 0);
        sync.peerDone = true;
        event("other-done", "copied", sync.theirCopied, "failed", sync.theirFailed);
        bothDone(sync);
    }

    void bothDone(Sync s) {
        if (!s.partDone || !s.peerDone || s.bothDone) return;
        s.bothDone = true;
        event("both-done");
        if (!s.driver) {
            readLib(null);
            return;
        }
        s.phase = "lists";
        driverLists(s);
    }

    void driverLists(Sync s) {
        if (!s.lists) {
            finishSync(s);
            return;
        }
        readLib(ok -> {
            if (sync != s) return;
            if (ok) putLists(s, 0);
            else if (control != null) finishSync(s);
        });
    }

    void finishSync(Sync s) {
        if (control == null) return;
        control.send(obj("t", "sync.end"));
        endSync("end");
    }

    // ---------------------------------------------------------------- Fetching files (section 7.2)

    static final class Receiving {
        Conn conn;
        String id, ext, ver, base;
        long n, size, got;
        long begin;
        FileOutputStream out;
        MessageDigest sha;
        Path part;
    }

    Receiving receiving;
    /** The song being asked for or received, and how often it failed. */
    String fetchId;
    int fetchTries, fetchLost;
    boolean fetchAsked;

    boolean fetchWaiting() { return sync != null && sync.fetching && (fetchId != null || !sync.todo.isEmpty()); }

    void fetch(Sync s, List<String> ids) {
        if (s.partDone) {
            sendPairsAndDone(s);
            bothDone(s);
            return;
        }
        s.ids.clear();
        s.ids.addAll(new LinkedHashSet<>(ids));
        s.todo.clear();
        s.failed = 0;
        s.of = 0;
        s.bytes = 0;
        for (String e : s.ids) {
            Song x = theirs.get(e);
            if (x != null) s.of += x.size;
            if (!s.copied.containsKey(e)) s.todo.add(e);
            else if (x != null) s.bytes += x.size;
        }
        fetchId = null;
        fetchAsked = false;
        s.fetching = true;
        kick();
    }

    Path partFile(String id) { return data.resolve("parts").resolve(paired.fp.substring(0, 16) + "-" + id + ".part"); }

    void dropPart(String id) {
        try {
            Files.deleteIfExists(partFile(id));
            Files.deleteIfExists(Path.of(partFile(id) + ".json"));
        } catch (IOException e) {
            event("part-not-deleted", "why", e.toString());
        }
    }

    void kick() {
        Sync s = sync;
        if (s == null || !s.fetching || receiving != null || fetchAsked || control == null || s.lostAt != 0) return;
        while (fetchId == null) {
            if (s.todo.isEmpty()) {
                partFinished(s);
                return;
            }
            String id = s.todo.poll();
            Song x = theirs.get(id);
            String no = s.full ? "space" : x == null || x.hidden ? "not_found" : !ALL_EXTS.contains(x.ext) ? "bad" : x.size > BIGGEST ? "bad"
                    : free() - x.size < RESERVE ? "space" : null;
            if (no == null) {
                fetchId = id;
                fetchTries = fetchLost = 0;
            } else fail(s, id, no);
        }
        if (transfer == null) {
            ensureTransfer();
            return;
        }
        String id = fetchId;
        long at = 0;
        String ver = null;
        try {
            Path meta = Path.of(partFile(id) + ".json");
            if (Files.exists(partFile(id)) && Files.exists(meta)) {
                ver = str(Json.object(Files.readString(meta)), "ver");
                at = Files.size(partFile(id));
            }
        } catch (IOException | RuntimeException e) {
            at = 0;
        }
        if (at == 0) ver = null;
        long from = at;
        Conn c = transfer;
        fetchAsked = true;
        c.lastFile = now();
        if (from > 0) event("file-resume", "id", id, "at", from);
        c.request(obj("t", "file.get", "e", id, "at", from, "ver", ver), a -> {
            boolean mineStill = sync == s && fetchAsked && id.equals(fetchId);
            if (mineStill) fetchAsked = false;
            String e = err(a);
            if (e == null && !mineStill) {
                c.send(obj("t", "file.cancel", "n", num(a, "n")));
                return;
            }
            if (!mineStill || a == null && c != transfer) return;
            if (e == null) begin(s, c, id, a, from);
            else if (e.equals("changed")) {
                dropPart(id);
                again(s, id, e);
            } else if (e.equals("busy") || e.equals("no_answer")) again(s, id, e);
            else {
                fail(s, id, e);
                fetchId = null;
                kick();
            }
        });
    }

    void again(Sync s, String id, String why) {
        event("file-again", "id", id, "why", why);
        if (++fetchTries >= 2) {
            fail(s, id, why);
            fetchId = null;
        }
        kick();
    }

    void fail(Sync s, String id, String why) {
        s.failed++;
        if (why.equals("space")) s.full = true;
        Song x = theirs.get(id);
        event("file-failed", "id", id, "code", why, "song", x == null ? null : clean(x.label(), 200));
    }

    void begin(Sync s, Conn c, String id, Map<String, Object> a, long from) {
        Song x = theirs.get(id);
        long n = -1;
        String no;
        Receiving r = new Receiving();
        try {
            n = num(a, "n");
            r.size = num(a, "size");
            r.ext = str(a, "ext");
            r.ver = str(a, "ver");
            r.base = safeName(str(a, "name"));
            no = !ALL_EXTS.contains(r.ext) || !r.ext.equals(x.ext) ? "bad" : r.size < from || r.size > BIGGEST || x.size > 0 && r.size > x.size + x.size / 10 ? "bad"
                    : free() - (r.size - from) < RESERVE ? "space" : null;
        } catch (Bad e) {
            no = "bad";
        }
        event("file-begin", "id", id, "n", n, "size", r.size, "at", from, "ext", clean(String.valueOf(r.ext), 20), "name", clean(str(a, "name", ""), 200), "refused", no);
        if (no == null) {
            r.conn = c;
            r.id = id;
            r.n = n;
            r.begin = now();
            r.part = partFile(id);
            r.sha = sha();
            r.got = from;
            try {
                if (from > 0)
                    try (InputStream in = Files.newInputStream(r.part)) {
                        byte[] b = new byte[1 << 16];
                        for (int k; (k = in.read(b)) > 0; ) r.sha.update(b, 0, k);
                    }
                save("parts/" + r.part.getFileName() + ".json", obj("ver", r.ver));
                r.out = new FileOutputStream(r.part.toFile(), from > 0);
                receiving = r;
                return;
            } catch (IOException e) {
                event("file-not-written", "why", e.toString());
                no = "space";
            }
        }
        c.send(obj("t", "file.cancel", "n", n));
        dropPart(id);
        fail(s, id, no);
        fetchId = null;
        kick();
    }

    void closePart(Receiving r) {
        receiving = null;
        try {
            r.out.close();
        } catch (IOException e) {
            event("file-not-written", "why", e.toString());
        }
    }

    void giveUp(Receiving r, boolean keepPart, String why) {
        r.conn.send(obj("t", "file.cancel", "n", r.n));
        closePart(r);
        if (!keepPart) dropPart(r.id);
        event("file-given-up", "id", r.id, "why", why);
    }

    void fileBytes(Conn c, byte[] b) {
        Receiving r = receiving;
        long n = ByteBuffer.wrap(b).getInt() & 0xffffffffL;
        if (r == null || r.conn != c || r.n != n) return;
        int len = b.length - 4;
        c.lastFile = now();
        if (r.got + len > r.size) {
            giveUp(r, false, "longer than said");
            fail(sync, r.id, "bad");
            fetchId = null;
            kick();
            return;
        }
        try {
            r.out.write(b, 4, len);
        } catch (IOException e) {
            giveUp(r, false, e.toString());
            fail(sync, r.id, "space");
            fetchId = null;
            kick();
            return;
        }
        r.sha.update(b, 4, len);
        r.got += len;
        progress(sync, r, false);
    }

    void progress(Sync s, Receiving r, boolean force) {
        if (!force && now() - s.lastProgress < 500 || control == null) return;
        s.lastProgress = now();
        Song x = r == null ? null : theirs.get(r.id);
        control.send(obj("t", "sync.progress", "done", s.copied.size(), "failed", s.failed, "total", s.ids.size(), "bytes", s.bytes + (r == null ? 0 : r.got),
                "of", s.of, "title", x == null ? "" : x.title));
        event("progress", "done", s.copied.size(), "failed", s.failed, "total", s.ids.size(), "bytes", s.bytes + (r == null ? 0 : r.got), "of", s.of);
    }

    void fileEnd(Conn c, Map<String, Object> m) {
        Receiving r = receiving;
        if (r == null || r.conn != c || r.n != num(m, "n")) return;
        String said = str(m, "sha256", "");
        closePart(r);
        c.lastFile = now();
        Sync s = sync;
        if (r.got != r.size || !HEX.formatHex(r.sha.digest()).equals(said)) {
            dropPart(r.id);
            event("file-wrong", "id", r.id, "why", r.got != r.size ? "size" : "sha256");
            again(s, r.id, "changed");
            return;
        }
        try {
            Path folder = music.resolve("AudioForge Sync"), to;
            Files.createDirectories(folder);
            for (int i = 1; ; i++) {
                to = folder.resolve(r.base + (i == 1 ? "" : " (" + i + ")") + "." + r.ext);
                try {
                    Files.createFile(to);
                    break;
                } catch (FileAlreadyExistsException e) {
                    if (i > 9999) throw e;
                }
            }
            Files.move(r.part, to, StandardCopyOption.REPLACE_EXISTING);
            dropPart(r.id);
            String rel = music.relativize(to).toString().replace('\\', '/');
            s.copied.put(r.id, idOf(rel));
            s.bytes += r.size;
            event("file-copied", "id", r.id, "new", idOf(rel), "size", r.size, "ms", now() - r.begin, "file", rel);
        } catch (IOException | InvalidPathException e) {
            event("file-not-written", "why", e.toString());
            fail(s, r.id, "bad");
        }
        fetchId = null;
        kick();
    }

    void fileError(Conn c, Map<String, Object> m) {
        Receiving r = receiving;
        if (r == null || r.conn != c) return;
        // The answer to file.get came already, so this is the sender giving up after file.begin.
        closePart(r);
        dropPart(r.id);
        again(sync, r.id, err(m));
    }

    void transferLost() {
        fetchAsked = false;
        if (receiving != null) {
            Receiving r = receiving;
            closePart(r);
            event("file-interrupted", "id", r.id, "at", r.got);
            if (r.got > 0) fetchLost = 0;
        }
        if (sync == null || fetchId == null) return;
        if (control != null && ++fetchLost > 5) {
            fail(sync, fetchId, "no_answer");
            fetchId = null;
        }
        later(500, this::kick);
    }

    void partFinished(Sync s) {
        s.fetching = false;
        s.partDone = true;
        s.copied.forEach((e, n) -> storePair(n, e));
        if (!s.copied.isEmpty()) {
            save("pairs.json", storedPairs);
            scan();
        }
        progress(s, null, true);
        event("part-done", "copied", s.copied.size(), "failed", s.failed);
        sendPairsAndDone(s);
        bothDone(s);
    }

    static final Pattern RESERVED = Pattern.compile("(?i)(con|prn|aux|nul|com[1-9¹²³]|lpt[1-9¹²³])(\\..*)?");

    static String safeName(String s) {
        StringBuilder b = new StringBuilder();
        s.codePoints().filter(c -> "\\/:*?\"<>|".indexOf(c) < 0 && !Character.isISOControl(c) && Character.getType(c) != Character.SURROGATE)
                .forEach(b::appendCodePoint);
        String r = trimName(b.toString());
        r = cut(r, 120);
        while (utf8(r).length > 200) r = r.substring(0, r.offsetByCodePoints(r.length(), -1));
        r = trimName(r);
        if (r.isEmpty()) return "Song";
        return RESERVED.matcher(r).matches() ? "_" + r : r;
    }

    static String trimName(String s) {
        int a = 0, b = s.length();
        while (a < b && ". ".indexOf(s.charAt(a)) >= 0) a++;
        while (b > a && ". ".indexOf(s.charAt(b - 1)) >= 0) b--;
        return s.substring(a, b);
    }

    // ---------------------------------------------------------------- Sending files

    static final class Sending {
        long n;
        volatile boolean cancelled;
    }

    void fileGet(Conn c, Map<String, Object> m) {
        Song s = mine.get(str(m, "e"));
        long at = num(m, "at", 0);
        String ver = str(m, "ver", null);
        c.lastFile = now();
        if (at < 0 || at > 0 && ver == null) throw new Bad("at");
        if (s == null || s.hidden || !Files.isRegularFile(s.path)) {
            c.error(m, "not_found");
            return;
        }
        if (c.sending != null) {
            c.error(m, "busy");
            return;
        }
        long size, time;
        try {
            size = Files.size(s.path);
            time = Files.getLastModifiedTime(s.path).toMillis();
        } catch (IOException e) {
            c.error(m, "not_found");
            return;
        }
        String now = size + "-" + time;
        if (ver != null && !ver.equals(now)) {
            c.error(m, "changed");
            return;
        }
        if (at > size) throw new Bad("at");
        Sending x = new Sending();
        x.n = c.nextTransfer++;
        c.sending = x;
        String name = bad.contains("name") ? "../../../evil/..\\..\\CON" : !s.titleTag ? s.path.getFileName().toString().replaceFirst("\\.[^.]*$", "") : s.label();
        c.answer(m, "t", "file.begin", "n", x.n, "size", size, "ver", now, "ext", bad.contains("ext") ? "exe" : s.ext, "name", name);
        event("file-send", "id", s.e, "n", x.n, "at", at, "size", size, "song", clean(s.label(), 200));
        long re = num(m, "id");
        Thread.startVirtualThread(() -> sendFile(c, x, s.path, at, size, time, re));
    }

    void sendFile(Conn c, Sending x, Path p, long at, long size, long time, long re) {
        String error = null;
        MessageDigest d = sha();
        try (InputStream in = Files.newInputStream(p)) {
            byte[] b = new byte[throttle > 0 ? 16 << 10 : DATA_MAX];
            long pos = 0, start = now(), sent = 0;
            while (pos < size && !x.cancelled) {
                int want = (int) Math.min(b.length, (pos < at ? at : size) - pos);
                int k = in.readNBytes(b, 0, want);
                if (k < want) {
                    error = "changed";
                    break;
                }
                d.update(b, 0, k);
                pos += k;
                if (pos <= at) continue;
                send(c, x, b, k);
                sent += k;
                if (throttle > 0) {
                    long wait = sent * 1000 / (throttle << 10) - (now() - start);
                    if (wait > 0) Thread.sleep(wait);
                }
            }
            if (error == null && !x.cancelled && (Files.size(p) != size || Files.getLastModifiedTime(p).toMillis() != time)) error = "changed";
            if (error == null && !x.cancelled && bad.contains("long")) {
                event("bad-sent", "kind", "long");
                for (int i = 0; i < 8; i++) send(c, x, new byte[DATA_MAX], DATA_MAX);
            }
        } catch (IOException e) {
            error = "not_found";
        } catch (InterruptedException e) {
            return;
        }
        synchronized (this) {
            if (x.cancelled || c.closed) return;
            c.sending = null;
            c.lastFile = now();
            if (error != null) c.send(obj("t", "error", "re", re, "code", error));
            else {
                byte[] h = d.digest();
                if (bad.contains("sha")) h[0] ^= 1;
                c.send(obj("t", "file.end", "n", x.n, "sha256", HEX.formatHex(h)));
                event("file-sent", "n", x.n);
            }
        }
    }

    static void send(Conn c, Sending x, byte[] b, int k) throws InterruptedException {
        byte[] f = frame(2, ByteBuffer.allocate(4 + k).putInt((int) x.n).put(b, 0, k).array());
        c.room.acquire(f.length);
        if (!x.cancelled) c.queue.add(new Out(f, 0));
        else c.room.release(f.length);
        c.lastFile = now();
    }

    // ---------------------------------------------------------------- Playlists and Loved (section 7.4)

    static final int LIST_PAGE = 20000, LIST_BYTES = 900 << 10;

    /** Ids are counted in order: loved first, then each playlist. "from" and "next" are places in that row. */
    Map<String, Object> listsPage(long from) {
        List<String> l = new ArrayList<>();
        List<Object> p = new ArrayList<>();
        long[] at = {0, 0, 0};  // place, ids taken, bytes
        boolean[] full = {false};
        java.util.function.Predicate<String> take = rel -> {
            if (full[0] || at[0]++ < from) return false;
            if (at[1] >= LIST_PAGE || at[2] > LIST_BYTES) {
                full[0] = true;
                at[0]--;
                return false;
            }
            at[1]++;
            at[2] += 35;
            return true;
        };
        for (String rel : loved) if (mine.containsKey(idOf(rel)) && take.test(rel)) l.add(idOf(rel));
        for (Map<String, Object> x : playlists) {
            if (full[0]) break;
            List<String> ids = new ArrayList<>();
            boolean started = at[0] >= from;
            boolean any = false;
            for (Object rel : list(x, "songs"))
                if (mine.containsKey(idOf((String) rel))) {
                    any = true;
                    if (take.test((String) rel)) ids.add(idOf((String) rel));
                }
            if (!ids.isEmpty() || !any && started) {
                String n = cut(str(x, "name", ""), 500);
                at[2] += utf8(n).length * 2L + 40;
                p.add(obj("name", n, "songs", ids));
            }
        }
        return obj("loved", l, "playlists", p, "next", full[0] ? from + at[1] : null);
    }

    void listsGet(Conn c, Map<String, Object> m) {
        long from = num(m, "from", 0);
        if (from < 0) throw new Bad("from");
        Map<String, Object> p = listsPage(from);
        c.answer(m, "t", "lists", "loved", p.get("loved"), "playlists", p.get("playlists"), "next", p.get("next"));
    }

    void putLists(Sync s, long from) {
        Map<String, Object> p = listsPage(from);
        control.request(obj("t", "lists.put", "loved", p.get("loved"), "playlists", p.get("playlists"), "more", p.containsKey("next") ? true : null), a -> {
            if (sync != s || a == null && control == null) return;
            if (err(a) != null) {
                event("lists-failed", "code", err(a));
                finishSync(s);
            } else if (p.containsKey("next")) putLists(s, num(p, "next"));
            else getLists(s, 0, new ArrayList<>(), new ArrayList<>());
        });
    }

    void getLists(Sync s, long from, List<String> l, List<Map<String, Object>> p) {
        control.request(obj("t", "lists.get", "from", from == 0 ? null : from), a -> {
            if (sync != s || a == null && control == null) return;
            if (err(a) != null) event("lists-failed", "code", err(a));
            else {
                readLists(a, l, p);
                long next = num(a, "next", -1);
                if (next > from) {
                    getLists(s, next, l, p);
                    return;
                }
                mergeLists(l, p);
            }
            finishSync(s);
        });
    }

    static void readLists(Map<String, Object> m, List<String> l, List<Map<String, Object>> p) {
        List<String> loved = ids(m, "loved", LIST_PAGE);
        List<Map<String, Object>> got = new ArrayList<>();
        int n = loved.size();
        for (Object o : list(m, "playlists")) {
            if (!(o instanceof Map)) throw new Bad("playlists");
            Map<String, Object> x = cast(o);
            str(x, "name");
            n += ids(x, "songs", LIST_PAGE).size();
            got.add(x);
        }
        if (n > LIST_PAGE || l.size() + p.size() > 1_000_000) throw new Bad("too many ids");
        l.addAll(loved);
        p.addAll(got);
    }

    final List<String> putLoved = new ArrayList<>();
    final List<Map<String, Object>> putPlaylists = new ArrayList<>();

    void listsPut(Conn c, Map<String, Object> m) {
        readLists(m, putLoved, putPlaylists);
        if (is(m, "more")) {
            c.answer(m);
            return;
        }
        List<String> l = new ArrayList<>(putLoved);
        List<Map<String, Object>> p = new ArrayList<>(putPlaylists);
        putLoved.clear();
        putPlaylists.clear();
        // The songs just copied are in the new list of the other side, which may still be on its way.
        Consumer<Boolean> merge = ok -> {
            mergeLists(l, p);
            c.answer(m);
        };
        if (libReading || libOld || remote == null) readLib(merge);
        else merge.accept(true);
    }

    static String key(String playlist) { return strip(playlist).toLowerCase(Locale.ROOT); }

    void mergeLists(List<String> theirLoved, List<Map<String, Object>> theirPlaylists) {
        Map<String, String> to = toMine();
        int lovedNew = 0, lovedNot = 0, made = 0, added = 0;
        for (String e : theirLoved) {
            Song s = mine.get(to.getOrDefault(e, ""));
            if (s == null) lovedNot++;
            else if (loved.add(s.rel)) lovedNew++;
        }
        for (Map<String, Object> p : theirPlaylists) {
            String n = clean(str(p, "name"), 500);
            Map<String, Object> have = playlists.stream().filter(x -> key(str(x, "name", "")).equals(key(n))).findFirst().orElse(null);
            if (have == null) {
                have = obj("name", n, "songs", new ArrayList<>());
                playlists.add(have);
                made++;
            }
            int not = 0;
            List<Object> into = list(have, "songs");
            Set<Object> in = new HashSet<>(into);
            for (Object e : list(p, "songs")) {
                Song s = mine.get(to.getOrDefault((String) e, ""));
                if (s == null) not++;
                else if (in.add(s.rel)) {
                    into.add(s.rel);
                    added++;
                }
            }
            if (not > 0) event("not-here", "playlist", n, "songs", not);
        }
        if (lovedNot > 0) event("not-here", "playlist", "Loved", "songs", lovedNot);
        event("lists-merged", "loved-added", lovedNew, "playlists-made", made, "songs-added", added);
        if (lovedNew + made + added == 0) return;
        saveLists();
        scan();
    }

    // ---------------------------------------------------------------- Player (section 9)

    static final long UNKNOWN_LENGTH = 180_000;

    /** Plays nothing: it only counts. */
    static final class Player {
        List<String> queue = new ArrayList<>();
        int index;
        boolean playing;
        long pos, since = now();
        int volume = 80;
        String shuffle = "off", repeat = "off";

        String current() { return index >= 0 && index < queue.size() ? queue.get(index) : null; }

        /** "since" may lie ahead: then the song waits for that moment. */
        long at() { return playing ? pos + Math.max(0, now() - since) : pos; }

        void set(long pos, boolean playing) {
            this.pos = pos;
            this.playing = playing;
            since = now();
        }
    }

    final Player me = new Player();
    String group = "none";
    boolean groupAsked;
    /** The own list while this device follows: queue, index, position. */
    List<String> keptQueue;
    int keptIndex;
    long keptPos, offset;
    boolean finishThenStop, interrupted;
    /** What the leader plays, also while this device is interrupted. */
    String leadSong;
    long leadPos, leadSince;
    boolean leadPlaying;
    Map<String, Object> remoteState;
    long remoteStateAt, lastState;

    long length(String e) {
        Song s = e == null ? null : mine.get(e);
        return s == null || s.durMs == 0 ? UNKNOWN_LENGTH : s.durMs;
    }

    void sendState() {
        lastState = now();
        Conn c = control;
        String e = me.current();
        Song s = e == null ? null : mine.get(e);
        if (c == null || !can("player")) return;
        c.send(obj("t", "player.state", "seq", ++c.seqOut, "playing", me.playing, "e", s == null ? null : e, "title", s == null ? "" : s.title,
                "artist", s == null ? "" : s.artist, "durMs", s == null ? 0 : s.durMs, "posMs", me.at(), "at", now(), "volume", me.volume,
                "shuffle", me.shuffle, "repeat", me.repeat, "next", me.index + 1 < me.queue.size() || me.repeat.equals("all"), "prev", me.index > 0,
                "live", false, "rate", 1.0, "group", group));
    }

    void showState() {
        Song s = me.current() == null ? null : mine.get(me.current());
        event("player", "playing", me.playing, "id", s == null ? null : s.e, "song", s == null ? null : clean(s.label(), 200), "pos", me.at(), "volume", me.volume,
                "queue", me.queue.size(), "index", me.index, "shuffle", me.shuffle, "repeat", me.repeat, "group", group);
    }

    /** After every change of the own player. "moved" is true for a new song, a seek and a resume. */
    void changed(boolean moved) {
        if (group.equals("leader")) {
            if (me.playing && moved) groupPlay();
            else if (!me.playing) control.send(obj("t", "group.pause", "posMs", me.at()));
        }
        showState();
        sendState();
    }

    void otherState(Conn c, Map<String, Object> m) {
        long seq = num(m, "seq");
        if (seq < c.seqIn) return;
        c.seqIn = seq;
        long pos = num(m, "posMs", 0), volume = num(m, "volume", 0);
        if (pos < 0 || volume < 0 || volume > 200) throw new Bad("posMs or volume");
        remoteState = m;
        remoteStateAt = now();
        event("other-player", "seq", seq, "playing", is(m, "playing"), "id", clean(str(m, "e", ""), 32), "title", clean(str(m, "title", ""), 200), "pos", pos,
                "volume", volume, "shuffle", clean(str(m, "shuffle", ""), 10), "repeat", clean(str(m, "repeat", ""), 10), "group", clean(str(m, "group", ""), 10));
        if (group.equals("follower") && !interrupted && me.playing && is(m, "playing") && me.current() != null && now() > me.since
                && me.current().equals(toMine().get(str(m, "e", ""))) && Math.abs(pos - me.at()) > 2000) {
            event("corrected", "from", me.at(), "to", pos);
            me.set(Math.min(pos, length(me.current())), true);
            sendState();
        }
    }

    long remotePos() {
        if (remoteState == null) return 0;
        return num(remoteState, "posMs", 0) + (is(remoteState, "playing") ? now() - remoteStateAt : 0);
    }

    /** Null when done, otherwise the error code. */
    String local(String what, Map<String, Object> m) {
        switch (what) {
            case "play" -> {
                if (group.equals("follower")) {
                    if (interrupted && leadSong != null) {
                        interrupted = false;
                        me.queue = new ArrayList<>(List.of(leadSong));
                        me.index = 0;
                        me.set(leadPlaying ? leadPos + Math.max(0, now() - leadSince) : leadPos, leadPlaying);
                        changed(false);
                    }
                    return null;
                }
                if (me.current() == null) return "not_found";
                if (!me.playing) {
                    me.set(me.pos >= length(me.current()) ? 0 : me.pos, true);
                    changed(true);
                }
            }
            case "pause" -> {
                if (me.playing) {
                    me.set(me.at(), false);
                    changed(false);
                }
            }
            case "next" -> {
                if (me.queue.isEmpty()) return "not_found";
                if (me.index + 1 < me.queue.size()) me.index++;
                else if (me.repeat.equals("all")) me.index = 0;
                else return null;
                me.set(0, me.playing);
                changed(true);
            }
            case "prev" -> {
                if (me.queue.isEmpty()) return "not_found";
                if (me.at() < 3000 && me.index > 0) me.index--;
                me.set(0, me.playing);
                changed(true);
            }
            case "seek" -> {
                long p = num(m, "posMs");
                if (p < 0) return "bad";
                if (me.current() == null) return "not_found";
                me.set(Math.min(p, length(me.current())), me.playing);
                changed(true);
            }
            case "volume" -> {
                long v = num(m, "value");
                if (v < 0 || v > 200) return "bad";
                me.volume = (int) v;
                showState();
                sendState();
            }
            case "shuffle" -> {
                String v = str(m, "value");
                if (!Set.of("off", "random", "smart").contains(v)) return "bad";
                if (me.shuffle.equals("off") && !v.equals("off") && me.index + 1 < me.queue.size()) {
                    me.queue = new ArrayList<>(me.queue);
                    Collections.shuffle(me.queue.subList(me.index + 1, me.queue.size()));
                }
                me.shuffle = v;
                showState();
                sendState();
            }
            case "repeat" -> {
                String v = str(m, "value");
                if (!Set.of("off", "all", "one").contains(v)) return "bad";
                me.repeat = v;
                showState();
                sendState();
            }
            case "open" -> {
                List<String> l = ids(m, "songs", 5000);
                long i = num(m, "index", 0), p = num(m, "posMs", 0);
                if (l.isEmpty() || i < 0 || i >= l.size() || p < 0) return "bad";
                String e = l.get((int) i);
                if (!canPlay(e)) return "not_found";
                int before = (int) l.subList(0, (int) i).stream().filter(this::canPlay).count();
                me.queue = l.stream().filter(this::canPlay).collect(Collectors.toCollection(ArrayList::new));
                me.index = before;
                finishThenStop = false;
                me.set(Math.min(p, length(e)), !Boolean.FALSE.equals(m.get("play")));
                changed(true);
            }
            default -> {
                return "unknown";
            }
        }
        return null;
    }

    boolean canPlay(String e) {
        Song s = mine.get(e);
        return s != null && !s.hidden && Files.isRegularFile(s.path);
    }

    void playerDo(Conn c, Map<String, Object> m) {
        String what = str(m, "do");
        event("asked-to", "do", clean(what, 20), "value", m.get("value") instanceof String s ? clean(s, 20) : m.get("value"), "posMs", m.get("posMs"));
        if (!allow) {
            c.error(m, "denied");
            return;
        }
        if (what.equals("volume") && num(m, "value") > 100 && num(m, "value") <= 200) {
            m = new LinkedHashMap<>(m);
            m.put("value", 100L);
        }
        // The leader steers a follower with group.*, so of player.do only the volume makes sense.
        String e = group.equals("follower") && !what.equals("volume") ? "bad" : local(what, m);
        if (e == null) c.answer(m);
        else c.error(m, e);
    }

    void doThere(String what, Object... more) {
        if (control == null || !can("player")) {
            event("not-connected");
            return;
        }
        Map<String, Object> m = obj("t", "player.do", "do", what);
        m.putAll(obj(more));
        control.request(m, a -> event("other-did", "do", what, "code", err(a) == null ? "ok" : err(a), "text", err(a) == null ? null : text(err(a))));
    }

    // Play on (9.3)

    void playOn(String where, boolean copy) {
        if (where.equals(kind)) where = "me";
        else if (where.equals("pc") || where.equals("phone")) where = "other";
        switch (where) {
            case "other" -> playThere(copy);
            case "me" -> playHere();
            case "both" -> playBoth();
            default -> event("bad-command", "text", "playon phone|pc|both");
        }
    }

    void playThere(boolean copy) {
        String e = me.current();
        if (control == null || e == null) {
            event(control == null ? "not-connected" : "nothing-playing");
            return;
        }
        if (group.equals("leader")) endGroup(true);
        Map<String, String> to = toTheirs();
        if (!playsThere(e)) {
            if (copy) startSync(false, true, e, x -> playThere(false));
            else event("ask-copy", "id", e, "text", paired.name + " doesn't have this song. Copy it and play?", "command", "playon other copy");
            return;
        }
        List<String> l = new ArrayList<>();
        int index = 0;
        int from = me.queue.size() > 5000 ? me.index : 0;
        for (int i = from; i < me.queue.size() && l.size() < 5000; i++) {
            if (i == me.index) index = l.size();
            if (playsThere(me.queue.get(i))) l.add(to.get(me.queue.get(i)));
        }
        event("open-there", "songs", l.size(), "left-out", me.queue.size() - from - l.size());
        control.request(obj("t", "player.do", "do", "open", "songs", l, "index", index, "posMs", me.at(), "play", true), a -> {
            if (err(a) == null) {
                event("plays-there");
                local("pause", Map.of());
            } else event("play-there-failed", "code", err(a), "text", text(err(a)));
        });
    }

    boolean playsThere(String e) {
        String t = toTheirs().get(e);
        return t != null && theirs.containsKey(t) && !theirs.get(t).hidden;
    }

    void playHere() {
        if (!group.equals("none")) {
            boolean led = group.equals("leader");
            endGroup(true);
            if (!led) local("play", Map.of());
            return;
        }
        if (remoteState == null) {
            event("nothing-playing");
            return;
        }
        String e = toMine().get(str(remoteState, "e", ""));
        long pos = remotePos();
        if (e == null || !canPlay(e)) {
            event("no-such-song-here", "title", clean(str(remoteState, "title", ""), 200));
            return;
        }
        int i = me.queue.indexOf(e);
        if (i >= 0) me.index = i;
        else {
            me.queue = new ArrayList<>(List.of(e));
            me.index = 0;
        }
        me.set(Math.min(pos, length(e)), true);
        changed(true);
        doThere("pause");
    }

    // Both (9.4)

    void playBoth() {
        if (control == null || !can("both") || groupAsked || !group.equals("none")) {
            event("both-refused", "group", group, "connected", control != null);
            return;
        }
        groupAsked = true;
        control.request(obj("t", "group.start"), a -> {
            if (!groupAsked) return;
            if (err(a) != null) {
                groupAsked = false;
                event("both-failed", "code", err(a), "text", text(err(a)));
                return;
            }
            measure(5, Long.MAX_VALUE, 0);
        });
    }

    void measure(int left, long best, long bestOffset) {
        long sent = now();
        if (control == null) return;
        control.request(obj("t", "ping"), a -> {
            if (!groupAsked || a == null) {
                groupAsked = false;
                return;
            }
            long got = now(), trip = got - sent, o = num(a, "now") - (sent + got) / 2;
            boolean better = trip < best;
            if (left > 1) {
                measure(left - 1, better ? trip : best, better ? o : bestOffset);
                return;
            }
            offset = better ? o : bestOffset;
            groupAsked = false;
            group = "leader";
            event("both", "group", "leader", "offset", offset, "round-trip", Math.min(trip, best));
            changed(true);
        });
    }

    void groupPlay() {
        String e = me.current();
        String there = e != null && playsThere(e) ? toTheirs().get(e) : null;
        long ahead = 500;
        control.request(obj("t", "group.play", "e", there, "posMs", me.at() + ahead, "startAt", now() + offset + ahead), a -> {
            if (err(a) == null) event("other-plays-too", "id", there);
            else event("both-without-other", "code", err(a), "text", paired == null ? "" : paired.name + " doesn't have this one");
        });
    }

    void groupStart(Conn c, Map<String, Object> m) {
        num(m, "id");
        if (!allow) {
            c.error(m, "denied");
            return;
        }
        if (group.equals("leader") || groupAsked && pc) {
            c.error(m, "busy");
            return;
        }
        if (groupAsked) {
            event("both-yield", "text", "both started; the PC leads");
            groupAsked = false;
        }
        if (group.equals("none") && !finishThenStop) {
            keptQueue = me.queue;
            keptIndex = me.index;
            keptPos = me.at();
        }
        finishThenStop = false;
        interrupted = false;
        leadSong = null;
        me.queue = new ArrayList<>();
        me.index = 0;
        me.set(0, false);
        group = "follower";
        event("both", "group", "follower");
        c.answer(m);
        sendState();
    }

    void groupPlayed(Conn c, Map<String, Object> m) {
        long pos = num(m, "posMs"), start = num(m, "startAt"), ahead = start - now();
        if (pos < 0 || !group.equals("follower")) throw new Bad(pos < 0 ? "posMs" : "not a follower");
        String e = str(m, "e", null);
        // More than 5 seconds ahead is a wrong clock; waiting for it would look like silence.
        if (ahead > 5000) start = now();
        if (e == null || !canPlay(e)) {
            event("group-play", "song", null, "text", clean(paired.name, 40) + " plays a song that is not here");
            leadSong = null;
            me.queue = new ArrayList<>();
            me.set(0, false);
            c.error(m, "not_found");
            sendState();
            return;
        }
        leadSong = e;
        leadPos = pos;
        leadSince = start;
        leadPlaying = true;
        c.answer(m);
        event("group-play", "id", e, "song", clean(mine.get(e).label(), 200), "pos", pos, "in-ms", ahead, "interrupted", interrupted);
        if (interrupted) return;
        me.queue = new ArrayList<>(List.of(e));
        me.index = 0;
        me.pos = pos;
        me.since = start;
        me.playing = true;
        changed(false);
    }

    void groupPaused(Map<String, Object> m) {
        long pos = num(m, "posMs");
        if (!group.equals("follower") || pos < 0) throw new Bad("posMs");
        leadPlaying = false;
        leadPos = pos;
        event("group-pause", "pos", pos);
        if (interrupted) return;
        me.set(pos, false);
        changed(false);
    }

    void groupStopped() {
        event("group-stop", "from", "other");
        endGroup(false);
    }

    void endGroup(boolean tell) {
        if (group.equals("none")) return;
        if (tell && control != null) control.send(obj("t", "group.stop"));
        boolean followed = group.equals("follower");
        group = "none";
        event("both", "group", "none");
        if (followed) ownListBack();
        else changed(false);
    }

    void ownListBack() {
        finishThenStop = false;
        interrupted = false;
        me.queue = keptQueue;
        me.index = keptIndex;
        me.set(keptPos, false);
        changed(false);
    }

    void groupLost() {
        groupAsked = false;
        if (group.equals("none")) return;
        boolean followed = group.equals("follower");
        group = "none";
        event("both", "group", "none", "why", "connection lost");
        if (!followed) return;
        if (me.playing) finishThenStop = true;
        else ownListBack();
    }

    /** The end of a song. */
    void playerTick() {
        String e = me.current();
        if (!me.playing || e == null || me.at() < length(e)) return;
        if (finishThenStop) {
            ownListBack();
            return;
        }
        if (group.equals("follower")) {
            me.set(length(e), false);
            event("waits-for-leader");
            sendState();
            return;
        }
        if (me.repeat.equals("one")) me.set(0, true);
        else if (me.index + 1 < me.queue.size()) {
            me.index++;
            me.set(0, true);
        } else if (me.repeat.equals("all")) {
            me.index = 0;
            me.set(0, true);
        } else {
            me.set(length(e), false);
            changed(false);
            return;
        }
        changed(true);
    }

    // Covers

    void artGet(Conn c, Map<String, Object> m) {
        Song s = mine.get(str(m, "e"));
        byte[] j = null;
        if (s != null) {
            byte[] raw = Tags.read(s.path, s.ext, true).cover;
            if (raw != null) j = jpeg(raw);
        }
        if (j == null) c.error(m, "not_found");
        else c.answer(m, "t", "art", "jpeg", Base64.getEncoder().encodeToString(j));
    }

    static byte[] jpeg(byte[] raw) {
        try {
            java.awt.image.BufferedImage in = javax.imageio.ImageIO.read(new ByteArrayInputStream(raw));
            if (in == null) return null;
            double f = Math.min(1, 512.0 / Math.max(in.getWidth(), in.getHeight()));
            int w = Math.max(1, (int) (in.getWidth() * f)), h = Math.max(1, (int) (in.getHeight() * f));
            java.awt.image.BufferedImage out = new java.awt.image.BufferedImage(w, h, java.awt.image.BufferedImage.TYPE_INT_RGB);
            out.createGraphics().drawImage(in.getScaledInstance(w, h, java.awt.Image.SCALE_SMOOTH), 0, 0, null);
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            javax.imageio.ImageIO.write(out, "jpeg", o);
            return o.size() <= 300_000 ? o.toByteArray() : null;
        } catch (IOException | RuntimeException e) {
            return null;
        }
    }

    /** Width and height from the JPEG header, or null. */
    static int[] jpegSize(byte[] b) {
        if (b.length < 4 || b[0] != (byte) 0xff || b[1] != (byte) 0xd8) return null;
        for (int i = 2; i + 9 < b.length; ) {
            if (b[i] != (byte) 0xff) return null;
            int t = b[i + 1] & 255;
            if (t == 0xff) {
                i++;
                continue;
            }
            if (t >= 0xc0 && t <= 0xcf && t != 0xc4 && t != 0xc8 && t != 0xcc)
                return new int[]{(b[i + 7] & 255) << 8 | b[i + 8] & 255, (b[i + 5] & 255) << 8 | b[i + 6] & 255};
            i += 2 + ((b[i + 2] & 255) << 8 | b[i + 3] & 255);
        }
        return null;
    }

    void askArt(String e) {
        control.request(obj("t", "art.get", "e", e), a -> {
            if (err(a) != null) {
                event("art", "id", e, "code", err(a));
                return;
            }
            byte[] j;
            try {
                j = Base64.getDecoder().decode(str(a, "jpeg"));
            } catch (IllegalArgumentException x) {
                throw new Bad("jpeg");
            }
            int[] z = jpegSize(j);
            boolean ok = z != null && z[0] <= 1024 && z[1] <= 1024 && j.length <= 300 << 10;
            event("art", "id", e, "bytes", j.length, "width", z == null ? null : z[0], "height", z == null ? null : z[1], "used", ok);
        });
    }

    // ---------------------------------------------------------------- Clockwork

    final ScheduledExecutorService timer = Executors.newScheduledThreadPool(2, r -> {
        Thread t = new Thread(r, "timer");
        t.setDaemon(true);
        return t;
    });

    void later(long ms, Runnable r) {
        timer.schedule(() -> {
            synchronized (this) {
                try {
                    r.run();
                } catch (RuntimeException e) {
                    e.printStackTrace();
                }
            }
        }, ms, TimeUnit.MILLISECONDS);
    }

    synchronized void tick() {
        try {
            long t = now();
            for (Conn c : new ArrayList<>(conns)) {
                if (c.finishing && t > c.finishBy || !c.known && t - c.born > 30000) {
                    c.cut();
                    continue;
                }
                List<Waiting> late = new ArrayList<>();
                c.waiting.values().removeIf(w -> w.until < t && late.add(w));
                for (Waiting w : late) {
                    event("no-answer", "to", w.what);
                    w.then.accept(null);
                }
                if (c.known && c.helloGot && t - Math.max(c.lastSent, c.born) >= 10000 && c.queue.isEmpty()) {
                    c.lastSent = t;
                    c.request(obj("t", "ping"), a -> { });
                }
            }
            if (code != null && t >= code.until) {
                event("code-ended");
                newCode();
            }
            if (!pc && paired != null && control == null && !connecting && t >= nextTry && code == null) {
                connecting = true;
                Thread.startVirtualThread(this::connectControl);
            }
            if (!pc && transfer != null && t - transfer.lastFile > 60000) {
                event("transfer-idle");
                transfer.finish();
            }
            if (pc && pairedAt != 0 && t - pairedAt > 15000) {
                pairedAt = 0;
                if (control == null) event("firewall", "text", "Windows Firewall may be blocking Dusktune");
            }
            if (sync != null && sync.lostAt != 0 && t - sync.lostAt > 600_000) endSync("connection lost for 10 minutes");
            if (changedWaiting && t - lastChangedSent >= 5000) {
                changedWaiting = false;
                lastChangedSent = t;
                if (control != null) control.send(obj("t", "lib.changed", "rev", rev));
            }
            playerTick();
            if (me.playing && t - lastState >= 10000) sendState();
        } catch (RuntimeException e) {
            e.printStackTrace();
        }
    }

    synchronized void watchFolder() {
        if (sync != null || folderNow().equals(folderSeen)) return;
        loadLists();
        scan();
    }

    // ---------------------------------------------------------------- Commands

    KeyStore keys, wrongKeys;

    void run() throws Exception {
        keys = keyStore("identity.p12");
        tls = context(keys);
        myFp = sha256(((X509Certificate) keys.getCertificate("af")).getEncoded());
        if (bad.contains("cert")) {
            wrongKeys = keyStore("wrong.p12");
            tlsWrong = context(wrongKeys);
        }
        Path secret = data.resolve("device.secret");
        if (!Files.exists(secret)) Files.write(secret, random(32));
        deviceSecret = Files.readAllBytes(secret);
        loadState();
        loadLists();
        try (var l = Files.list(data.resolve("parts"))) {
            for (Path p : (Iterable<Path>) l::iterator)
                if (System.currentTimeMillis() - Files.getLastModifiedTime(p).toMillis() > 7L * 24 * 3600 * 1000) Files.delete(p);
        }
        scan();
        event("start", "kind", kind, "name", name, "key", HEX.formatHex(myFp).substring(0, 8), "fingerprint", HEX.formatHex(myFp), "songs", songs.size(),
                "paired", paired == null ? "no" : paired.name, "bad", bad.isEmpty() ? null : String.join(",", bad));
        if (pc) startListening();
        if (!opt.containsKey("no-udp")) Thread.startVirtualThread(this::answerAsks);
        timer.scheduleAtFixedRate(this::tick, 50, 50, TimeUnit.MILLISECONDS);
        timer.scheduleWithFixedDelay(this::watchFolder, 5, 5, TimeUnit.SECONDS);
        int at = Integer.parseInt(opt.getOrDefault("control", "45999"));
        if (at > 0) {
            ServerSocket s = new ServerSocket(at, 5, InetAddress.getByName("127.0.0.1"));
            Thread t = new Thread(() -> commandPort(s), "commands");
            t.start();
            event("commands", "port", at);
        }
        BufferedReader in = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.UTF_8));
        for (String line; (line = in.readLine()) != null; ) command(line);
        // Without the port nobody could give a command any more.
        if (at <= 0) command("quit");
    }

    void commandPort(ServerSocket s) {
        while (true) {
            try {
                Socket c = s.accept();
                Thread.startVirtualThread(() -> {
                    PrintWriter w = null;
                    try (c) {
                        w = new PrintWriter(new OutputStreamWriter(c.getOutputStream(), StandardCharsets.UTF_8), true);
                        watchers.add(w);
                        BufferedReader in = new BufferedReader(new InputStreamReader(c.getInputStream(), StandardCharsets.UTF_8));
                        for (String line; (line = in.readLine()) != null; ) command(line);
                    } catch (IOException e) {
                        // The script went away.
                    } finally {
                        if (w != null) watchers.remove(w);
                    }
                });
            } catch (IOException e) {
                event("commands-failed", "why", e.toString());
                return;
            }
        }
    }

    void command(String line) {
        line = line.strip().replace("\ufeff", "");
        if (line.isEmpty()) return;
        String[] w = line.split("\\s+", 2);
        String rest = w.length > 1 ? w[1].strip() : "";
        try {
            command(w[0].toLowerCase(Locale.ROOT), rest);
        } catch (Bad | NumberFormatException | IndexOutOfBoundsException e) {
            event("bad-command", "line", line, "why", String.valueOf(e.getMessage()));
        } catch (IOException e) {
            event("command-failed", "line", line, "why", e.toString());
        }
    }

    static final Set<String> PLAYER = Set.of("play", "pause", "next", "prev", "seek", "volume", "shuffle", "repeat", "open");

    void command(String what, String rest) throws IOException {
        switch (what) {
            case "show" -> show();
            case "hide" -> hide();
            case "join" -> {
                if (rest.startsWith("AFSYNC:") || rest.contains(":") && !rest.contains(" ")) Thread.startVirtualThread(() -> joinQr(rest));
                else {
                    // The code itself may hold spaces, so the address or name comes after a comma or as the last word with ":".
                    Matcher m = Pattern.compile("([^,]*?)\\s*(?:,\\s*(.+)|\\s([\\d.]+:\\d+))?").matcher(rest);
                    if (!m.matches()) throw new Bad("join <code>[, <name>] or join <code> <address:port> or join <qr>");
                    String more = m.group(2) != null ? m.group(2) : m.group(3);
                    Thread.startVirtualThread(() -> {
                        try {
                            joinCode(m.group(1), more);
                        } catch (IOException e) {
                            joinFailed(e.getMessage());
                        }
                    });
                }
            }
            case "find" -> Thread.startVirtualThread(() -> {
                try {
                    List<Answer> l = find(x -> false);
                    for (Answer a : l) event("found", "address", a.from.getHostAddress(), "port", a.port, "kind", clean(a.kind, 10), "name", a.name, "key", a.key, "pairing", a.pairing);
                    event("find-end", "count", l.size());
                } catch (IOException e) {
                    event("find-end", "why", e.toString());
                }
            });
            case "drop" -> {
                List<Conn> l;
                synchronized (this) {
                    if (!rest.isEmpty()) refuseUntil = now() + Long.parseLong(rest) * 1000;
                    l = new ArrayList<>(conns);
                }
                event("drop", "connections", l.size());
                l.forEach(Conn::cut);
            }
            case "quit" -> {
                event("quit");
                System.exit(0);
            }
            default -> {
                synchronized (this) {
                    locked(what, rest);
                }
            }
        }
    }

    void locked(String what, String rest) {
        switch (what) {
            case "status" -> {
                event("status", "kind", kind, "name", name, "paired", paired == null ? "no" : paired.name, "connected", control != null, "transfer", transfer != null,
                        "songs", songs.size(), "rev", rev, "other-songs", remote == null ? null : remote.size(), "loved", loved.size(), "playlists", playlists.size(),
                        "sync", sync == null ? "none" : sync.phase, "code", code != null, "allow", allow, "bad", String.join(",", bad));
                showState();
            }
            case "lib" -> {
                boolean other = rest.equals("other");
                if (!other) scan();
                List<Song> l = shown(other);
                for (int i = 0; i < l.size(); i++) {
                    Song s = l.get(i);
                    event("song", "n", i + 1, "id", s.e, "title", clean(s.title, 200), "artist", clean(s.artist, 200), "durMs", s.durMs, "size", s.size, "ext", clean(s.ext, 10),
                            "loved", s.loved, "same", (other ? toMine() : toTheirs()).containsKey(s.e));
                }
                event("lib-end", "of", other ? "other" : "me", "songs", l.size());
            }
            case "lists" -> {
                event("loved", "songs", String.join(" | ", loved));
                for (Map<String, Object> p : playlists) event("playlist", "name", str(p, "name", ""), "count", list(p, "songs").size(), "songs", list(p, "songs").stream().map(Object::toString).collect(Collectors.joining(" | ")));
                event("lists-end");
            }
            case "sync" -> {
                if (rest.equals("end")) stopSync();
                else startSync(!rest.contains("nolists"), rest.contains("auto"), null, null);
            }
            case "copy" -> copy(rest);
            case "stop" -> stopSync();
            case "skip" -> {
                if (paired == null || !ID.matcher(rest).matches()) throw new Bad("skip <id>");
                skipped.computeIfAbsent(paired.fp, k -> new ArrayList<>()).add(rest);
                save("skipped.json", skipped);
                event("skipped", "id", rest);
            }
            case "me" -> player(false, rest);
            case "other" -> player(true, rest);
            case "playon" -> playOn(rest.split(" ")[0], rest.endsWith(" copy"));
            case "interrupt" -> {
                if (group.equals("follower")) interrupted = true;
                if (me.playing) {
                    me.set(me.at(), false);
                    if (group.equals("follower")) {
                        showState();
                        sendState();
                    } else changed(false);
                }
                event("interrupted");
            }
            case "drift" -> {
                me.set(Math.max(0, me.at() + Long.parseLong(rest)), me.playing);
                event("drifted", "pos", me.at());
            }
            case "art" -> {
                if (control == null) event("not-connected");
                else askArt(shown(true).get(Integer.parseInt(rest) - 1).e);
            }
            case "allow" -> {
                allow = !rest.equals("off");
                event("allow", "on", allow);
            }
            case "bad" -> {
                bad.removeIf(b -> !b.equals("cert"));
                if (!rest.isEmpty() && !rest.equals("off")) bad.addAll(List.of(rest.split(",")));
                event("bad", "kinds", String.join(",", bad));
            }
            case "delay" -> {
                delay = Long.parseLong(rest);
                event("delay", "ms", delay);
            }
            case "throttle" -> {
                throttle = Long.parseLong(rest);
                event("throttle", "kib-per-second", throttle);
            }
            case "forget" -> {
                if (paired == null) {
                    event("not-paired");
                    return;
                }
                event("forgot", "name", paired.name);
                sayBye();
                unpair();
            }
            default -> {
                if (!PLAYER.contains(what)) event("bad-command", "line", what);
                else if (group.equals("follower") && !what.equals("volume") && !(what.equals("play") && interrupted)) player(true, what + " " + rest);
                else player(false, what + " " + rest);
            }
        }
    }

    List<Song> shown(boolean other) { return (other ? remote == null ? List.<Song>of() : remote : songs).stream().filter(s -> !s.hidden).toList(); }

    void player(boolean other, String line) {
        String[] w = line.strip().split("\\s+", 2);
        String v = w.length > 1 ? w[1] : "";
        Map<String, Object> m = switch (w[0]) {
            case "seek" -> obj("posMs", Long.parseLong(v));
            case "volume" -> obj("value", Long.parseLong(v));
            case "shuffle", "repeat" -> obj("value", v);
            case "open" -> {
                List<String> l = shown(other).stream().map(s -> s.e).toList();
                int i = Integer.parseInt(v) - 1;
                if (i < 0 || i >= l.size()) throw new Bad("open <n>, see lib");
                int from = l.size() > 5000 ? i : 0;
                yield obj("songs", new ArrayList<>(l.subList(from, Math.min(l.size(), from + 5000))), "index", (long) (i - from), "posMs", 0L, "play", true);
            }
            default -> obj();
        };
        if (!PLAYER.contains(w[0])) throw new Bad("no such command");
        if (!other) {
            String e = local(w[0], m);
            if (e != null) event("did-nothing", "do", w[0], "code", e);
            return;
        }
        Object[] kv = new Object[m.size() * 2];
        int i = 0;
        for (Map.Entry<String, Object> e : m.entrySet()) {
            kv[i++] = e.getKey();
            kv[i++] = e.getValue();
        }
        doThere(w[0], kv);
    }
}
