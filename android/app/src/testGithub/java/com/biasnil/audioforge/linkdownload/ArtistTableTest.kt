package com.biasnil.audioforge.linkdownload

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer

/** The table as it's bundled: the app has to find what tools/artist_table.py put in. */
class ArtistTableTest {
    private val bytes = File("src/github/assets/artists.names").readBytes()
    private val table = ArtistTable(ByteBuffer.wrap(bytes))

    @Test
    fun knowsArtistsInAnyWriting() {
        for (name in listOf("Ed Sheeran", "ed  sheeran", "Beyoncé", "Beyonce", "The Beatles", "Beatles", "周杰倫", "周杰伦", "Jay Chou", "ヨルシカ", "BTS", "방탄소년단", "Земфира"))
            assertTrue(name, table.known(name) >= 6)
        for (name in listOf("", "!?", "zzqqxxyy", "Shape of You")) assertEquals(name, 0, table.known(name))
    }

    @Test
    fun knowsWhoMadeWhat() {
        assertTrue(table.made("Prince", "Kiss") && table.made("Ed Sheeran", "Perfect") && table.made("Adele", "HELLO"))
        assertFalse(table.made("Kiss", "Prince") || table.made("Perfect", "Ed Sheeran") || table.made("Hello", "Adele"))
    }

    @Test
    fun knowsWhichNamesAreMostlyTitles() {
        assertTrue(table.titled("Lost") > 8 && table.titled("Fall") > 5)
        assertTrue(table.titled("Ed Sheeran") <= 1)
    }

    @Test
    fun namesThatArentThereAreHardlyEverFound() =
        assertTrue((0 until 20_000).count { table.known("nobody at all $it") > 0 || table.made("nobody $it", "nothing $it") } < 10)

    @Test
    fun aDamagedTableIsRefused() {
        assertThrows(IllegalArgumentException::class.java) { ArtistTable(ByteBuffer.wrap(bytes.copyOf(bytes.size - 1))) }
        assertThrows(IllegalArgumentException::class.java) { ArtistTable(ByteBuffer.wrap(ByteArray(64))) }
    }
}
