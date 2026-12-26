package com.biasnil.audioforge.sync

import java.text.Normalizer
import java.util.Locale
import kotlin.math.abs

/** One song in a device's list, as it's sent (docs/sync/SYNC_PROTOCOL.md, section 6). 0 / "" = unknown. */
data class SyncSong(
    /** The entry id: 32 hex characters that only its own device can turn into a file. */
    val e: String,
    val title: String,
    val artist: String = "",
    val album: String = "",
    val durMs: Long = 0,
    val size: Long = 0,
    /** File ending, lower case. */
    val ext: String = "",
    val year: Int = 0,
    val track: Int = 0,
    val loved: Boolean = false,
    /** On the device but not in its Songs list: there, but never copied, shown or played. */
    val hidden: Boolean = false,
)

enum class Match { Same, Check, Different }

/** A song on the PC and its partner on the phone. */
data class SongPair(val pc: SyncSong, val phone: SyncSong, val match: Match)

/**
 * Whether two songs are the same recording. Has to give the same answer as
 * the PC app: this is sync_reference.py, line by line, and both are tested
 * with sync_vectors.json. No \\b, no \\s, no "ignore case" and no trim():
 * those differ between languages.
 */
object SongMatch {
    private const val BLANKS = " \t\r\n\u00a0\u3000"
    private const val GAP = "[ \\t\u00a0\u3000]"
    private const val LETTER = "A-Za-z0-9\u00c0-\u024f\u0300-\u036f"
    private val BRACKETED = Regex("""[(\[{（【「『]([^)\]}）】」』]*)[)\]}）】」』]""")
    private val DASH_TAIL = Regex("$GAP[-–—]$GAP([\\s\\S]*)")
    private val ARTIST_SPLIT = Regex(
        "[,;/&+、]|(?<![$LETTER])(?:" +
            listOf("feat", "ft", "featuring", "and", "with", "x", "vs").joinToString("|") { word -> word.map { "[${it.uppercaseChar()}$it]" }.joinToString("") } +
            ")(?![$LETTER])"
    )
    /** A different recording: these have to be the same on both sides. */
    private val VERSION = setOf(
        "live", "remix", "mix", "acoustic", "instrumental", "karaoke", "cover", "demo", "edit", "slowed",
        "sped", "reverb", "nightcore", "orchestral", "unplugged", "session", "reprise", "version",
    )
    /** Cut off after " - ", but still the same song. */
    private val SAME_SONG = setOf("remaster", "remastered")
    /** A bracket with one of these says nothing about which recording it is. */
    private val NOISE = SAME_SONG + setOf("official", "video", "audio", "lyric", "lyrics", "mv", "feat", "ft", "featuring", "with")

    fun norm(text: String): String {
        val decomposed = Normalizer.normalize(text, Normalizer.Form.NFKD)
        // Latin accents only: か and が stay apart.
        val lower = decomposed.filterNot { it in '\u0300'..'\u036f' }.lowercase(Locale.ROOT).replace("&", " and ")
        val out = StringBuilder(lower.length)
        var i = 0
        while (i < lower.length) {
            val c = lower.codePointAt(i)
            i += Character.charCount(c)
            if (c == '\''.code || c == '’'.code || c == '`'.code) continue
            when (Character.getType(c).toByte()) {
                Character.UPPERCASE_LETTER, Character.LOWERCASE_LETTER, Character.TITLECASE_LETTER, Character.MODIFIER_LETTER, Character.OTHER_LETTER,
                Character.DECIMAL_DIGIT_NUMBER, Character.NON_SPACING_MARK, Character.COMBINING_SPACING_MARK -> out.appendCodePoint(c)
                else -> if (out.isNotEmpty() && out.last() != ' ') out.append(' ')
            }
        }
        return out.toString().removeSuffix(" ").replace('ς', 'σ')
    }

    private fun words(text: String): Set<String> = norm(text).split(' ').filterTo(HashSet()) { it.isNotEmpty() }

    /** The plain name, its version words, and the other words that stood beside it. */
    data class TitleParts(val name: String, val versions: Set<String>, val words: Set<String>)

    fun titleParts(title: String): TitleParts {
        var extras = BRACKETED.findAll(title).map { it.groupValues[1] }.toList()
        var base = BRACKETED.replace(title, " ")
        DASH_TAIL.find(base)?.let { tail ->
            if (words(tail.groupValues[1]).any { it in VERSION || it in SAME_SONG }) {
                extras = extras + tail.groupValues[1]
                base = base.substring(0, tail.range.first)
            }
        }
        if (norm(base).isEmpty()) {
            base = title // the whole title was in brackets
            extras = emptyList()
        }
        val beside = extras.map(::words)
        val all = beside.flatten().toSet()
        val versions = all.intersect(VERSION).let { if (it.size > 1) it - "version" else it } // "Acoustic Version" = "Acoustic"
        return TitleParts(norm(base), versions, beside.filter { w -> w.none { it in NOISE } }.flatten().toSet() - "version")
    }

    fun artistNames(artist: String): Set<String> {
        val names = ARTIST_SPLIT.split(artist).map(::norm).filterTo(HashSet()) { it.isNotEmpty() }
        return names.ifEmpty { setOf(norm(artist)) - "" } // an artist called "X"
    }

    /** A song with its words worked out once: libraries are compared by the thousand. */
    private class Known(val song: SyncSong) {
        val parts by lazy { titleParts(song.title) }
        val artists by lazy { artistNames(song.artist) }
    }

    fun compare(a: SyncSong, b: SyncSong): Match = compare(Known(a), Known(b))

    private fun apart(a: SyncSong, b: SyncSong): Long? = if (a.durMs > 0 && b.durMs > 0) abs(a.durMs - b.durMs) else null

    private fun compare(a: Known, b: Known): Match {
        val apart = apart(a.song, b.song)
        // The same file, whatever its tags say.
        if (a.song.size > 0 && a.song.size == b.song.size && (apart == null || apart <= 1000)) return Match.Same
        if (a.parts.name != b.parts.name || a.parts.versions != b.parts.versions) return Match.Different
        // Only symbols: "???" and "!!!".
        if (a.parts.name.isEmpty() && a.song.title.trim { it in BLANKS } != b.song.title.trim { it in BLANKS }) return Match.Different
        val known = a.artists.isNotEmpty() && b.artists.isNotEmpty()
        if (known && a.artists.none { it in b.artists }) return Match.Different
        return when {
            apart == null -> Match.Check
            apart > 10_000 -> Match.Different
            apart > (if (known) 3_000 else 1_000) -> Match.Check
            // "(Part 1)" and "(Part 2)", "(Clean)" and "(Explicit)".
            (a.parts.words - b.parts.words).isNotEmpty() && (b.parts.words - a.parts.words).isNotEmpty() -> Match.Check
            else -> Match.Same
        }
    }

    /** What comparing two libraries gave. */
    class Result(
        /** One to one. */
        val pairs: List<SongPair>,
        /**
         * Every song that is the same as one over there, second copies too:
         * own entry id -> the other's. For playing, playlists and Loved.
         */
        val phoneOf: Map<String, String>,
        val pcOf: Map<String, String>,
        /** Songs with no partner whose best answer is "ask the user". */
        val pcToCheck: List<SyncSong>,
        val phoneToCheck: List<SyncSong>,
        /** Songs the other device doesn't have. */
        val pcOnly: List<SyncSong>,
        val phoneOnly: List<SyncSong>,
    )

    /**
     * Compares two libraries; both devices get the same result. [known] are
     * pairs (pc entry, phone entry) from earlier copies: always the same song.
     * [checkStopped] is called now and then, to leave early.
     */
    fun partners(pc: List<SyncSong>, phone: List<SyncSong>, known: Set<Pair<String, String>> = emptySet(), checkStopped: () -> Unit = {}): Result {
        class Found(val p: Known, val q: Known, val match: Match) {
            val apart = apart(p.song, q.song) ?: Long.MAX_VALUE
        }
        val left = pc.map(::Known)
        val right = phone.map(::Known)
        // Only songs with the same size or the same plain name can match.
        val byName = right.groupBy { it.parts.name }
        val bySize = right.filter { it.song.size > 0 }.groupBy { it.song.size }
        val byId = right.associateBy { it.song.e }
        val knownPhone = known.groupBy({ it.first }, { it.second })
        val found = ArrayList<Found>()
        left.forEachIndexed { index, p ->
            if (index % 200 == 0) checkStopped()
            val copies = knownPhone[p.song.e].orEmpty().mapNotNull(byId::get)
            copies.forEach { found += Found(p, it, Match.Same) }
            (byName[p.parts.name].orEmpty() + bySize[p.song.size].orEmpty()).distinct().filter { it !in copies }.forEach { q ->
                val match = compare(p, q)
                if (match != Match.Different) found += Found(p, q, match)
            }
        }
        found.sortWith(compareBy<Found>({ it.match != Match.Same }, { it.apart }, { it.p.song.e }, { it.q.song.e }))
        val pairs = ArrayList<SongPair>()
        val usedPc = HashSet<String>()
        val usedPhone = HashSet<String>()
        val phoneOf = HashMap<String, String>()
        val pcOf = HashMap<String, String>()
        for (f in found) {
            val p = f.p.song.e
            val q = f.q.song.e
            if (p in usedPc || q in usedPhone) continue
            usedPc += p
            usedPhone += q
            pairs += SongPair(f.p.song, f.q.song, f.match)
            if (f.match == Match.Same) {
                phoneOf[p] = q
                pcOf[q] = p
            }
        }
        // Second copies: not missing, and their first partner stands in for them.
        for (f in found) if (f.match == Match.Same) {
            if (f.p.song.e !in usedPc) phoneOf.putIfAbsent(f.p.song.e, f.q.song.e)
            if (f.q.song.e !in usedPhone) pcOf.putIfAbsent(f.q.song.e, f.p.song.e)
        }
        // A hidden partner says "not missing", but can't be played or listed: a shown copy stands in for it.
        val hidden = HashSet<String>()
        for (s in pc) if (s.hidden) hidden += s.e
        for (s in phone) if (s.hidden) hidden += s.e
        for (f in found) if (f.match == Match.Same && !f.p.song.hidden && !f.q.song.hidden) {
            if (phoneOf[f.p.song.e] in hidden) phoneOf[f.p.song.e] = f.q.song.e
            if (pcOf[f.q.song.e] in hidden) pcOf[f.q.song.e] = f.p.song.e
        }
        val anyPc = found.mapTo(HashSet()) { it.p.song.e }
        val anyPhone = found.mapTo(HashSet()) { it.q.song.e }
        return Result(
            pairs = pairs,
            phoneOf = phoneOf,
            pcOf = pcOf,
            pcToCheck = pc.filter { it.e in anyPc && it.e !in phoneOf },
            phoneToCheck = phone.filter { it.e in anyPhone && it.e !in pcOf },
            pcOnly = pc.filter { it.e !in anyPc },
            phoneOnly = phone.filter { it.e !in anyPhone },
        )
    }
}
