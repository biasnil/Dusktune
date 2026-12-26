import java.io.*;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import java.util.regex.*;
import java.util.stream.Stream;

/** Two TestPc programs over loopback, one of them in the phone's role. Usage: java -cp out SelfTest [vectors file] */
public class SelfTest {
    static final Path ROOT = Path.of("selftest-data").toAbsolutePath();
    static int passed;

    static final class Proc implements AutoCloseable {
        final String who;
        final Process p;
        final List<String> lines = new ArrayList<>();
        int read;
        final PrintWriter in;

        Proc(String who, String... args) throws IOException {
            this.who = who;
            List<String> c = new ArrayList<>(List.of(Path.of(System.getProperty("java.home"), "bin", "java").toString(), "-cp",
                    System.getProperty("java.class.path"), "TestPc", "--allow-loopback", "--control", "0"));
            c.addAll(List.of(args));
            p = new ProcessBuilder(c).redirectErrorStream(true).start();
            in = new PrintWriter(new OutputStreamWriter(p.getOutputStream(), StandardCharsets.UTF_8), true);
            Thread t = new Thread(() -> {
                try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8));
                     PrintWriter log = new PrintWriter(Files.newBufferedWriter(ROOT.resolve("log.txt"), StandardOpenOption.CREATE, StandardOpenOption.APPEND), true)) {
                    for (String l; (l = r.readLine()) != null; ) {
                        log.println(who + "  " + l);
                        synchronized (lines) {
                            lines.add(l);
                            lines.notifyAll();
                        }
                    }
                } catch (IOException e) {
                    throw new UncheckedIOException(e);
                }
            });
            t.setDaemon(true);
            t.start();
            want("start ");
        }

        /** Sends a command; the next want() looks only at what comes after it. */
        Proc say(String s) {
            synchronized (lines) {
                read = lines.size();
            }
            in.println(s);
            return this;
        }

        Matcher want(String regex) { return want(regex, 20); }

        /** Waits for a line after the last one that was wanted. */
        Matcher want(String regex, int seconds) {
            Pattern x = Pattern.compile(regex);
            long until = System.currentTimeMillis() + seconds * 1000L;
            synchronized (lines) {
                while (true) {
                    while (read < lines.size()) {
                        Matcher m = x.matcher(lines.get(read++));
                        if (m.find()) return m;
                    }
                    long left = until - System.currentTimeMillis();
                    if (left <= 0 || !p.isAlive()) {
                        for (String l : lines.subList(Math.max(0, lines.size() - 25), lines.size())) System.out.println("   " + who + "  " + l);
                        throw new AssertionError(who + ": no line with " + regex);
                    }
                    try {
                        lines.wait(Math.min(left, 200));
                    } catch (InterruptedException e) {
                        throw new IllegalStateException(e);
                    }
                }
            }
        }

        Proc mark() {
            synchronized (lines) {
                read = lines.size();
            }
            return this;
        }

        void wantNot(String regex, int ms) throws InterruptedException {
            int from = read;
            Thread.sleep(ms);
            synchronized (lines) {
                for (String l : lines.subList(from, lines.size())) check(!Pattern.compile(regex).matcher(l).find(), who + " must not say: " + l);
            }
        }

        public void close() {
            in.println("quit");
            try {
                if (!p.waitFor(5, java.util.concurrent.TimeUnit.SECONDS)) p.destroyForcibly();
            } catch (InterruptedException e) {
                p.destroyForcibly();
            }
        }
    }

    static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    interface Body { void run() throws Exception; }

    static void test(String name, Body b) throws Exception {
        long t = System.currentTimeMillis();
        try {
            b.run();
        } catch (Exception | AssertionError e) {
            System.out.println("FAILED  " + name + ": " + e.getMessage());
            throw e;
        }
        passed++;
        System.out.println("ok  " + name + "  (" + (System.currentTimeMillis() - t) + " ms)");
    }

    // Files that are small but have right tags and lengths.

    static byte[] cat(byte[]... p) {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        for (byte[] b : p) o.writeBytes(b);
        return o.toByteArray();
    }

    static byte[] be(int n) { return ByteBuffer.allocate(4).putInt(n).array(); }

    static byte[] tag(String id, String text) {
        byte[] t = cat(new byte[]{1, (byte) 0xff, (byte) 0xfe}, text.getBytes(StandardCharsets.UTF_16LE));
        return cat(id.getBytes(), be(t.length), new byte[2], t);
    }

    /** 128 kbit/s, 26.12 ms a frame. "salt" makes two files of one song differ in size and bytes. */
    static void mp3(Path p, String title, String artist, int seconds, int salt) throws IOException {
        byte[] tags = cat(title == null ? new byte[0] : tag("TIT2", title), artist == null ? new byte[0] : tag("TPE1", artist),
                cat("COMM".getBytes(), be(6 + salt), new byte[2], new byte[6 + salt]));
        int n = tags.length;
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        o.writeBytes(cat("ID3".getBytes(), new byte[]{3, 0, 0, (byte) (n >> 21 & 127), (byte) (n >> 14 & 127), (byte) (n >> 7 & 127), (byte) (n & 127)}, tags));
        byte[] f = new byte[417];
        new Random(salt).nextBytes(f);
        f[0] = (byte) 0xff;
        f[1] = (byte) 0xfb;
        f[2] = (byte) 0x90;
        f[3] = 0;
        for (int i = 0; i < seconds * 1000 / 26.122; i++) o.writeBytes(f);
        Files.createDirectories(p.getParent());
        Files.write(p, o.toByteArray());
    }

    static byte[] atom(String type, byte[]... in) {
        byte[] b = cat(in);
        return cat(be(b.length + 8), type.getBytes(StandardCharsets.ISO_8859_1), b);
    }

    static void m4a(Path p, String title, String artist, int seconds, int salt) throws IOException {
        byte[] ilst = atom("ilst", atom("\u00a9nam", atom("data", be(1), be(0), title.getBytes(StandardCharsets.UTF_8))),
                atom("\u00a9ART", atom("data", be(1), be(0), artist.getBytes(StandardCharsets.UTF_8))));
        byte[] body = new byte[20000 + salt];
        new Random(salt).nextBytes(body);
        Files.createDirectories(p.getParent());
        Files.write(p, cat(atom("ftyp", "M4A ".getBytes(), be(0)), atom("moov", atom("mvhd", be(0), be(0), be(0), be(1000), be(seconds * 1000), new byte[80]),
                atom("udta", atom("meta", be(0), ilst))), atom("mdat", body)));
    }

    static int files(Path p) throws IOException {
        if (!Files.exists(p)) return 0;
        try (Stream<Path> s = Files.walk(p)) {
            return (int) s.filter(Files::isRegularFile).count();
        }
    }

    static final Path PC = ROOT.resolve("pc"), PHONE = ROOT.resolve("phone");

    static Proc pc(String... more) throws IOException {
        return new Proc("pc   ", Stream.concat(Stream.of("--data", PC.toString(), "--name", "DESK-1", "--bind", "127.0.0.1"), Stream.of(more)).toArray(String[]::new));
    }

    static Proc phone(String... more) throws IOException {
        return new Proc("phone", Stream.concat(Stream.of("--data", PHONE.toString(), "--name", "Pixel", "--kind", "phone", "--bind", "127.0.0.2"), Stream.of(more)).toArray(String[]::new));
    }

    static String[] code(Proc show) {
        Matcher m = show.say("show").want(" code typed=(\\S+) .* qr=\"(AFSYNC:[^\"]+)\"");
        return new String[]{m.group(1), m.group(2)};
    }

    static void connected(Proc pc, Proc phone) {
        pc.want(" hello channel=control name=Pixel");
        pc.want(" other-library songs");
    }

    static void unpair(Proc pc, Proc phone) {
        phone.mark();
        pc.say("forget").want(" forgot ");
        phone.want(" not-paired-any-more");
    }

    public static void main(String[] a) throws Exception {
        if (Files.exists(ROOT)) try (Stream<Path> s = Files.walk(ROOT)) {
            for (Path p : s.sorted(Comparator.reverseOrder()).toList()) Files.delete(p);
        }
        Files.createDirectories(ROOT);
        if (a.length > 0) test("vectors", () -> check(TestPc.vectors(Path.of(a[0])) == 0, "vectors"));

        Path m = PC.resolve("music"), q = PHONE.resolve("music");
        mp3(m.resolve("a.mp3"), "Hello", "Adele", 40, 1);
        mp3(m.resolve("b.mp3"), "Under Pressure (Remastered)", "Queen & David Bowie", 30, 2);
        m4a(m.resolve("c.m4a"), "\u544a\u767d\u6c23\u7403", "\u5468\u6770\u502b", 35, 3);
        mp3(m.resolve("no tag.mp3"), null, null, 20, 4);
        mp3(m.resolve("big.mp3"), "Big one", "A/B: \"x\"?", 600, 5);
        mp3(m.resolve("near.mp3"), "Nearly", "Same", 25, 6);
        mp3(m.resolve("hidden.mp3"), "Voice memo", "Me", 5, 7);
        mp3(q.resolve("1.mp3"), "hello", "ADELE", 41, 11);
        m4a(q.resolve("2.m4a"), "Under Pressure", "David Bowie", 31, 12);
        m4a(q.resolve("3.m4a"), "Only phone", "P", 22, 13);
        mp3(q.resolve("4.mp3"), "Nearly", "Same", 30, 14);
        mp3(q.resolve("5.mp3"), "CON", null, 12, 15);
        Files.writeString(PC.resolve("names.json"), "{\"hidden.mp3\":{\"hidden\":true}}");
        Files.writeString(PC.resolve("lists.json"), "{\"loved\":[\"a.mp3\",\"c.m4a\"],\"playlists\":[{\"name\":\"Gym\",\"songs\":[\"b.mp3\",\"big.mp3\"]},{\"name\":\"Near\",\"songs\":[\"near.mp3\"]}]}");
        Files.writeString(PHONE.resolve("lists.json"), "{\"loved\":[\"3.m4a\"],\"playlists\":[{\"name\":\" gym \",\"songs\":[\"3.m4a\",\"2.m4a\"]}]}");

        try (Proc pc = pc("--throttle", "4000"); Proc phone = phone("--throttle", "4000")) {
            pairing(pc, phone);
            syncing(pc, phone);
            playing(pc, phone);
        }
        test("restart: still paired, connects by itself", () -> {
            try (Proc pc = pc(); Proc phone = phone()) {
                connected(pc, phone);
            }
        });
        strangers();
        hostile();
        System.out.println("PASSED " + passed + " tests");
        System.exit(0);
    }

    static void pairing(Proc pc, Proc phone) throws Exception {
        test("wrong code is refused, nothing is remembered", () -> {
            code(pc);
            phone.say("join 0000-0000").want(" join-failed code=wrong_code");
            pc.want(" pairing-failed code=wrong_code");
            phone.say("status").want(" status .*paired=no ");
        });
        test("phone types the PC's code", () -> {
            String[] c = code(pc);
            pc.mark();
            phone.say("join " + c[0].toLowerCase().replace("-", " ")).want(" paired name=DESK-1 kind=pc");
            pc.want(" paired name=Pixel kind=phone");
            pc.want(" pair-done");
            connected(pc, phone);
        });
        test("forget on the PC tells the phone", () -> unpair(pc, phone));
        test("PC scans the phone's QR code", () -> {
            String[] c = code(phone);
            pc.say("join " + c[1]).want(" paired name=Pixel kind=phone");
            connected(pc, phone);
        });
        test("forget on the phone tells the PC", () -> {
            pc.mark();
            phone.say("forget").want(" forgot ");
            pc.want(" not-paired-any-more");
        });
        test("PC types the phone's code", () -> {
            String[] c = code(phone);
            pc.say("join " + c[0]).want(" paired name=Pixel kind=phone");
            connected(pc, phone);
        });
        test("pairing again while paired and connected", () -> {
            String[] c = code(pc);
            pc.mark();
            phone.say("join " + c[1]).want(" paired name=DESK-1 kind=pc");
            pc.want(" pair-done");
            phone.say("status").want(" status .*paired=DESK-1 connected=true");
        });
        test("forget, then a new pairing: phone scans the PC's QR code", () -> {
            unpair(pc, phone);
            String[] c = code(pc);
            pc.mark();
            phone.say("join " + c[1]).want(" paired name=DESK-1 kind=pc");
            pc.want(" pair-done");
            connected(pc, phone);
            phone.say("join " + c[1]).want(" join-failed code=expired");
            phone.say("status").want(" status .*paired=DESK-1 connected=true");
        });
        test("text that is not a code, or from a newer version", () -> {
            phone.say("join https://example.com").want(" join-failed .*not an AudioForge");
            phone.say("join AFSYNC:2?n=x").want(" join-failed .*Update this app");
            phone.say("join AFSYNC:1?n=x&k=pc&a=8.8.8.8:1&f=" + "A".repeat(43) + "&s=" + "B".repeat(22)).want(" address-refused");
        });
    }

    static void syncing(Proc pc, Proc phone) throws Exception {
        test("plan: the driver sees what is missing, to check and hidden", () -> {
            Matcher m = pc.say("sync").want(" plan to-me=(\\d+) .*to-other=(\\d+) .* check=(\\d+)");
            // Missing on the PC: "Only phone", "CON". On the phone: the Chinese one, "no tag", "Big one". Nearly/Nearly is a pair to check.
            check(m.group(1).equals("2") && m.group(2).equals("3") && m.group(3).equals("2"), "plan: " + m.group());
            phone.say("sync").want(" sync-failed code=busy");
        });
        test("copy both ways, cut twice in the middle, and go on", () -> {
            phone.mark();
            pc.say("copy");
            phone.want(" file-begin .*Big one", 30);
            Thread.sleep(700);
            phone.say("drop").want(" file-interrupted");
            phone.want(" sync-resumed driver=other", 30);
            Matcher at = phone.want(" file-begin .* at=(\\d+) .*Big one", 30);
            check(Long.parseLong(at.group(1)) > 0, "went on from 0");
            Thread.sleep(500);
            pc.say("drop");
            phone.want(" sync-resumed driver=other", 30);
            at = phone.want(" file-begin .* at=(\\d+) .*Big one", 30);
            check(Long.parseLong(at.group(1)) > 0, "went on from 0");
            pc.want(" sync-end why=end copied=2 failed=0 other-copied=3 other-failed=0", 60);
            phone.want(" sync-end why=end copied=3 failed=0 other-copied=2 other-failed=0", 60);
            check(files(PC.resolve("music/AudioForge Sync")) == 2 && files(PHONE.resolve("music/AudioForge Sync")) == 3, "number of files");
            check(files(PC.resolve("parts")) == 0 && files(PHONE.resolve("parts")) == 0, "parts left over");
            check(Files.exists(PC.resolve("music/AudioForge Sync/_CON.mp3")), "CON is renamed");
            check(Files.mismatch(PC.resolve("music/big.mp3"), PHONE.resolve("music/AudioForge Sync/AB x - Big one.mp3")) == -1, "same bytes");
        });
        test("playlists and loved are merged", () -> {
            String x = pc.say("lists").want(" loved songs=.*").group() + pc.want(" playlist name=Gym .*").group();
            check(x.contains("a.mp3 | c.m4a | AudioForge Sync/P - Only phone.m4a") && x.contains("count=3") && x.contains("b.mp3 | big.mp3 | AudioForge Sync/P - Only phone.m4a"), x);
            x = phone.say("lists").want(" loved songs=.*").group() + phone.want(" playlist name=.*[Gg]ym .*").group() + phone.want(" playlist name=Near count=0").group();
            check(x.contains("3.m4a | 1.mp3 |") && x.contains("count=3") && x.contains("3.m4a | 2.m4a | AudioForge Sync/AB x - Big one.mp3"), x);
        });
        for (Proc d : new Proc[]{phone, pc})
            test("sync again, driven by " + d.who.trim() + ": nothing to copy, nothing changes", () -> {
                byte[] before = cat(Files.readAllBytes(PC.resolve("lists.json")), Files.readAllBytes(PHONE.resolve("lists.json")));
                d.say("sync auto").want(" plan to-me=0 .*to-other=0 .* check=2");
                d.want(" lists-merged loved-added=0 playlists-made=0 songs-added=0");
                d.want(" sync-end why=end copied=0 failed=0 other-copied=0 other-failed=0");
                check(Arrays.equals(before, cat(Files.readAllBytes(PC.resolve("lists.json")), Files.readAllBytes(PHONE.resolve("lists.json")))), "lists changed");
            });
        test("both tap Sync at once: the PC drives", () -> {
            pc.mark();
            phone.mark();
            pc.say("delay 300").want(" delay");
            phone.say("delay 300").want(" delay");
            pc.in.println("sync nolists");
            phone.in.println("sync nolists");
            phone.want(" sync-yield");
            pc.want(" plan ");
            pc.say("delay 0").want(" delay");
            phone.say("delay 0").want(" delay");
            String s = pc.say("status").want(" status .*sync=(\\w+)").group(1), t = phone.say("status").want(" status .*sync=(\\w+)").group(1);
            check(s.equals("plan") && t.equals("copying"), s + " / " + t);
            pc.say("stop").want(" sync-end");
            Thread.sleep(300);
            check(pc.say("status").want(" status .*sync=(\\w+)").group(1).equals("none") && phone.say("status").want(" status .*sync=(\\w+)").group(1).equals("none"), "still syncing");
        });
        test("a new song on the phone is noticed; stop in the middle keeps the part, the next sync goes on", () -> {
            pc.mark();
            mp3(PHONE.resolve("music/late.mp3"), "Late", "P", 300, 21);
            pc.want(" other-library-changed", 30);
            pc.want(" other-library songs");
            pc.say("sync auto nolists").want(" file-begin .*Late");
            Thread.sleep(500);
            phone.mark();
            pc.say("stop").want(" file-given-up");
            phone.want(" sync-end");
            check(files(PC.resolve("parts")) == 2, "the part is kept");
            pc.say("sync auto nolists").want(" file-begin .* at=[1-9]\\d+ .*Late");
            pc.want(" sync-end why=end copied=1 failed=0");
        });
        test("skipped songs are not offered; songs to check are copied on demand", () -> {
            Matcher m = pc.say("sync nolists").want(" plan-song way=check-to-me id=(\\w+)");
            pc.say("stop").want(" sync-end");
            pc.say("skip " + m.group(1)).want(" skipped");
            pc.say("sync nolists").want(" plan .* check=1 ");
            pc.say("copy all").want(" sync-end why=end copied=0 failed=0 other-copied=1");
        });
    }

    static void playing(Proc pc, Proc phone) throws Exception {
        for (Proc[] p : new Proc[][]{{pc, phone}, {phone, pc}}) {
            Proc a = p[0], b = p[1];
            test(a.who.trim() + " controls " + b.who.trim(), () -> {
                b.mark();
                a.say("other open 2").want(" other-did do=open code=ok");
                b.want(" player playing=true .*index=1");
                a.say("other pause").want(" other-player .*playing=false");
                a.say("other seek 9000").want(" other-player .*pos=9000 ");
                a.say("other next").want(" other-did do=next code=ok");
                a.say("other volume 150").want(" other-player .*volume=100 ");
                a.say("other volume 500").want(" other-did do=volume code=bad");
                a.say("other repeat all").want(" other-player .*repeat=all");
                a.say("other repeat off").want(" other-did do=repeat code=ok");
                b.say("allow off").want(" allow on=false");
                a.say("other play").want(" other-did do=play code=denied");
                b.say("allow on").want(" allow on=true");
                a.say("other play").want(" other-player .*playing=true");
                a.say("other pause").want(" other-player .*playing=false");
            });
        }
        test("cover: 800 x 600 in the file, at most 512 on the way", () -> {
            ByteArrayOutputStream j = new ByteArrayOutputStream();
            javax.imageio.ImageIO.write(new java.awt.image.BufferedImage(800, 600, java.awt.image.BufferedImage.TYPE_INT_RGB), "jpeg", j);
            byte[] pic = cat(new byte[]{0}, "image/jpeg".getBytes(), new byte[]{0, 3, 0}, j.toByteArray());
            byte[] tags = cat(tag("TIT2", "Has cover"), "APIC".getBytes(), be(pic.length), new byte[2], pic);
            int n = tags.length;
            phone.mark();
            Files.write(PC.resolve("music/cover.mp3"), cat("ID3".getBytes(), new byte[]{3, 0, 0, (byte) (n >> 21 & 127), (byte) (n >> 14 & 127), (byte) (n >> 7 & 127), (byte) (n & 127)}, tags));
            phone.want(" other-library-changed", 30);
            phone.want(" other-library songs");
            int at = Integer.parseInt(phone.say("lib other").want(" song n=(\\d+) .*title=\"Has cover").group(1));
            phone.say("art " + at).want(" art .*width=512 height=384 used=true");
            phone.say("art " + (at == 1 ? 2 : 1)).want(" art .*code=not_found");
            Files.delete(PC.resolve("music/cover.mp3"));
            phone.want(" other-library-changed", 30);
        });
        test("ten times next, quickly", () -> {
            phone.say("open 1").want(" player playing=true");
            for (int i = 0; i < 10; i++) pc.in.println("other next");
            for (int i = 0; i < 10; i++) pc.want(" other-did do=next code=ok");
        });
        test("play on the other device, and back", () -> {
            phone.say("pause");
            pc.say("open " + number(pc, "Hello")).want(" player playing=true");
            pc.say("seek 5000").want(" player .*pos=5\\d{3} ");
            phone.mark();
            pc.say("playon phone").want(" plays-there");
            phone.want(" player playing=true .*ADELE - hello.*pos=5\\d{3} ");
            pc.want(" player playing=false");
            Thread.sleep(1000);
            phone.mark();
            pc.say("playon pc").want(" player playing=true .*Hello.* pos=[67]\\d{3} ");
            phone.want(" player playing=false");
        });
        test("play on the other device a song that it lacks: copied first", () -> {
            mp3(PC.resolve("music/new.mp3"), "Brand new", "Z", 30, 31);
            pc.say("open " + number(pc, "Brand new")).want(" player playing=true");
            pc.say("playon phone").want(" ask-copy");
            phone.mark();
            pc.say("playon phone copy").want(" plays-there");
            phone.want(" player playing=true .*Brand new");
            phone.say("pause").want(" player playing=false");
        });
        for (Proc[] p : new Proc[][]{{pc, phone}, {phone, pc}}) {
            Proc lead = p[0], follow = p[1];
            test("both, led by " + lead.who.trim(), () -> {
                follow.say("open 1").want(" player playing=true");
                String kept = follow.say("seek 2000").want(" player .* id=(\\w+)").group(1);
                lead.say("open " + number(lead, "(?i)hello")).want(" player playing=true");
                follow.mark();
                lead.say("playon both").want(" both group=leader");
                follow.want(" group-play .*(?i)hello.* in-ms=[2345]\\d\\d ");
                lead.want(" other-plays-too");
                lead.want(" other-player .*playing=true .*group=follower");
                follow.mark();
                lead.say("pause").want(" player playing=false");
                follow.want(" group-pause");
                follow.want(" player playing=false .*group=follower");
                lead.mark();
                follow.say("play").want(" player playing=true .*group=follower");
                lead.want(" player playing=true .*group=leader");
                lead.mark();
                follow.say("seek 11000").want(" group-play .* pos=11[5-9]\\d\\d ");
                lead.want(" asked-to do=seek");
                lead.want(" player .*pos=11\\d{3} ");
                follow.say("volume 33").want(" player .*volume=33 ");
                lead.want(" other-player .*volume=33 .*group=follower");
                Thread.sleep(700);
                follow.say("drift 6000").want(" drifted");
                follow.want(" corrected ", 15);
                follow.say("interrupt").want(" player playing=false");
                lead.say("status").want(" player playing=true");
                lead.say("seek 3000").want(" player .*pos=3\\d{3} ");
                follow.want(" group-play .*interrupted=true");
                follow.say("status").want(" player playing=false");
                follow.say("play").want(" player playing=true .*pos=[345]\\d{3} .*group=follower");
                follow.say("next").want(" other-did do=next code=ok");
                follow.mark();
                lead.say("playon " + (lead == pc ? "pc" : "phone")).want(" both group=none");
                follow.want(" group-stop from=other");
                follow.want(" player playing=false id=" + kept + " .*group=none");
                lead.say("pause").want(" player playing=false");
            });
        }
        test("both: a song that the follower lacks", () -> {
            mp3(PC.resolve("music/lonely.mp3"), "Lonely", "Z", 30, 41);
            pc.say("open " + number(pc, "Lonely")).want(" player playing=true");
            phone.mark();
            pc.say("playon both").want(" both-without-other code=not_found");
            phone.want(" group-play text=.*not here");
            phone.mark();
            pc.say("open " + number(pc, "Hello")).want(" other-plays-too");
            phone.want(" player playing=true .*group=follower");
        });
        test("both: the end of a song waits for the leader; a cut ends it", () -> {
            phone.mark();
            pc.say("seek 36500").want(" player");
            // The phone's copy is 1 second longer, so make it wait by hand.
            Thread.sleep(800);
            phone.say("drift 30000").want(" waits-for-leader");
            pc.say("open " + number(pc, "Hello")).want(" other-plays-too");
            phone.say("drop").want(" both group=none why=.connection lost");
            pc.want(" both group=none");
            pc.say("status").want(" player playing=true .*group=none");
            phone.say("status").want(" player playing=true .*hello");
            phone.say("drift 45000").want(" player playing=false .*group=none");
            Thread.sleep(2500);
            phone.say("status").want(" status .*connected=true");
            pc.say("pause");
        });
        test("both chosen on both at once: the PC leads", () -> {
            pc.say("open 1");
            phone.say("open 1");
            Thread.sleep(300);
            pc.mark();
            phone.mark();
            pc.say("delay 200").want(" delay");
            phone.say("delay 200").want(" delay");
            pc.in.println("playon both");
            phone.in.println("playon both");
            phone.want(" both-yield");
            pc.want(" both group=leader");
            pc.say("delay 0").want(" delay");
            phone.say("delay 0").want(" delay");
            Thread.sleep(500);
            String x = pc.say("status").want(" player .*group=(\\w+)").group(1), y = phone.say("status").want(" player .*group=(\\w+)").group(1);
            check(x.equals("leader") && y.equals("follower"), x + " / " + y);
            phone.say("playon phone").want(" both group=none");
            pc.want(" both group=none");
        });
    }

    static int number(Proc p, String title) {
        return Integer.parseInt(p.say("lib").want(" song n=(\\d+) .*title=\"?" + title).group(1));
    }

    static void strangers() throws Exception {
        try (Proc pc = pc()) {
            test("another phone that is not paired gets bye and nothing else", () -> {
                Path x = ROOT.resolve("stranger");
                Files.createDirectories(x);
                Files.copy(PHONE.resolve("paired.json"), x.resolve("paired.json"));
                pc.mark();
                try (Proc s = new Proc("other", "--data", x.toString(), "--kind", "phone", "--bind", "127.0.0.3")) {
                    s.want(" bye why=not_paired");
                    s.want(" not-paired-any-more");
                    pc.want(" connected .*remembered=false");
                    pc.wantNot(" hello ", 500);
                }
            });
            test("plain bytes and no certificate are closed; at most 3 waiting from one address", () -> {
                int port = Integer.parseInt(Files.readString(PHONE.resolve("paired.json")).replaceAll("(?s).*\"port\":(\\d+).*", "$1"));
                try (Socket s = new Socket("127.0.0.1", port)) {
                    s.getOutputStream().write(new byte[]{0x7f, -1, -1, -1, 1, 2, 3, 4, 5, 6, 7});
                    s.setSoTimeout(5000);
                    try {
                        while (s.getInputStream().read() >= 0) ;
                    } catch (java.net.SocketTimeoutException e) {
                        throw new AssertionError("still open");
                    } catch (IOException e) {
                        // Reset: closed as it should be.
                    }
                }
                pc.mark();
                List<Socket> l = new ArrayList<>();
                for (int i = 0; i < 5; i++) l.add(new Socket("127.0.0.1", port));
                pc.want(" refused ");
                pc.want(" refused ");
                pc.want(" disconnected ", 15);
                for (Socket s : l) s.close();
            });
        }
        try (Proc pc = pc(); Proc phone = phone()) {
            test("a code after 60 seconds is expired", () -> {
                connected(pc, phone);
                String[] c = code(pc);
                pc.want(" code-ended", 65);
                phone.say("join " + c[0]).want(" join-failed code=wrong_code");
                phone.say("join " + c[1]).want(" join-failed code=wrong_code");
                pc.say("hide");
                phone.say("join " + c[1]).want(" join-failed code=expired");
            });
        }
    }

    static void hostile() throws Exception {
        String[][] kinds = {
                {"name", "sync-end why=end copied=2 failed=0"}, {"ext", "file-failed .*code=bad"}, {"long", "file-given-up .*longer than said"},
                {"sha", "file-failed .*code=changed"}, {"frame", "disconnected .*frame length 2147483632"}, {"html", "hello .*name=\"<b>PC</b>"}};
        for (String[] k : kinds)
            test("hostile PC: " + k[0], () -> {
                mp3(PC.resolve("music/h-" + k[0] + ".mp3"), "Hostile " + k[0], "H", 10, 50 + k[0].hashCode() % 40);
                try (Proc pc = pc("--bad", k[0]); Proc phone = phone()) {
                    pc.mark();
                    phone.want(" other-library songs");
                    if (!k[0].equals("frame") && !k[0].equals("html")) phone.say("sync auto nolists");
                    if (k[0].equals("html")) phone.mark().read = 0;
                    phone.want(" " + k[1], 30);
                    if (k[0].equals("name")) check(Files.exists(PHONE.resolve("music/AudioForge Sync/evil....CON.mp3")), "safe name: " + Arrays.toString(PHONE.resolve("music/AudioForge Sync").toFile().list()));
                }
                try (Stream<Path> s = Files.walk(ROOT)) {
                    check(s.noneMatch(p -> p.toString().endsWith(".exe") || p.getFileName().toString().equals("evil")), "a file outside");
                }
                if (!k[0].equals("name") && !k[0].equals("html")) Files.delete(PC.resolve("music/h-" + k[0] + ".mp3"));
            });
        test("hostile PC: wrong certificate, paired and in a QR code", () -> {
            try (Proc pc = pc("--bad", "cert"); Proc phone = phone("--no-udp")) {
                phone.want(" disconnected .*wrong certificate");
                String[] c = code(pc);
                phone.say("join " + c[1]).want(" address-failed .*wrong certificate");
                phone.want(" join-failed");
            }
        });
    }
}
