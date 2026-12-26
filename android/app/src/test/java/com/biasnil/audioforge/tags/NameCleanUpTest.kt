package com.biasnil.audioforge.tags

import com.biasnil.audioforge.data.TitleRules
import com.biasnil.audioforge.data.Track
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.yield
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class NameCleanUpTest {
    private val published = ArrayList<List<Track>>()
    private val written = ArrayList<String>()
    private var onWrite: suspend (NameFix) -> Unit = {}

    // Unconfined: a run that never waits is over when run() returns.
    private val cleanUp = NameCleanUp(CoroutineScope(Dispatchers.Unconfined), { fix ->
        onWrite(fix)
        written += fix.track.uri
        fix.track.copy(title = fix.title)
    }, { published += it })

    private fun fix(id: Int, folder: String? = null) =
        NameFix(Track(uri = "song$id", title = "A - B$id", sourceFolder = folder), "B$id", "A")

    private fun runAll(fixes: List<NameFix>) {
        cleanUp.prepare(fixes) { true }
        while (cleanUp.nextToAsk != null) cleanUp.allowed()
        cleanUp.run()
    }

    @Test
    fun androidIsAskedInGroups() {
        cleanUp.prepare((1..1200).map { fix(it) }) { true }
        val sizes = ArrayList<Int>()
        while (true) {
            sizes += cleanUp.nextToAsk?.size ?: break
            cleanUp.allowed()
        }
        assertEquals(listOf(500, 500, 200), sizes)
        cleanUp.run()
        assertEquals(CleanUpResult(1200, 0, 0), cleanUp.result.value)
        assertEquals(1200, published.sumOf { it.size })
        assertEquals(12, published.size)
    }

    @Test
    fun decliningKeepsWhatWasAllowed() {
        cleanUp.prepare((1..700).map { fix(it) } + fix(900, "ok") + fix(901, "locked")) { it == "ok" }
        cleanUp.allowed()
        cleanUp.declined()
        assertNull(cleanUp.nextToAsk)
        cleanUp.run()
        assertEquals(CleanUpResult(501, 0, readOnly = 1), cleanUp.result.value)
    }

    @Test
    fun decliningEverythingChangesNothing() {
        cleanUp.prepare(listOf(fix(1))) { true }
        cleanUp.declined()
        cleanUp.run()
        assertEquals(CleanUpResult(0, 0, 0, cancelled = true), cleanUp.result.value)
        assertTrue(written.isEmpty())
    }

    @Test
    fun anAnswerWithoutARunDoesNothing() {
        cleanUp.allowed()
        cleanUp.run()
        assertNull(cleanUp.result.value)
    }

    @Test
    fun untickedAndFailedSongsKeepTheirChoices() {
        cleanUp.setTicked(listOf("song1"), false)
        cleanUp.edit("song1", "Mine", "Me")
        cleanUp.edit("song2", "Two", "Me")
        cleanUp.edit("song3", "Three", "Me")
        onWrite = { if (it.track.uri == "song2") error("no space") }
        runAll(listOf(fix(2), fix(3), fix(4)))
        assertEquals(CleanUpResult(2, 1, 0), cleanUp.result.value)
        assertEquals(setOf("song1", "song2"), cleanUp.edits.value.keys)
        assertFalse(NameCleanUp.isTicked(fix(1), cleanUp.ticks.value))
        assertTrue(NameCleanUp.isTicked(fix(2), cleanUp.ticks.value))
        // The user's own name isn't offered for a change by itself.
        assertFalse(NameCleanUp.isTicked(fix(3), cleanUp.ticks.value))
        assertTrue(NameCleanUp.isTicked(fix(4), cleanUp.ticks.value))
    }

    @Test
    fun stopFinishesTheSongBeingWritten() {
        onWrite = { if (it.track.uri == "song2") cleanUp.stop() else yield() }
        runAll((1..5).map { fix(it) })
        assertEquals(listOf("song1", "song2"), written)
        assertEquals(CleanUpResult(2, 0, 0), cleanUp.result.value)
        assertEquals(listOf(2), published.map { it.size })
        assertNull(cleanUp.progress.value)
        assertFalse(cleanUp.stopping.value)
    }

    @Test
    fun guessedArtistsAreListedButNotTicked() {
        val fixes = nameFixes(
            listOf(Track("a", "Juice WRLD - Robbery"), Track("b", "Perfect (Official Video)", "Ed Sheeran"), Track("c", "Perfect", "Ed Sheeran")),
            TitleRules(),
        )
        assertEquals(listOf("a", "b"), fixes.map { it.track.uri })
        assertEquals(listOf(false, true), fixes.map { NameCleanUp.isTicked(it, emptyMap()) })
    }
}
