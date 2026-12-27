package com.biasnil.audioforge.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class TitleCleanerTest {
    /** A few artists as the real table has them: how well known, and how often a title. */
    private object Names : ArtistNames {
        private val artists = mapOf(
            "Ed Sheeran" to (13 to 0), "Perfect" to (11 to 8), "Prince" to (15 to 5), "Kiss" to (15 to 8), "Olivia Dean" to (10 to 1),
            "Lost" to (11 to 10), "Fall" to (14 to 9), "周杰倫" to (12 to 1), "Jay Chou" to (11 to 0), "晴天" to (5 to 5),
        )
        private val made = setOf("Ed Sheeran" to "Perfect", "Prince" to "Kiss")
        override fun known(name: String) = artists[name]?.first ?: 0
        override fun titled(name: String) = artists[name]?.second ?: 0
        override fun made(artist: String, title: String) = artist to title in made
    }

    private fun byNames(title: String, rules: TitleRules = this.rules) =
        TitleCleaner.suggest(title, "", rules, names = Names).let { it.artist to it.title }

    @Test
    fun whoMadeWhatTellsTheOrder() {
        assertEquals("Ed Sheeran" to "Perfect", byNames("Perfect - Ed Sheeran (Lyrics)"))
        assertEquals("Ed Sheeran" to "Perfect", byNames("Ed Sheeran - Perfect"))
        assertEquals("Prince" to "Kiss", byNames("Kiss - Prince"))
        assertEquals("Prince" to "Kiss", byNames("Prince - Kiss (Live)").copy(second = "Kiss"))
        assertEquals("Ed Sheeran & Beyoncé" to "Perfect (Duet)", byNames("Perfect (Duet) - Ed Sheeran & Beyoncé"))
    }

    @Test
    fun aKnownArtistOnTheRightIsTheArtist() {
        assertEquals("Olivia Dean" to "Man I Need", byNames("Man I Need - Olivia Dean"))
        assertEquals("周杰倫 Jay Chou" to "晴天 Sunny Day", byNames("晴天 Sunny Day - 周杰倫 Jay Chou"))
    }

    @Test
    fun aBandCalledLikeManySongsChangesNothing() {
        assertEquals("Lunexis" to "Lost", byNames("Lunexis - Lost"))
        assertEquals("Rad Mils" to "Fall", byNames("Rad Mils - Fall"))
        assertEquals("Nobody Knows Them" to "Some Song", byNames("Nobody Knows Them - Some Song"))
    }

    @Test
    fun theOrderSettingWinsOverTheNames() =
        assertEquals("Perfect" to "Ed Sheeran", byNames("Perfect - Ed Sheeran", rules.copy(order = TitleOrder.ArtistFirst)))

    private val rules = TitleRules()

    private fun suggest(title: String, uploader: String = "", rules: TitleRules = this.rules) =
        TitleCleaner.suggest(title, uploader, rules)

    @Test
    fun artistFirstWithOfficialVideo() {
        val s = suggest("Ed Sheeran - Perfect (Official Music Video)", "Ed Sheeran")
        assertEquals("Ed Sheeran", s.artist)
        assertEquals("Perfect", s.title)
        assertEquals(listOf("Official Music Video"), s.removed)
        assertFalse(s.needsReview)
        assertTrue(s.changed)
    }

    @Test
    fun titleFirstFromUploaderEvidence() {
        val s = suggest("Perfect - Ed Sheeran", "Ed Sheeran")
        assertEquals("Ed Sheeran", s.artist)
        assertEquals("Perfect", s.title)
    }

    @Test
    fun topicChannelCountsAsTheArtist() {
        val s = suggest("Robbery - Juice WRLD", "Juice WRLD - Topic")
        assertEquals("Juice WRLD", s.artist)
        assertEquals("Robbery", s.title)
    }

    @Test
    fun noEvidenceDefaultsToArtistFirst() {
        val s = suggest("Juice WRLD - Robbery", "Some Label")
        assertEquals("Juice WRLD", s.artist)
        assertEquals("Robbery", s.title)
        assertFalse(s.needsReview)
    }

    @Test
    fun hyphenInsideANameIsNotASeparator() {
        val s = suggest("A-ha - Take On Me", "")
        assertEquals("A-ha", s.artist)
        assertEquals("Take On Me", s.title)
    }

    @Test
    fun severalSeparatorsWithoutEvidenceAsksForReview() {
        val s = suggest("Artist - Song - Extended", "")
        assertEquals("Artist", s.artist)
        assertEquals("Song - Extended", s.title)
        assertTrue(s.needsReview)
    }

    @Test
    fun remixFeaturedAndLiveStay() {
        assertEquals("Song (feat. Someone)", suggest("Artist - Song (feat. Someone) [Official Video]").title)
        assertEquals("Song (Remix)", suggest("Artist - Song (Remix)").title)
        assertEquals("Song (Live at Wembley)", suggest("Artist - Song (Live at Wembley)").title)
        for (kept in listOf("Song (8D Audio)", "Song (Video Edit)", "Song (Official Live Video)", "Song (Chinese Version)", "Song (Acoustic)", "Song (From \"Zootopia 2\")")) {
            assertEquals(kept, suggest("Artist - $kept").title)
        }
    }

    private fun check(name: String, uploader: String, title: String, artist: String, known: Set<String> = emptySet()) {
        val s = TitleCleaner.suggest(name, uploader, rules, known)
        assertEquals(title, s.title)
        assertEquals(artist, s.artist)
        assertFalse(name, s.needsReview)
    }

    @Test
    fun otherFormsOfThePhrasesGoToo() {
        for (extra in listOf(
            "(Official Video HD)", "[Official 4K Music Video]", "(Lyrics Video)", "(Clip Officiel)", "(Video Oficial)", "(Color Coded Lyrics)",
            "(JPN_ROM_ENG)", "【動態歌詞MV】", "【高音質|動態歌詞Lyrics】♫", "(華納 Official 高畫質 HD 官方完整版 MV)", "Official Music Video", "Official MV",
            "官方完整版 MV", "Lyrics", "| Lyric Video", "｜Official Music Video", "(電影《太空潛航者》中文主題曲)", "Official MV - 電影「你的婚禮」插曲",
        )) check("Artist - Song $extra", "Label", "Song", "Artist")
    }

    @Test
    fun wordsOfASongsNameStay() {
        for (name in listOf("Don't Stop The Music", "Last Dance", "Video Games", "Audio", "Lyrics", "#Beautiful", "Internet Video", "\"Heroes\" Live", "Clip")) {
            assertEquals(name, suggest("Artist - $name").title)
        }
        assertEquals("Don't Stop The Music", suggest("Artist - Don't Stop The Music Official Video").title)
        assertEquals("Artist - Official Video", suggest("Artist - Official Video", "Artist").let { "${it.artist} - ${it.title}" })
    }

    @Test
    fun titleInBracketsAfterTheArtist() {
        check("周杰倫 Jay Chou【晴天 Sunny Day】-Official Music Video", "周杰倫 Jay Chou", "晴天 Sunny Day", "周杰倫 Jay Chou")
        // The channel's spelling, so the artist isn't there twice.
        check("Eric周興哲《以後別做朋友》Official Music Video", "周興哲 Eric Chou", "以後別做朋友", "周興哲 Eric Chou")
        check("BTS (방탄소년단) ‘SWIM’ Official MV", "HYBE LABELS", "SWIM", "BTS (방탄소년단)")
        check("“Golden” Official Lyric Video | KPop Demon Hunters | Sony Animation", "Sony Pictures Animation", "Golden", "Sony Pictures Animation")
        check("《K歌之王》陳奕迅 Eason Chan【Official MV】", "Eason Chan", "K歌之王", "Eason Chan")
        // Without extras, brackets may be anything.
        assertEquals("【Ado】unravel", suggest("【Ado】unravel", "Ado").title)
    }

    @Test
    fun aLineOfTheLyricsIsNotTheName() {
        check("en - 妥協「愛到妥協到頭來還是無解  綁着你不讓你飛」【動態歌詞】♪", "4Leaf Music", "妥協", "en")
        assertEquals("海 (大海)", suggest("張雨生 - 海 (大海)").title)
    }

    @Test
    fun whatFollowsABar() {
        check("Passenger | Let Her Go (Official Video)", "Passenger", "Let Her Go", "Passenger")
        check("RISE (ft. Mako) | Worlds 2018 - League of Legends", "League of Legends", "RISE (ft. Mako)", "League of Legends")
        check("RUMI & JINU - Free (Lyrics) | KPop Demon Hunters", "7clouds", "Free", "RUMI & JINU")
        assertEquals("Song | Live at Wembley", suggest("Artist - Song | Live at Wembley").title)
    }

    @Test
    fun theChannelBeforeABarIsNotTheWholeName() {
        check("BAD BUNNY - CARO | X100PRE (Official Video)", "Bad Bunny", "CARO", "BAD BUNNY")
        check("CARO | Bad Bunny", "Bad Bunny", "CARO", "Bad Bunny")
        check("Yellow | Coldplay - Live", "Coldplay", "Yellow", "Coldplay")
    }

    @Test
    fun malayWordsAboutTheVideoGo() {
        for (extra in listOf("(Official Lirik Video)", "(Lirik)", "[Lirik Video]", "(Muzik Video Rasmi)", "(Video Lirik Resmi)", "Official Lirik Video", "Lirik Video", "Lirik")) {
            check("Artist - Song $extra", "Label", "Song", "Artist")
        }
        assertEquals("Lirik", suggest("Artist - Lirik").title)
        assertEquals("Muzik", suggest("Artist - Muzik").title)
    }

    @Test
    fun onlyATitleBeforeTheExtras() {
        assertEquals("Label" to "Pesamale", suggest("Pesamale - Official Lyric Video | Some Film", "Label").let { it.artist to it.title })
        assertEquals("Label" to "Pesamale", suggest("Pesamale - Official Lyrics", "Label").let { it.artist to it.title })
        assertEquals("Song", suggest("Artist - Song - Official Lyrics").title)
        assertEquals("Label" to "Pesamale", suggest("Pesamale - Official Video", "Label").let { it.artist to it.title })
        assertTrue(suggest("Pesamale - Official Video", "Label").needsReview)
        assertEquals("Official Lyric Video", suggest("Artist - Official Lyric Video", "Artist").title)
    }

    @Test
    fun anApostropheInsideAQuotedName() {
        check("BTS '00:00 (Zero O'Clock)' Lyrics", "Label", "00:00 (Zero O'Clock)", "BTS")
        check("BTS ‘00:00 (Zero O’Clock)’ Official MV", "Label", "00:00 (Zero O’Clock)", "BTS")
        check("BTS 'SWIM' Official MV", "Label", "SWIM", "BTS")
        assertEquals("Don't Stop", suggest("Artist - 'Don't Stop'").title)
    }

    @Test
    fun anArtistInTheLibraryIsTheArtist() {
        check("Man I Need - Olivia Dean (Lyrics)", "Pizza Music", "Man I Need", "Olivia Dean", setOf(TitleCleaner.artistKey("Olivia Dean")))
        check("Olivia Dean - Man I Need (Lyrics)", "Pizza Music", "Man I Need", "Olivia Dean", setOf(TitleCleaner.artistKey("Olivia Dean")))
        check("“Cry” - Cigarettes After Sex", "Someone", "Cry", "Cigarettes After Sex")
    }

    @Test
    fun aPhraseTurnedOffStaysEverywhere() {
        val off = TitleRules(disabled = setOf("Lyrics"))
        assertEquals("Song (Lyrics)", suggest("A - Song (Lyrics)", rules = off).title)
        assertEquals("Song Lyrics", suggest("A - Song Lyrics", rules = off).title)
    }

    @Test
    fun oddNamesAreReadQuickly() {
        val started = System.nanoTime()
        for (part in listOf("「", "《a》 ", "♪", "| ", " - ", "#a ", "official ", "電影", "( ", "' ")) suggest(part.repeat(500 / part.length), "Up")
        assertTrue((System.nanoTime() - started) / 1_000_000 < 3000)
    }

    @Test
    fun separatorInsideBracketsIsIgnored() {
        val s = suggest("Song (A - B Remix)", "Uploader")
        assertEquals("Uploader", s.artist)
        assertEquals("Song (A - B Remix)", s.title)
    }

    @Test
    fun allBracketKindsAndCjk() {
        assertEquals("Song", suggest("Artist - Song [Lyrics]").title)
        assertEquals("Song", suggest("Artist - Song {Official Audio}").title)
        assertEquals("歌", suggest("歌手 - 歌【MV】").title)
        assertEquals("歌手", suggest("歌手 - 歌【MV】").artist)
    }

    @Test
    fun caseAndSpacingDoNotMatter() {
        assertEquals("Song", suggest("Artist - Song (  official   VIDEO )").title)
    }

    @Test
    fun unmatchedBracketsKeepTheTitle() {
        val s = suggest("Artist - Song (Official Video", "")
        assertEquals("Song (Official Video", s.title)
        assertTrue(s.needsReview)
    }

    @Test
    fun noSeparatorKeepsTitleAndUsesUploader() {
        val s = suggest("Just A Title (Official Video)", "Channel")
        assertEquals("Channel", s.artist)
        assertEquals("Just A Title", s.title)
    }

    @Test
    fun onlyBracketsLeavesTheOriginal() {
        assertEquals("(Official Video)", suggest("(Official Video)", "X").title)
    }

    @Test
    fun disabledChangesNothing() {
        val s = suggest("Ed Sheeran - Perfect (Official Music Video)", "Ed Sheeran", TitleRules(enabled = false))
        assertEquals("Ed Sheeran - Perfect (Official Music Video)", s.title)
        assertFalse(s.changed)
    }

    @Test
    fun customAndDisabledPhrases() {
        val custom = TitleRules(custom = listOf("Visualiser Clip"), disabled = setOf("Explicit"))
        assertEquals("Song", suggest("A - Song (Visualiser Clip)", rules = custom).title)
        assertEquals("Song (Explicit)", suggest("A - Song (Explicit)", rules = custom).title)
    }

    @Test
    fun forcedTitleFirst() {
        val s = suggest("Song - Artist", "", TitleRules(order = TitleOrder.TitleFirst))
        assertEquals("Artist", s.artist)
        assertEquals("Song", s.title)
    }

    @Test
    fun accentedUploaderMatches() {
        val s = suggest("Canción - Beyoncé", "Beyonce")
        assertEquals("Beyoncé", s.artist)
        assertEquals("Canción", s.title)
    }

    @Test
    fun hugeInputIsLeftAlone() {
        val long = "A - " + "x".repeat(10_000)
        assertEquals(long, suggest(long).title)
    }

    @Test
    fun emptyInput() {
        val s = suggest("", "Up")
        assertEquals("", s.title)
        assertEquals("Up", s.artist)
    }
}
