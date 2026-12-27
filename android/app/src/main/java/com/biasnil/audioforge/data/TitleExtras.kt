package com.biasnil.audioforge.data

import java.text.Normalizer

/**
 * What video sites add to a song's name, found by its words and not by a
 * fixed list: "(Official 4K Music Video)", "【高音質|動態歌詞】",
 * "... Official MV", "電影《...》主題曲", a quoted line of the lyrics.
 * Anything with a word that isn't known here stays: remixes, live and cover
 * versions, featured artists. Pure Kotlin, no Android.
 */
internal object TitleExtras {
    /** Say that it's a video or its quality; one is needed for a bracket to go. */
    private val STRONG = listOf(
        "video", "vídeo", "audio", "lyric", "lyrics", "lirik", "mv", "m/v", "visual", "visuals", "visualizer", "visualiser", "videolizer",
        "visualization", "hd", "hq", "uhd", "4k", "1080p", "720p", "subs", "legendado", "letra", "paroles", "clip officiel",
        "動態歌詞", "动态歌词", "歌詞", "歌词", "高音質", "高音质", "高畫質", "高画质", "高清", "無損", "无损", "字幕", "音質", "音质", "去雜音", "去杂音",
    )

    /** May stand next to a strong one, and mean nothing by themselves. */
    private val WEAK = listOf(
        "official", "officiel", "oficial", "rasmi", "resmi", "music", "muzik", "musik", "full", "animated", "dance", "performance", "explicit", "color", "colour", "coded",
        "with", "and", "x", "chinese", "english", "pinyin", "romaji", "romanized", "eng", "rom", "kan", "han", "jpn", "kor",
        "官方", "完整版", "完整", "首播", "華納", "华纳", "版",
    )
    private val LANGUAGES = setOf("chinese", "english", "pinyin", "romaji", "romanized", "eng", "rom", "kan", "han", "jpn", "kor")

    private fun words(list: List<String>) = Regex(
        list.sortedByDescending { it.length }.joinToString("|") { word ->
            if (word[0].code < 0x250) """(?<![\p{IsLatin}\d])${Regex.escape(word)}(?![\p{IsLatin}\d])""" else Regex.escape(word)
        },
    )
    private val STRONG_WORDS = words(STRONG)
    private val WEAK_WORDS = words(WEAK)

    private const val THEME = "主題曲|主题曲|主題歌|片尾曲|片頭曲|片头曲|插曲|推廣曲|推广曲|宣傳曲|宣传曲|心動曲|心动曲"
    private val THEME_WORD = Regex("$THEME|(?i:theme song of)")
    /** "- 電影《...》主題曲" at the end: where the song was used, not its name. */
    private val THEME_TAIL = Regex("""[\s\-–—:：|｜]*(?:\p{IsHan}+|Netflix)?\s?(?:《[^《》]+》|〈[^〈〉]+〉|「[^「」]+」|『[^『』]+』|【[^【】]+】|“[^“”]+”)[^\-–—|｜《「『【]{0,12}?(?:$THEME)\S{0,12}$""")

    private const val I = "(?i)"
    private const val KIND = """(?:video|audio|m/?v|visuali[sz]er|clip)"""
    /** Extras that are clear without brackets. "Official" or "lyric" has to be there, so "Stop The Music" keeps its name. */
    private val TAILS = listOf(
        Regex("""$I(?<![\p{IsLatin}\d])official\s+(?:(?:hd|4k|animated|performance|dance|stage|english)\s+)*(?:(?:music|lyrics?|lirik)\s+)?$KIND(?:\s+(?:hd|4k))*$"""),
        Regex("""$I(?<![\p{IsLatin}\d])(?:(?:lyrics?|lirik)\s+(?:video|visuali[sz]er)(?:\s+with\s+subs)?|with\s+lyrics|(?:chinese\s+)?(?:pinyin|romanized|english)\s+lyrics)$"""),
        Regex("""$I(?<![\p{IsLatin}\d])official\s+(?:lyrics|lirik)$"""),
        Regex("""$I(?:official\s*)?官方\s*(?:完整版?|高[畫画]?[質质清]|official|hd|\s)*(?:mv)?(?:首播)?$"""),
        Regex("""(?:動態歌詞|动态歌词)(?:版|\s*(?i:mv|lyrics))?$"""),
    )
    private val MIDDLE = Regex("""$I(?<![\p{IsLatin}\d])official\s+(?:(?:music|lyrics?|lirik)\s+)?$KIND(?![\p{IsLatin}\d])""")
    /** "... Official Music Video - 末日版": which version it is comes after the extras. */
    private val BEFORE_VERSION = Regex("""$I\s*official\s+(?:music\s+)?(?:video|mv)\s+[-–—]\s+(?=\S{1,12}版$)""")
    /** Only right after a closing bracket or quote ("【晴天】MV"), or for lyrics after "Artist - Title". */
    private val SHORT_TAIL = Regex("""$I(?<![\p{IsLatin}\d])(?:(?:music|performance)\s+video|m/?v|visuali[sz]er|lyrics|lirik|hd)$""")
    private val LYRICS_TAIL = Regex("""$I(?<=\s)(?:lyrics|lirik)$""")
    private val HASHTAGS = Regex("""(?:\s+#[\p{L}_][^\s#]*){2,}$""")
    private val NOTES = Regex("""\s*(?:[♪♫♬][^♪♫♬]{0,30})?[♪♫♬\x{1F3B5}\x{1F3B6}\s]*[♪♫♬\x{1F3B5}\x{1F3B6}]\s*$""")
    private val LONE_OFFICIAL = Regex("""$I[-–—]\s+official$""")
    private const val CLOSERS = ")]}）】」』》〉］\"”’'"
    private val EDGES = charArrayOf('-', '–', '—', '|', '｜', '┃', '丨', '+', '*', '/', ' ')

    /** Different recordings: never dropped with the rest of the name. */
    private val VERSION = Regex(
        """$I(?<![\p{IsLatin}])(?:live|remix|acoustic|cover|version|ver|session|sessions|remaster|remastered|edit|instrumental|karaoke|nightcore|sped|slowed|reverb|demo|mashup|unplugged|by)(?![\p{IsLatin}])|版|現場|现场""",
    )

    private fun plain(text: String) = Normalizer.normalize(text, Normalizer.Form.NFKC).lowercase().replace('_', ' ').replace('⧸', '/')

    /** Whether [inner], the text of one bracket, is only words about the video. [uploader]'s name may be in it too. */
    fun isExtra(inner: String, uploader: String): Boolean {
        var text = plain(inner).trim()
        if (text == "official" || text == "官方") return true
        val channel = plain(uploader).trim()
        if (channel.length >= 4) text = text.replace(channel, " ")
        val languages = text.split(Regex("""[\s/]+""")).filter { it.isNotEmpty() }
        if (languages.size >= 2 && languages.all { it in LANGUAGES }) return true
        val withoutStrong = STRONG_WORDS.replace(text, " ")
        if (withoutStrong == text) return false
        return WEAK_WORDS.replace(withoutStrong, " ").none { it.isLetterOrDigit() }
    }

    /** "(電影《...》主題曲)": what the song was used in. */
    fun isThemeNote(inner: String): Boolean = THEME_WORD.containsMatchIn(inner)

    /** A part between "|" that's only about where the song was used. */
    fun isThemePart(part: String): Boolean = THEME_TAIL.find(part)?.range?.first == 0 || part.startsWith("Theme Song of", ignoreCase = true)

    /** [text] without "Official Music Video" in the middle of it. */
    fun withoutMiddle(text: String): String = MIDDLE.replace(text, " ").replace(Regex("""\s+"""), " ").trim()

    /** A line of the lyrics in quotes, after "Artist - Title": a sentence, so long and with a pause in it. */
    fun isLyricLine(open: Char, inner: String): Boolean {
        if (open !in "「『【(（") return false
        val han = inner.count { Character.UnicodeScript.of(it.code) == Character.UnicodeScript.HAN }
        val pause = inner.trim().any { it.isWhitespace() || it in "，。,、" }
        return han >= 8 && pause && inner.none { it in 'a'..'z' || it in 'A'..'Z' }
    }

    /** [text] without the extras at its end; never empty, and never without the title in "Artist - Title". */
    fun withoutTail(text: String): String {
        var now = BEFORE_VERSION.replace(text, " ")
        while (true) {
            val next = (listOf(NOTES, HASHTAGS, THEME_TAIL) + TAILS).firstNotNullOfOrNull { cut(now, it) }
                ?: cut(now, SHORT_TAIL)?.takeIf { it.last() in CLOSERS }
                ?: cut(now, LYRICS_TAIL)?.takeIf { " - " in it || " – " in it || it.last() in CLOSERS }
                ?: return now
            now = next
        }
    }

    private fun cut(text: String, tail: Regex): String? {
        val at = tail.find(text)?.range?.first ?: return null
        val before = text.substring(0, at).trimEnd()
        val left = before.trimEnd(*EDGES)
        if (left.isEmpty() || LONE_OFFICIAL.containsMatchIn(left)) return null
        // "Artist - Official Video": the name would be gone, unless it's in brackets before it.
        val separator = before.length > left.length && before.last() in "-–—"
        if (separator && left.last() !in CLOSERS && " - " !in left) return null
        return left
    }

    fun isOnlyTail(text: String): Boolean = TAILS.any { it.find(text)?.range?.first == 0 }

    fun isVersion(text: String): Boolean = VERSION.containsMatchIn(text)
}
