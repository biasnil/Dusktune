package com.biasnil.audioforge.data

import java.text.Normalizer

/** Settings -> Download from link: which side of "A - B" is the artist. */
enum class TitleOrder { Automatic, ArtistFirst, TitleFirst }

/**
 * Smart title detection's rules (Settings -> Download from link). Only the
 * user's changes are saved -- [custom] phrases and the built-in ones they
 * turned [disabled] -- so a later version can add built-in phrases without
 * overwriting anyone's choices.
 */
data class TitleRules(
    val enabled: Boolean = true,
    val order: TitleOrder = TitleOrder.Automatic,
    val custom: List<String> = emptyList(),
    val disabled: Set<String> = emptySet(),
) {
    /** Every phrase that's removed when it's the whole text inside brackets. */
    val phrases: List<String> get() = DEFAULT_TITLE_PHRASES.filter { it !in disabled } + custom

    /** [phrases] as they're compared; worked out once, not for every title. */
    val phraseKeys: Set<String> by lazy { phrases.map(TitleCleaner::phraseKey).filter { it.isNotEmpty() }.toSet() }

    companion object {
        /** Saved with the rules; raise it when the built-in phrases' meaning changes. */
        const val VERSION = 1
    }
}

/**
 * The built-in phrases: only text that never belongs to a song's name, and
 * that the user can turn off one by one. [TitleExtras] finds their many
 * other forms by itself ("(Official 4K Video)", "... Official MV").
 */
val DEFAULT_TITLE_PHRASES: List<String> = listOf(
    "Official Video",
    "Official Music Video",
    "Official Audio",
    "Official Lyric Video",
    "Official Visualizer",
    "Official Visualiser",
    "Music Video",
    "Music Visualization",
    "Lyric Video",
    "Lyrics",
    "Audio",
    "Video",
    "Visualizer",
    "MV",
    "HD",
    "4K",
    "Explicit",
)

/** What smart title detection made of a video's name; [original] is kept as it was. */
data class TitleSuggestion(
    val original: String,
    val artist: String,
    val title: String,
    /** The bracketed phrases taken out ("Official Music Video"). */
    val removed: List<String>,
    /** Both orders were plausible, or the name couldn't be cleaned: worth a look before saving. */
    val needsReview: Boolean,
    /** Whether anything differs from the original title and the uploader. */
    val changed: Boolean,
)

/**
 * Smart title detection for Download from link: "Artist - Title" and
 * "Title - Artist", "Artist《Title》", and extras about the video, in brackets
 * or after the name. Nothing else: featured artists, remixes and live versions stay. When it can't
 * tell, it keeps the safest guess and says so ([TitleSuggestion.needsReview]).
 * Pure Kotlin, no Android.
 */
object TitleCleaner {
    /** Longer names are left alone (no song is called that; nothing to gain from parsing it). */
    const val MAX_LENGTH = 500

    private val SEPARATOR = Regex("""\s+[-–—]\s+""")
    private val SPACES = Regex("""\s+""")
    private val PHRASE_GAPS = Regex("""[\s_.\-]+""")
    private val CHANNEL_WORDS = Regex("""(official|vevo|music|channel)""")
    private val ACCENTS = Regex("""\p{Mn}+""")
    private val OPEN = "([{（【「『《〈［"
    private val CLOSE = ")]}）】」』》〉］"
    private val PIPE = Regex("""\s*[|｜┃丨♪♫♬]\s*""")
    /** The artist again at the end ("G.E.M.【...】MV 鄧紫棋"). */
    private val NAME_AGAIN = Regex("""(?<=[\])】》」』\w])\s+(\p{IsHan}{2,8})$""")
    private val QUOTED_FIRST = Regex("""^(?:"([^"]+)"|“([^“”]+)”)(\s*[(\[（].*)$""")
    private val QUOTED = Regex("""^(?:"([^"]+)"|“([^“”]+)”|‘((?:[^‘’]|(?<=\p{L})’(?=\p{L}))+)’|'((?:[^']|(?<=\p{L})'(?=\p{L}))+)')$""")
    /** "周杰倫【晴天】", "Eric《...》", "BTS ‘SWIM’": a name, the title in brackets or quotes, and what's after it. */
    private val NAMED = Regex("""^([^《〈【\[［‘“"「『]*?)\s*(?:《([^《》]+)》|〈([^〈〉]+)〉|【([^【】]+)】|\[([^\[\]]+)]|［([^［］]+)］|‘((?:[^‘’]|(?<=\p{L})’(?=\p{L}))+)’|“([^“”]+)”|"([^"]+)"|(?<=\s)'((?:[^']|(?<=\p{L})'(?=\p{L}))+)'|「([^「」]+)」|『([^『』]+)』)\s*(.*)$""")
    /** "《Title》- Artist": a dash with no space before it. */
    private val CLOSE_DASH = Regex("""([》】])[-–—]\s+""")
    private val THEME_NAME = Regex("""(?:電影|电影|電視劇|电视剧|動畫|动画|影集)$""")
    /** Between the first artist and the others: "A feat. B", "A & B", "A, B". */
    private val GUEST = Regex("""\s+(?i:feat\.?|ft\.?|featuring|with|vs\.?|&|x|and)\s+|\s*[,;、/]\s*""")
    /** After the title: "(feat. B)", "(Live)", "ft. B". */
    private val END_NOTE = Regex("""\s*(?:[(\[（【][^()\[\]（）【】]*[)\]）】]|\s(?i:feat\.?|ft\.?|featuring)\s.*)\s*$""")
    private val AND = Regex("""\s+(?i:and)\s+""")
    private val LATIN = Regex("""[\p{IsLatin}\d'’.&-]+""")
    private val NOT_LATIN = Regex("""[^\p{IsLatin}\p{IsCommon}\p{IsInherited}]+""")
    /** How well known a name is, less how often it's a title: from here it's an artist by the name alone ... */
    private const val AN_ARTIST = 3
    /** ... if it isn't a word that many songs are called too, however well known the band ("Lost", "Fall") ... */
    private const val RARELY_A_TITLE = 5
    /** ... and if it's this much more than on the other side. */
    private const val CLEARLY_MORE = 4
    private val FEATURED = Regex("""^(?i:feat|ft)\b.*""")

    /**
     * [knownArtists] ([artistKey]s of artists already in the library) and [names] tell
     * "Title - Artist" from "Artist - Title".
     */
    fun suggest(
        rawTitle: String,
        uploader: String,
        rules: TitleRules,
        knownArtists: Set<String> = emptySet(),
        names: ArtistNames? = null,
    ): TitleSuggestion {
        val original = rawTitle
        val uploaderClean = uploader.trim().removeSuffix(" - Topic").trim()
        val unchanged = TitleSuggestion(original, uploaderClean, rawTitle.trim(), emptyList(), needsReview = false, changed = false)
        if (!rules.enabled) return unchanged
        val text = rawTitle.replace(SPACES, " ").trim()
        if (text.isEmpty() || text.length > MAX_LENGTH) return unchanged

        // 1. Brackets: drop the ones that hold exactly a phrase to remove.
        val segments = bracketSegments(text)
            ?: // Unmatched brackets: only the spacing is tidied.
            return split(text, uploaderClean, rules.order, original, emptyList(), knownArtists, names, review = true)
        val wanted = rules.phraseKeys
        val removed = ArrayList<String>()
        val kept = StringBuilder()
        val kinds = rules.disabled.map(::phraseKey)
        for (segment in segments) {
            val inner = segment.inner
            val open = segment.text.first()
            val extra = inner != null && phraseKey(inner) !in kinds && when {
                phraseKey(inner) in wanted -> true
                open in "《〈" -> false // always a name
                TitleExtras.isExtra(inner, uploaderClean) || TitleExtras.isThemeNote(inner) -> true
                else -> SEPARATOR.containsMatchIn(kept) && TitleExtras.isLyricLine(open, inner)
            }
            if (extra) {
                removed += inner!!.trim()
                kept.append(' ')
            } else {
                kept.append(segment.text)
            }
        }
        val cleaned = kept.toString().replace(SPACES, " ").trim().trimEnd('-', '–', '—', '|', '｜', ' ').trim()
        // Nothing left (the whole title was "(Official Video)"): keep the original.
        if (cleaned.isEmpty()) return split(text, uploaderClean, rules.order, original, emptyList(), knownArtists, names, review = false)

        // 2. Extras without brackets, and what follows a "|".
        val again = NAME_AGAIN.find(cleaned)?.takeIf { ('【' in cleaned || '《' in cleaned) && nameKey(it.groupValues[1]) in nameKey(uploaderClean) }
        val once = if (again != null) cleaned.substring(0, again.range.first) else cleaned
        val (named, unsure) = withoutPipes(TitleExtras.withoutTail(once), uploaderClean)
        val shorter = TitleExtras.withoutTail(named)
        // A phrase the user turned off stays without brackets too.
        val turnedOff = cleaned.startsWith(shorter) && phraseKey(cleaned.substring(shorter.length)) in kinds
        val body = if (turnedOff) cleaned else shorter
        if (body.length < cleaned.length && cleaned.startsWith(body)) {
            cleaned.substring(body.length).trim(' ', '-', '–', '—', '|', '｜').takeIf { it.isNotEmpty() }?.let { removed += it }
        }

        // 3. The title in brackets after the artist, the way most Chinese, Japanese and Korean uploads are named.
        titleInBrackets(body, cleaned, uploaderClean)?.let { (artist, title, review) ->
            return TitleSuggestion(original, artist, title, removed, review, changed = title != original.trim() || artist != uploaderClean)
        }
        return split(body, uploaderClean, rules.order, original, removed, knownArtists, names, review = unsure)
    }

    /** "Artist - Title | Album" -> "Artist - Title". Second: whether it's still unclear what the parts are. */
    private fun withoutPipes(text: String, uploader: String): Pair<String, Boolean> {
        val bars = topLevel(PIPE, text)
        if (bars.isEmpty()) return text to false
        val parts = ArrayList<String>()
        var start = 0
        for (bar in bars) {
            parts += text.substring(start, bar.first).trim()
            start = bar.last + 1
        }
        parts += text.substring(start).trim()
        val named = parts.filter { it.isNotEmpty() && !TitleExtras.isExtra(it, "") && !TitleExtras.isThemePart(it) }.map(TitleExtras::withoutTail)
        if (named.size < 2) return (named.firstOrNull() ?: text) to false
        val key = nameKey(uploader)
        if (key.length >= 2) {
            // The channel is one of the parts: the other one is the title, by the channel.
            val others = named.filterIndexed { index, part ->
                val onlyAName = cuts(part).all { (_, right) -> index > 0 && TitleExtras.isVersion(right) }
                !(onlyAName && sameArtist(nameKey(part), key))
            }
            if (others.size == 1) return others[0] to false
        }
        val first = named[0]
        val rest = named.drop(1)
        if (rest.any(TitleExtras::isVersion)) return text to true
        val clear = cuts(first).isNotEmpty() || QUOTED.matches(first) || key.length >= 4 && rest.any { key in nameKey(it) } ||
            '《' in first && (first.startsWith('《') || NAMED.matches(first)) || first != parts[0] && NAMED.matches(first)
        return if (clear) first to false else text to true
    }

    /** Artist, title and whether to check it; null when the name isn't written that way. [before]: with its extras still there. */
    private fun titleInBrackets(text: String, before: String, uploader: String): Triple<String, String, Boolean>? {
        if (topLevelSeparators(text).isNotEmpty() && SEPARATOR.containsMatchIn(text.substringBefore('《').substringBefore('【'))) return null
        val match = NAMED.find(text) ?: return null
        val name = match.groupValues[1].trim().trimEnd('-', '–', '—', ':', '：').trim()
        val group = (2..12).first { match.groups[it] != null }
        val title = match.groupValues[group].trim()
        var rest = TitleExtras.withoutMiddle(match.groupValues[13])
        // Only 《》 and 〈〉 always hold a name. The others do when a video's extras came after them.
        val hadExtras = before.length > text.length
        val byChannel = group >= 11 && name.isNotEmpty() && sameArtist(nameKey(name), nameKey(uploader))
        if (title.isEmpty() || group > 3 && !hadExtras && !byChannel) return null
        if ('-' in name && group <= 3 && THEME_NAME.containsMatchIn(name)) return null
        // "《Title》Artist ...", by that artist's channel.
        if (name.isEmpty() && group == 2 && nameKey(uploader).let { it.length >= 2 && it in nameKey(rest) }) return Triple(uploader, title, false)
        if (name.isEmpty() && (uploader.isEmpty() || group <= 6)) return null
        // The channel's name again ("... [HD] 鄧紫棋").
        if (rest.isNotEmpty() && nameKey(rest).let { it.length >= 2 && it in nameKey(uploader) }) rest = ""
        val understood = rest.isEmpty() || FEATURED.matches(rest) || rest.length <= 20 && TitleExtras.isVersion(rest)
        // A whole sentence after the title is the video's description.
        val full = if (rest.isEmpty() || !understood && rest.length > 12) title else "$title $rest"
        return Triple(artistName(name, uploader), full, !understood)
    }

    /** The channel's spelling when both name the same artist ("Eric周興哲" / "周興哲 Eric Chou"), so one artist stays one. */
    private fun artistName(name: String, uploader: String): String {
        if (name.isEmpty()) return uploader
        val channel = nameKey(uploader)
        if (channel.isEmpty()) return name
        if (sameArtist(nameKey(name), channel)) return if (channel.length >= nameKey(name).length) uploader else name
        fun han(text: String) = text.filter { Character.UnicodeScript.of(it.code) == Character.UnicodeScript.HAN }
        val shared = han(name)
        return if (shared.length >= 2 && shared == han(uploader)) uploader else name
    }

    /** An artist's name as [suggest] compares it. */
    fun artistKey(name: String): String = nameKey(name)

    /** Every way to read [rawTitle] as "A - B", its extras removed first; empty without a " - " outside brackets. */
    fun sides(rawTitle: String, rules: TitleRules): List<Pair<String, String>> {
        val first = suggest(rawTitle, "", rules.copy(enabled = true, order = TitleOrder.ArtistFirst))
        return if (first.artist.isEmpty()) emptyList() else cuts("${first.artist} - ${first.title}")
    }

    /** 4. Artist and title from "A - B", using the uploader as evidence for which is which. */
    private fun split(
        text: String,
        uploader: String,
        order: TitleOrder,
        original: String,
        removed: List<String>,
        knownArtists: Set<String>,
        names: ArtistNames?,
        review: Boolean,
    ): TitleSuggestion {
        val unsure = review
        fun result(artist: String, title: String, review: Boolean): TitleSuggestion {
            // “Title” or 【Title】 with nothing beside it: the marks aren't part of the name.
            val name = title.trim().let { whole ->
                QUOTED.find(whole)?.groupValues?.drop(1)?.firstOrNull { it.isNotEmpty() }
                    ?: bracketSegments(whole)?.singleOrNull()?.takeIf { artist.isNotBlank() && whole.first() in "《〈【「『" }?.inner
                    ?: QUOTED_FIRST.find(whole)?.let { it.groupValues[1] + it.groupValues[2] + it.groupValues[3] }
                    ?: whole
            }.trim().ifEmpty { title.trim() }
            return TitleSuggestion(
                original = original,
                artist = artist.trim(),
                title = name,
                removed = removed,
                needsReview = review || unsure,
                changed = name != original.trim() || artist.trim() != uploader,
            )
        }

        val candidates = cuts(text.replace(CLOSE_DASH, "$1 - "))
        if (candidates.isEmpty()) return result(uploader, text, review = false)

        val uploaderKey = nameKey(uploader)
        if (uploaderKey.length >= 2) {
            // The uploader is one side: that side is the artist, whatever the order setting says.
            candidates.firstOrNull { sameArtist(nameKey(it.first), uploaderKey) }?.let { (left, right) ->
                return result(left, right, review = false)
            }
            candidates.lastOrNull { sameArtist(nameKey(it.second), uploaderKey) }?.let { (left, right) ->
                return result(right, left, review = false)
            }
        }
        candidates.singleOrNull()?.let { (left, right) ->
            if (TitleExtras.isOnlyTail(right)) return result(uploader, left, review = true)
        }
        // “Title” - Artist: the title is the one in quotes.
        if (order == TitleOrder.Automatic && candidates.size == 1) {
            val (left, right) = candidates[0]
            fun marked(side: String) = QUOTED.matches(side) || side.startsWith('《') && side.endsWith('》')
            if (marked(left) && !marked(right)) return result(right, left, review = false)
        }
        // An artist who's already in the library, on one side only.
        if (order == TitleOrder.Automatic && knownArtists.isNotEmpty() && candidates.size == 1) {
            val (left, right) = candidates[0]
            if (nameKey(right) in knownArtists && nameKey(left) !in knownArtists) return result(right, left, review = false)
        }
        if (order == TitleOrder.Automatic && names != null) {
            byNames(candidates, names)?.let { (artist, title) -> return result(artist, title, review = false) }
        }
        val several = candidates.size > 1
        return when (order) {
            // Artists rarely have " - " in their name, titles more often: split at the first one.
            TitleOrder.Automatic, TitleOrder.ArtistFirst -> candidates.first().let { (left, right) ->
                result(left, right, review = several && order == TitleOrder.Automatic)
            }
            TitleOrder.TitleFirst -> candidates.last().let { (left, right) -> result(right, left, review = several) }
        }
    }

    /** Artist and title by who made what, then by which side is more an artist's name than a title; null when that doesn't tell. */
    private fun byNames(candidates: List<Pair<String, String>>, names: ArtistNames): Pair<String, String>? {
        fun made(artist: String, title: String): Boolean =
            artistForms(artist).any { by -> titleForms(title).any { names.made(by, it) } }
        fun artistness(side: String): Int = artistForms(side).maxOf { names.known(it) - names.titled(it) }
        fun surelyArtist(side: String) = artistForms(side).any { names.titled(it) <= RARELY_A_TITLE && names.known(it) - names.titled(it) >= AN_ARTIST }

        for ((left, right) in candidates) {
            val forward = made(left, right)
            val backward = made(right, left)
            if (forward && backward) return if (artistness(right) >= artistness(left) + CLEARLY_MORE) right to left else left to right
            if (forward) return left to right
            if (backward && artistness(right) + CLEARLY_MORE > artistness(left)) return right to left
        }
        if (candidates.size > 1) return candidates.firstOrNull { surelyArtist(it.first) && !surelyArtist(it.second) }
        val (left, right) = candidates[0]
        return if (surelyArtist(right) && artistness(right) >= artistness(left) + CLEARLY_MORE) right to left else null
    }

    /** How an artist may be written in the table: "周杰倫 Jay Chou" as either name, "A feat. B" and "BTS (방탄소년단)" as the first. */
    private fun artistForms(side: String): Set<String> {
        // "She And Him" is "She & Him", and only the word counts when names are compared.
        val whole = AND.replace(side, " & ")
        val first = END_NOTE.replace(GUEST.split(side, 2)[0], "")
        val latin = NOT_LATIN.replace(first, " ").trim()
        val other = LATIN.replace(first, "").trim()
        return if (latin.any(Char::isLetter) && other.any(Char::isLetter)) setOf(side, whole, first, latin, other) else setOf(side, whole, first)
    }

    private fun titleForms(side: String): Set<String> = artistForms(END_NOTE.replace(side, "").ifEmpty { side }) + side

    private class Segment(val text: String, /** The text inside, for a bracketed segment. */ val inner: String?)

    /** The title cut into plain text and top-level bracketed parts; null if the brackets don't match. */
    private fun bracketSegments(text: String): List<Segment>? {
        val segments = ArrayList<Segment>()
        val stack = ArrayDeque<Char>()
        var start = 0
        var openAt = -1
        for ((i, c) in text.withIndex()) {
            val open = OPEN.indexOf(c)
            val close = CLOSE.indexOf(c)
            when {
                open >= 0 -> {
                    if (stack.isEmpty()) {
                        if (i > start) segments += Segment(text.substring(start, i), null)
                        openAt = i
                    }
                    stack.addLast(CLOSE[open])
                }
                close >= 0 -> {
                    if (stack.isEmpty() || stack.removeLast() != c) return null
                    if (stack.isEmpty()) {
                        // With the space before it, so removing it leaves no double space.
                        segments += Segment(text.substring(openAt, i + 1), text.substring(openAt + 1, i))
                        start = i + 1
                    }
                }
            }
        }
        if (stack.isNotEmpty()) return null
        if (start < text.length) segments += Segment(text.substring(start), null)
        return segments
    }

    /**
     * Each separator gives a candidate: everything before it and everything after.
     * Only separators outside brackets count: "Song (A - B Remix)" is one title.
     */
    private fun cuts(text: String): List<Pair<String, String>> =
        topLevelSeparators(text).map { range -> text.substring(0, range.first).trim() to text.substring(range.last + 1).trim() }
            .filter { (left, right) -> left.isNotEmpty() && right.isNotEmpty() }

    private fun topLevelSeparators(text: String): List<IntRange> = topLevel(SEPARATOR, text)

    private fun topLevel(separator: Regex, text: String): List<IntRange> {
        val depthAt = IntArray(text.length + 1)
        var depth = 0
        for ((i, c) in text.withIndex()) {
            if (OPEN.indexOf(c) >= 0) depth++
            depthAt[i] = depth
            if (CLOSE.indexOf(c) >= 0) depth = (depth - 1).coerceAtLeast(0)
        }
        return separator.findAll(text).map { it.range }.filter { depthAt[it.first] == 0 }.toList()
    }

    /** Case, accents, spacing and punctuation don't matter when comparing phrases. */
    fun phraseKey(phrase: String): String =
        stripAccents(phrase).lowercase().replace(PHRASE_GAPS, " ").trim()

    private fun nameKey(name: String): String =
        stripAccents(name).lowercase()
            .removeSuffix(" - topic")
            .replace(CHANNEL_WORDS, "")
            .filter { it.isLetterOrDigit() }

    /** Equal, or one starts with the other and they're nearly as long ("Juice WRLD" / "JuiceWRLD999"). */
    private fun sameArtist(side: String, uploader: String): Boolean {
        if (side.isEmpty()) return false
        if (side == uploader) return true
        val (short, long) = if (side.length <= uploader.length) side to uploader else uploader to side
        return short.length >= 4 && long.startsWith(short) && short.length * 10 >= long.length * 6
    }

    private fun stripAccents(text: String): String =
        Normalizer.normalize(text, Normalizer.Form.NFD).replace(ACCENTS, "")
}
