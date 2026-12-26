package com.biasnil.audioforge.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class LookupNamesTest {
    private val rules = TitleRules()

    @Test
    fun lyricsVideoFromAChannelIsCleaned() {
        val names = lookupNames("NSYNC - Bye Bye Bye (Lyrics) (Deadpool & Wolverine)", "7clouds", rules)
        assertTrue(names.cleaned)
        assertEquals("NSYNC", names.artist)
        assertEquals("Bye Bye Bye (Deadpool & Wolverine)", names.title)
        // Then without the leftover bracket, then as typed.
        assertEquals("Bye Bye Bye" to "NSYNC", names.searches[1])
        assertEquals("NSYNC - Bye Bye Bye (Lyrics) (Deadpool & Wolverine)" to "7clouds", names.searches.last())
    }

    @Test
    fun emptyArtistIsTakenFromTheTitle() {
        val names = lookupNames("Juice WRLD - Robbery", "", rules)
        assertTrue(names.cleaned)
        assertEquals("Juice WRLD", names.artist)
        assertEquals("Robbery", names.title)
    }

    @Test
    fun onlyBracketExtrasKeepTheArtist() {
        val names = lookupNames("Perfect (Official Video)", "Ed Sheeran", rules)
        assertTrue(names.cleaned)
        assertEquals("Perfect" to "Ed Sheeran", names.title to names.artist)
    }

    @Test
    fun cleanTagsStayAsTheyAre() {
        val names = lookupNames("Perfect", "Ed Sheeran", rules)
        assertFalse(names.cleaned)
        assertEquals(listOf("Perfect" to "Ed Sheeran"), names.searches)
    }

    @Test
    fun versionAfterADashIsNotAnArtist() {
        val names = lookupNames("Bohemian Rhapsody - Remastered 2011", "Queen", rules)
        assertFalse(names.cleaned)
        assertEquals("Bohemian Rhapsody - Remastered 2011" to "Queen", names.searches.first())
    }

    @Test
    fun aGuessedSplitIsOnlyTriedAsASearch() {
        val names = lookupNames("Some Song - Other Part", "Real Artist", rules)
        assertFalse(names.cleaned)
        assertEquals("Some Song - Other Part" to "Real Artist", names.searches.first())
        assertTrue(names.searches.contains("Other Part" to "Some Song"))
    }

    @Test
    fun liveInBracketsStillCleans() {
        val names = lookupNames("Artist - Song (Live) (Lyrics)", "Lyrics Channel", rules)
        assertTrue(names.cleaned)
        assertEquals("Song (Live)" to "Artist", names.title to names.artist)
    }

    @Test
    fun worksWhenSmartTitlesAreOffForDownloads() {
        assertTrue(lookupNames("NSYNC - Bye Bye Bye (Lyrics)", "7clouds", TitleRules(enabled = false)).cleaned)
    }

    private fun check(title: String, artist: String, newTitle: String, newArtist: String, review: Boolean) {
        val names = lookupNames(title, artist, rules)
        assertTrue(title, names.cleaned)
        assertEquals(newTitle to newArtist, names.title to names.artist)
        assertEquals(title, review, names.needsReview)
    }

    @Test
    fun trackNumberIsNeverTheArtist() {
        check("01 - Bohemian Rhapsody", "", "Bohemian Rhapsody", "", review = false)
        check("01 - Queen - Bohemian Rhapsody", "", "Bohemian Rhapsody", "Queen", review = true)
        check("01 - Queen - Bohemian Rhapsody", "Queen", "Bohemian Rhapsody", "Queen", review = false)
        check("07. Clocks", "", "Clocks", "", review = false)
        // Without a leading zero it may be the song's name.
        check("22 - Taylor Swift", "", "Taylor Swift", "", review = true)
        assertFalse(lookupNames("1999 - Prince", "", rules).cleaned)
        assertFalse(lookupNames("7 Rings", "", rules).cleaned)
    }

    @Test
    fun aNumberCanBeANameAndATaggedNumberStays() {
        check("311 - Amber", "311", "Amber", "311", review = false)
        check("99 - Toto", "Toto", "99", "Toto", review = false)
        assertFalse(lookupNames("3. Adagio", "Beethoven", rules).cleaned)
    }

    @Test
    fun guessedArtistsNeedALook() {
        check("Symphony No. 5 - Allegro con brio", "", "Allegro con brio", "Symphony No. 5", review = true)
        check("Nocturne No. 2 - Chopin (HD)", "Arthur Rubinstein", "Chopin", "Nocturne No. 2", review = true)
        check("NSYNC - Bye Bye Bye (Lyrics)", "7clouds", "Bye Bye Bye", "NSYNC", review = true)
    }

    @Test
    fun anArtistTagThatMatchesOneSideIsKept() {
        check("Queen - Under Pressure (Official Video)", "Queen & David Bowie", "Under Pressure", "Queen & David Bowie", review = false)
        check("Stan - Eminem", "Eminem feat. Dido", "Stan", "Eminem feat. Dido", review = false)
        check("Dido - Stan (Audio)", "Eminem, Dido", "Stan", "Eminem, Dido", review = false)
        check("BEYONCE - Halo", "Beyonc\u00e9", "Halo", "Beyonc\u00e9", review = false)
        check("AC/DC - Thunderstruck", "AC/DC", "Thunderstruck", "AC/DC", review = false)
        // Only looks alike: kept as well, but worth a look.
        // What stands after the artist is part of the song's name, never thrown away.
        check("Bohemian Rhapsody - Queen (Live at Wembley)", "Queen", "Bohemian Rhapsody (Live at Wembley)", "Queen", review = false)
        check("Smooth - Santana (feat. Rob Thomas)", "Santana", "Smooth (feat. Rob Thomas)", "Santana", review = false)
        check("Believe - Cher (Club Remix)", "Cher", "Believe (Club Remix)", "Cher", review = false)
        check("稻香 - 周杰倫 (Live)", "周杰倫", "稻香 (Live)", "周杰倫", review = false)
        check("Blue Monday - New Order [1988 Remix]", "New Order", "Blue Monday [1988 Remix]", "New Order", review = false)
        check("Queen (Live) - Under Pressure", "Queen", "Under Pressure (Live)", "Queen", review = false)
        assertFalse(lookupNames("Hallelujah - Jeff Buckley - Live", "Jeff Buckley", rules).let { it.cleaned && !it.title.contains("Live") })
        // A channel's name gives way to the artist's own.
        check("Adele - Hello (Official Music Video)", "AdeleVEVO", "Hello", "Adele", review = false)
        check("Adele - Hello (Official Video)", "Adele - Topic", "Hello", "Adele", review = false)
        check("Ed Sheeran - Perfect (Official Music Video)", "Ed Sheeran Official", "Perfect", "Ed Sheeran", review = false)
        check("Juice WRLD - Robbery (Audio)", "JuiceWRLD999", "Robbery", "JuiceWRLD999", review = true)
        check("Love - Seven (HD)", "Courtney Love", "Seven", "Courtney Love", review = true)
    }

    @Test
    fun extrasAloneNeedNoLook() {
        assertFalse(lookupNames("Perfect (Official Video)", "Ed Sheeran", rules).needsReview)
        assertFalse(lookupNames("Perfect", "Ed Sheeran", rules).needsReview)
    }
}
