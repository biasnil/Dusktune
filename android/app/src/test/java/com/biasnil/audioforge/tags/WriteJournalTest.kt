package com.biasnil.audioforge.tags

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

class WriteJournalTest {
    @get:Rule
    val temp = TemporaryFolder()

    private val journal get() = WriteJournal(temp.root)
    private fun copy(name: String, bytes: Int) = File(temp.root, name).apply { writeBytes(ByteArray(bytes)) }

    @Test
    fun aCutOffWriteIsFoundByTheNextRun() {
        val file = copy("edit1.flac", 120)
        journal.begin("content://song/1", file, 100)
        val write = journal.pending().single()
        assertEquals("content://song/1", write.uri)
        assertEquals(file, write.copy)
        assertEquals(100L, write.oldBytes)
        assertTrue(journal.isNoted(file))
    }

    @Test
    fun aFinishedWriteLeavesNothing() {
        journal.begin("content://song/1", copy("edit1.mp3", 10), 9)
        journal.begin("content://song/1", copy("edit2.mp3", 11), 9)
        journal.begin("content://song/2", copy("edit3.mp3", 12), 9)
        journal.finish("content://song/1")
        assertEquals(listOf("content://song/2"), journal.pending().map { it.uri })
        assertEquals(2, temp.root.listFiles()!!.size)
    }

    @Test
    fun finishingAgainKeepsTheFirstNote() {
        val file = copy("edit1.mp3", 200)
        journal.begin("content://song/1", file, 100)
        journal.begin("content://song/1", file, 150)
        assertEquals(100L, journal.pending().single().oldBytes)
    }

    @Test
    fun aDamagedCopyIsNotUsed() {
        val file = copy("edit1.mp3", 200)
        journal.begin("content://song/1", file, 100)
        file.writeBytes(ByteArray(50))
        assertTrue(journal.pending().isEmpty())
        File(temp.root, "edit2.mp3.note").writeText("")
        assertTrue(journal.pending().isEmpty())
    }

    @Test
    fun leftoversGoButPendingCopiesStay() {
        val kept = copy("edit1.mp3", 20)
        journal.begin("content://song/1", kept, 10)
        val old = copy("edit2.mp3", 20)
        val fresh = copy("edit3.mp3", 20)
        val now = System.currentTimeMillis()
        old.setLastModified(now - 60_000)
        kept.setLastModified(now - 60_000)
        fresh.setLastModified(now + 60_000)
        journal.clearLeftovers(now)
        assertTrue(kept.exists())
        assertFalse(old.exists())
        assertTrue(fresh.exists())
        assertEquals(1, journal.pending().size)
    }

    @Test
    fun aSongReplacedMeanwhileIsLeftAlone() {
        val write = PendingWrite("content://song/1", copy("edit1.mp3", 200), oldBytes = 100, startedMs = 0)
        assertTrue(write.couldLeave(100))
        assertTrue(write.couldLeave(150))
        assertTrue(write.couldLeave(200))
        assertTrue(write.couldLeave(-1))
        assertFalse(write.couldLeave(99))
        assertFalse(write.couldLeave(5_000))
        assertTrue(write.beginsLike(ByteArray(64)))
        assertFalse(write.beginsLike(ByteArray(64) { 1 }))
    }
}
