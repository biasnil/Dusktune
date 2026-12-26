package com.biasnil.audioforge.linkdownload

import com.biasnil.audioforge.data.TitleRules
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.withContext
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.IOException

class LinkLookupTest {
    private val scope = CoroutineScope(Dispatchers.Unconfined)

    private fun entry(key: String, title: String = "Song $key", uploader: String = "", unavailable: Boolean = false) =
        LinkEntry("https://x/$key", title, uploader, null, key, unavailable = unavailable)

    private fun list(url: String, vararg keys: String) = LinkInfo(url, "List", keys.map { entry(it) })

    private fun LinkLookup.pickedKeys() = state.value.let { s -> s.info!!.entries.filter(s::isPicked).map { it.key } }

    @Test
    fun everythingAvailableIsPickedAtFirst() {
        val lookup = LinkLookup()
        lookup.look(scope, " https://a ") { LinkInfo(it, null, listOf(entry("1"), entry("2", unavailable = true))) }
        assertEquals("https://a", lookup.state.value.info!!.url)
        assertEquals(listOf("1"), lookup.pickedKeys())
    }

    @Test
    fun aFailedLookUpKeepsTheListAndThePicks() {
        val lookup = LinkLookup()
        lookup.look(scope, "https://a") { list(it, "1", "2", "3") }
        lookup.pickNone()
        lookup.pick(entry("2"), true)
        lookup.edit(entry("2"), SongTags("Artist", "Title"))
        lookup.look(scope, "https://b") { throw IOException("offline") }
        assertTrue(lookup.state.value.failed)
        assertFalse(lookup.state.value.looking)
        assertEquals(listOf("2"), lookup.pickedKeys())

        // The same link again keeps them too, and clears the error.
        lookup.look(scope, "https://a") { list(it, "1", "2", "3", "4") }
        assertFalse(lookup.state.value.failed)
        assertEquals(listOf("2"), lookup.pickedKeys())
        assertEquals(SongTags("Artist", "Title"), lookup.state.value.edits["2"])
    }

    @Test
    fun wordsAreASearchAndLinksAreNot() {
        for (link in listOf("https://youtu.be/abc", " http://x.org/a b", "youtu.be/abc", "www.youtube.com", "m.youtube.com/watch?v=1", "music.youtube.com/playlist?list=PL1")) {
            assertFalse(link, isSearch(link))
        }
        for (words in listOf("queen bohemian rhapsody", "Mr. Brightside", "AC/DC", "ac/dc back in black", "will.i.am", "S.O.S", "24/7", "周杰倫 晴天", "R.E.M./live song", "-1")) {
            assertTrue(words, isSearch(words))
        }
    }

    @Test
    fun aSearchStartsWithNothingPicked() {
        val lookup = LinkLookup()
        val results: suspend (String) -> LinkInfo = { LinkInfo(it, null, listOf(entry("1"), entry("2")), search = true) }
        lookup.look(scope, "some song", results)
        assertEquals(emptyList<String>(), lookup.pickedKeys())
        lookup.pick(entry("2"), true)
        lookup.look(scope, "some song", results) // again: keeps the pick
        assertEquals(listOf("2"), lookup.pickedKeys())
        lookup.look(scope, "another song", results)
        assertEquals(emptyList<String>(), lookup.pickedKeys())
        lookup.look(scope, "https://a") { list(it, "1", "2") } // a link picks all, as ever
        assertEquals(listOf("1", "2"), lookup.pickedKeys())
        // Back after the app was closed: the picks are still there.
        val back = LinkLookup(start = LinkLookupState(asked = "some song", picked = setOf("1")))
        back.look(scope, "some song", results)
        assertEquals(listOf("1"), back.pickedKeys())
    }

    @Test
    fun aSearchIsReadAsSeparateVideosWithoutStreams() {
        fun line(id: String, live: String, title: String, i: Int) =
            listOf("https://www.youtube.com/watch?v=$id", "some song", "0$i", "Queen - Topic", id, "https://i/$id.jpg", "360", live, title).joinToString("\t")
        val out = listOf(line("a", "", "One", 1), line("b", "is_live", "Radio", 2), line("c", "was_live", "Three\twith a tab", 3)).joinToString("\n")
        val found = readListing("some song", search = true, out = out)
        assertEquals(listOf("One", "Three\twith a tab"), found.entries.map { it.title })
        assertEquals("Queen", found.entries[0].uploader)
        assertEquals(360, found.entries[0].durationSeconds)
        assertNull(found.playlistTitle)
        assertNull(found.entries[0].playlistIndex)
        assertTrue(readListing("nothing", search = true, out = "").entries.isEmpty())
        // The same lines behind a link are a playlist.
        val list = readListing("https://list", search = false, out = out)
        assertEquals("some song", list.playlistTitle)
        assertEquals(listOf(1, 2, 3), list.entries.map { it.playlistIndex })
    }

    @Test
    fun anotherLinkStartsAgain() {
        val lookup = LinkLookup()
        lookup.look(scope, "https://a") { list(it, "1", "2") }
        lookup.pick(entry("1"), false)
        lookup.edit(entry("2"), SongTags("Artist", "Title"))
        lookup.look(scope, "https://b") { list(it, "1", "2") }
        assertEquals(listOf("1", "2"), lookup.pickedKeys())
        assertTrue(lookup.state.value.edits.isEmpty())
    }

    @Test
    fun aNewLookUpReplacesTheRunningOne() {
        val lookup = LinkLookup()
        val first = CompletableDeferred<LinkInfo>()
        val second = CompletableDeferred<LinkInfo>()
        // Like yt-dlp: still busy for a moment after it's cancelled, then an error of its own.
        lookup.look(scope, "https://a") { withContext(NonCancellable) { first.await() } }
        lookup.look(scope, "https://b") { second.await() }
        first.completeExceptionally(IOException("destroyed"))
        assertTrue(lookup.state.value.looking)
        assertFalse(lookup.state.value.failed)
        second.complete(list("https://b", "1"))
        assertEquals("https://b", lookup.state.value.info!!.url)
        assertFalse(lookup.state.value.looking)
    }

    @Test
    fun stoppingIsNotAnError() {
        val lookup = LinkLookup()
        val busy = CompletableDeferred<LinkInfo>()
        lookup.look(scope, "https://a") { withContext(NonCancellable) { busy.await() } }
        lookup.stop()
        busy.completeExceptionally(IOException("destroyed"))
        assertFalse(lookup.state.value.failed)
        assertFalse(lookup.state.value.looking)
        assertEquals("https://a", lookup.state.value.asked)
    }

    @Test
    fun picksAndEditsComeBackAfterTheAppWasClosed() {
        val lookup = LinkLookup()
        lookup.look(scope, "https://a") { list(it, "1", "2", "3") }
        lookup.pick(entry("1"), false)
        lookup.edit(entry("2"), SongTags("", "Title"))
        lookup.edit(entry("3"), SongTags(null, "Other"))
        lookup.look(scope, "https://b") { throw IOException("offline") } // the list is still a's

        val restored = LinkLookup.decode(lookup.encode())!!
        assertEquals(lookup.id, restored.id)
        assertEquals("https://a", restored.state.value.asked)
        restored.look(scope, "https://a") { list(it, "1", "2", "3") }
        assertEquals(listOf("2", "3"), restored.pickedKeys())
        assertEquals(mapOf("2" to SongTags("", "Title"), "3" to SongTags(null, "Other")), restored.state.value.edits)
    }

    @Test
    fun restoredPicksAreNotUsedForAnotherLink() {
        val lookup = LinkLookup()
        lookup.look(scope, "https://a") { list(it, "1", "2") }
        lookup.pickNone()
        val restored = LinkLookup.decode(lookup.encode())!!
        restored.look(scope, "https://b") { list(it, "1", "2") }
        assertEquals(listOf("1", "2"), restored.pickedKeys())
    }

    @Test
    fun aHugePlaylistComesBackWithItsLink() {
        val keys = Array(3000) { "$it" }
        val lookup = LinkLookup()
        lookup.look(scope, "https://a") { list(it, *keys) }
        lookup.pick(entry("5"), false)
        val restored = LinkLookup.decode(lookup.encode())!!
        assertEquals("https://a", restored.state.value.asked)
        assertNull(restored.state.value.picked)
        assertNull(LinkLookup.decode("not json"))
    }

    @Test
    fun aListingWithoutNamesLeavesTheFilesOwnTags() {
        val rules = TitleRules()
        assertNull(songTags(entry("1", title = UNKNOWN_TITLE), null, rules))
        // Bandcamp: a title, but no artist.
        val tags = songTags(entry("1", title = "Song"), null, rules)!!
        assertEquals(SongTags(null, "Song"), tags)
        val file = mapOf("TITLE" to "song", "ARTIST" to "Band", "ALBUM" to "LP")
        assertEquals(mapOf("TITLE" to "Song", "ARTIST" to "Band", "ALBUM" to "LP"), withSongTags(file, tags))
        // An artist typed in for an entry with no title.
        assertEquals("song", withSongTags(file, SongTags("Me", UNKNOWN_TITLE))["TITLE"])
        assertEquals("Me", withSongTags(file, SongTags("Me", UNKNOWN_TITLE))["ARTIST"])
    }

    @Test
    fun editsWinAndCanClearTheArtist() {
        val edit = SongTags("", "Mine")
        assertEquals(edit, songTags(entry("1", "A - B", "A"), edit, TitleRules()))
        assertEquals("", withSongTags(mapOf("ARTIST" to "Band"), edit)["ARTIST"])
        assertEquals(SongTags("A", "B"), songTags(entry("1", "A - B (Official Video)", "A"), null, TitleRules()))
    }
}
