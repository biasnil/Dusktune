package com.biasnil.audioforge.sync

import com.biasnil.audioforge.sync.MemoryLibrary.Companion.file
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.json.JSONArray
import org.json.JSONObject
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.ByteArrayInputStream
import java.io.File
import java.io.IOException
import java.io.InputStream

/** Two whole Syncs, a phone and a PC, joined by [FakeLink]. */
class SyncEngineTest {
    @get:Rule val folder = TemporaryFolder()

    private val scope = CoroutineScope(Dispatchers.Default + SupervisorJob())
    private val links = FakeLink.pair(scope)
    private val phoneFiles = MemoryLibrary("phone")
    private val pcFiles = MemoryLibrary("pc")
    private var timing = SyncTiming(lostMs = 2_000, changedMs = 20, progressMs = 20, stallMs = 400, retryMs = 50)

    private inner class Side(val link: FakeLink, val library: MemoryLibrary, val name: String, timing: SyncTiming = this@SyncEngineTest.timing) : SyncKeepAlive {
        var allowed = true
        var running = false
        var lists = true
        val home = File(folder.root, name)
        val copying = SyncCopying(link, library, this, home, { "print of the other of $name" }, { lists }, scope, timing)
        val engine = copying.engine
        val songs = copying.songs

        override fun start(): Boolean {
            if (allowed) running = true
            return allowed
        }

        override fun stop() {
            running = false
        }

        suspend fun until(what: String, test: (CopyState) -> Boolean): CopyState = try {
            withTimeout(20_000) { engine.state.first(test) }
        } catch (e: Exception) {
            throw AssertionError("$name never came to: $what, but is ${engine.state.value}", e)
        }

        suspend fun plan(): SyncPlan = (until("a plan") { it is CopyState.Ready || it is CopyState.Failed } as CopyState.Ready).plan
        suspend fun done(): CopyState.Done = until("done") { it is CopyState.Done || it is CopyState.Failed } as CopyState.Done

        /** Reads the result away. As the other side it may come a moment after the driver's. */
        suspend fun idle() = eventually("$name idle") {
            engine.dismiss()
            engine.state.value == CopyState.Idle
        }

        suspend fun copyAll(): CopyState.Done {
            idle()
            engine.start()
            val plan = plan()
            engine.copy(plan.toHere.map { it.e }.toSet(), plan.toThere.map { it.e }.toSet())
            until("copying") { it !is CopyState.Ready }
            return done()
        }

        fun parts() = File(home, "parts").walk().filter { it.isFile }.toList()
        fun sent(type: String) = synchronized(link.sent) { link.sent.filter { it.optString("t") == type } }
    }

    private val phone by lazy { Side(links.first, phoneFiles, "phone") }
    private val pc by lazy { Side(links.second, pcFiles, "pc") }

    private fun both(test: suspend CoroutineScope.() -> Unit) = runBlocking {
        phone
        pc
        test()
    }

    private suspend fun eventually(what: String, test: () -> Boolean) {
        repeat(1000) {
            if (test()) return
            delay(10)
        }
        throw AssertionError(what)
    }

    private fun disconnect() = links.first.connect(false)
    private fun reconnect() = links.first.connect(true)

    @After
    fun end() = scope.cancel()

    // The whole way

    @Test
    fun bothWaysThenNothing() = both {
        phoneFiles.add("Adele - Hello.mp3", file("Hello", "Adele", 295_000))
        pcFiles.add("hello.m4a", file("Hello (Official Video)", "Adele", 295_500, size = 1500))
        phoneFiles.add("a.mp3", file("Only phone", "A", 100_000, size = 700_000))
        val b = file("Only PC", "B", 200_000, size = 900_000)
        pcFiles.add("b.flac", b)

        phone.engine.start()
        val plan = phone.plan()
        assertEquals(listOf("Only PC"), plan.toHere.map { it.title })
        assertEquals(listOf("Only phone"), plan.toThere.map { it.title })
        assertEquals(b.size.toLong(), plan.toHere[0].sizeBytes)
        phone.engine.copy(plan.toHere.map { it.e }.toSet(), plan.toThere.map { it.e }.toSet())
        assertEquals(CopyState.Done(1, 1, 0, false), phone.done())
        assertEquals(CopyState.Done(1, 1, 0, false), pc.done())
        assertEquals("B - Only PC.flac", phoneFiles.names.last())
        assertArrayEquals(b, phoneFiles.files.values.last().bytes)
        assertEquals("A - Only phone.mp3", pcFiles.names.last())
        assertTrue(phone.parts().isEmpty() && pc.parts().isEmpty())
        eventually("The app may be closed again") { !phone.running && !pc.running }
        assertEquals(2, phoneFiles.scans) // before comparing, and when the new song is there

        for (side in listOf(pc, phone)) {
            assertEquals(CopyState.Done(0, 0, 0, false), side.copyAll())
            assertEquals(3, phoneFiles.files.size)
            assertEquals(3, pcFiles.files.size)
        }
    }

    @Test
    fun songsWithoutTagsAreKnownAgain() = both {
        // Nothing to go by but the names, and those differ after copying.
        phoneFiles.bare = true
        pcFiles.bare = true
        phoneFiles.add("Track 01.mp3", file("Something else", size = 50))
        phoneFiles.add("rec?01.mp3", file(""))
        pcFiles.add("other.mp3", file("", size = 77))
        pcFiles.add("CON.mp3", file("", size = 78))
        val first = phone.copyAll()
        assertEquals(CopyState.Done(2, 2, 0, false), first)
        assertEquals(CopyState.Done(0, 0, 0, false), pc.copyAll())
        assertEquals(4, phoneFiles.files.size)
        assertEquals(4, pcFiles.files.size)

        // Also after the app was closed.
        eventually("saved") { File(phone.home, "songs.json").exists() }
        val memory = SyncMemory(File(phone.home, "songs.json"), scope)
        eventually("all of them") { runBlocking { SyncMemory(File(phone.home, "songs.json"), scope).pairs("print of the other of phone").size == 4 } }
        val mine = phoneFiles.songs().map { it.song.e }.toSet()
        assertTrue(memory.pairs("print of the other of phone").all { it.first in mine })
        assertTrue(memory.pairs("another device").isEmpty())
    }

    @Test
    fun pairsGoTheRightWay() = both {
        val a = phoneFiles.add("a.mp3", file("A", "X", 100_000))
        val b = pcFiles.add("b.mp3", file("B", "Y", 100_000))
        phone.copyAll()
        val onPhone = phoneFiles.files.keys.last()
        val onPc = pcFiles.files.keys.last()
        // [where the file came from, new id on the device that copied it]; at once, and all again at the end
        assertEquals("""[["${pcFiles.entryId(b)}","${phoneFiles.entryId(onPhone)}"]]""", phone.sent("sync.pairs").map { it.getJSONArray("pairs").toString() }.distinct().single())
        assertEquals("""[["${phoneFiles.entryId(a)}","${pcFiles.entryId(onPc)}"]]""", pc.sent("sync.pairs").map { it.getJSONArray("pairs").toString() }.distinct().single())
        assertEquals(pcFiles.entryId(onPc), phone.songs.theirs(phoneFiles.entryId(a)))
        assertEquals(phoneFiles.entryId(onPhone), phone.songs.mine(pcFiles.entryId(b)))
        assertEquals(phoneFiles.entryId(onPhone), pc.songs.theirs(pcFiles.entryId(b)))
        assertEquals(1, phone.sent("sync.done").size)
        assertEquals(1, pc.sent("sync.done").size)
    }

    @Test
    fun hiddenAndUnplayableSongsStay() = both {
        phoneFiles.add("long.mp3", file("Long mix", "DJ", 7_000_000), hidden = true)
        phoneFiles.add("hello.mp3", file("Hello", "Adele", 100_000), hidden = true)
        pcFiles.add("hello.mp3", file("Hello", "Adele", 100_000, size = 5))
        pcFiles.add("x.wma", file("Old", "Z", 100_000))
        phone.engine.start()
        val plan = phone.plan()
        assertTrue(plan.toHere.isEmpty() && plan.toThere.isEmpty())
        assertEquals(1, plan.unsupportedHere)
        assertEquals(0, plan.unsupportedThere)
        // There, but not to be played or put into a list.
        assertNull(pc.songs.theirs(pcFiles.entryId(pcFiles.files.keys.first())))
        // Not even when it's asked for.
        for (e in listOf(phoneFiles.entryId(phoneFiles.files.keys.first()), "0".repeat(32), "../../etc")) {
            assertEquals("not_found", runCatching { pc.link.ask("file.get", JSONObject().put("e", e).put("at", 0)) }.exceptionOrNull().let { (it as SyncException).code })
        }
    }

    @Test
    fun songsToCheckAndDontAskAgain() = both {
        pcFiles.add("a.mp3", file("Same name", "", 0))
        phoneFiles.add("a.mp3", file("Same name", "", 0, size = 5))
        pcFiles.add("b.mp3", file("Never", "B", 100_000))
        phone.engine.start()
        val plan = phone.plan()
        assertEquals(listOf("Same name"), plan.checkHere.map { it.title })
        assertEquals(listOf("Same name"), plan.checkThere.map { it.title })
        phone.engine.neverCopy(setOf(plan.toHere.single().e))
        phone.until("without it") { it is CopyState.Ready && it.plan.toHere.isEmpty() }
        phone.engine.stop()
        phone.until("left") { it == CopyState.Idle }
        pc.until("left") { it == CopyState.Idle }
        assertEquals(1, phone.sent("sync.end").size)
        phone.engine.start()
        assertTrue(phone.plan().toHere.isEmpty())
    }

    @Test
    fun nothingTickedStillSyncsLists() = both {
        val a = phoneFiles.add("a.mp3", file("A", "X", 100_000))
        pcFiles.add("a.mp3", file("A", "X", 100_000, size = 9))
        phoneFiles.lists.value = listOf(LocalPlaylist("1", "Gym", listOf(a)))
        assertEquals(CopyState.Done(0, 0, 0, false), phone.copyAll())
        assertEquals(0, phone.sent("sync.want").single().getJSONArray("songs").length())
        assertEquals(listOf(pcFiles.files.keys.first()), pcFiles.lists.value.single().uris)
    }

    @Test
    fun listsAreMergedOnce() = both {
        val a = phoneFiles.add("a.mp3", file("A", "X", 100_000), loved = true)
        val b = phoneFiles.add("b.mp3", file("B", "X", 100_000))
        val radio = "http://radio"
        val pc1 = pcFiles.add("1.mp3", file("One", "Y", 100_000), loved = true)
        val pcB = pcFiles.add("b.mp3", file("B", "X", 100_000, size = 5))
        val wma = pcFiles.add("w.wma", file("W", "Y", 100_000))
        phoneFiles.lists.value = listOf(LocalPlaylist("p1", " gym", listOf(b, a, radio)), LocalPlaylist("p2", "Empty", emptyList()))
        pcFiles.lists.value = listOf(LocalPlaylist("c1", "Gym ", listOf(pc1, pcB, wma)), LocalPlaylist("c2", "More", listOf(wma, pc1)))
        val done = phone.copyAll()
        assertEquals(mapOf("Gym" to 1, "More" to 1), done.missingFromPlaylists)

        fun titles(library: MemoryLibrary) = library.lists.value.map { list -> list.name.trim().lowercase() to list.uris.map { uri -> library.files[uri]?.let { String(it.bytes).substringBefore('\t') } ?: uri } }
        assertEquals(listOf("gym" to listOf("B", "A", radio, "One"), "empty" to emptyList(), "more" to listOf("One")), titles(phoneFiles))
        assertEquals(listOf("gym" to listOf("One", "B", "W", "A"), "more" to listOf("W", "One"), "empty" to emptyList()), titles(pcFiles))
        for (library in listOf(phoneFiles, pcFiles)) {
            assertEquals(setOf("A", "One"), library.files.values.filter { it.loved }.map { String(it.bytes).substringBefore('\t') }.toSet())
        }

        val before = titles(phoneFiles) to titles(pcFiles)
        pc.copyAll()
        phone.copyAll()
        assertEquals(before, titles(phoneFiles) to titles(pcFiles))

        // Turned off: nothing of the kind.
        phone.lists = false
        phoneFiles.lists.value += LocalPlaylist("p3", "New", listOf(a))
        phone.copyAll()
        assertFalse(pcFiles.lists.value.any { it.name == "New" })
    }

    @Test
    fun manySongs() = both {
        for (i in 0 until 3000) phoneFiles.add("p$i.mp3", file("Song $i", "Artist ${i % 40}", 100_000L + i * 20_000, size = 40))
        for (i in 1500 until 4500) pcFiles.add("c$i.mp3", file("Song $i", "Artist ${i % 40}", 100_000L + i * 20_000, size = 60))
        val done = withTimeout(60_000) {
            phone.engine.start()
            val plan = phone.plan()
            phone.engine.copy(plan.toHere.map { it.e }.toSet(), plan.toThere.map { it.e }.toSet())
            withTimeout(60_000) { phone.engine.state.first { it is CopyState.Done } }
        }
        assertEquals(CopyState.Done(1500, 1500, 0, false), done)
        assertEquals(CopyState.Done(0, 0, 0, false), pc.copyAll())
    }

    @Test
    fun oneSongToPlayThere() = both {
        val a = phoneFiles.add("a.mp3", file("A", "X", 100_000))
        phoneFiles.add("b.mp3", file("B", "X", 100_000))
        val there = phone.engine.copyThere(a)
        assertEquals(pcFiles.entryId(pcFiles.files.keys.single()), there)
        assertEquals("A", String(pcFiles.files.values.single().bytes).substringBefore('\t'))
        assertEquals(CopyState.Idle, phone.engine.state.value)
        // Known now, so it isn't copied twice.
        eventually("pair") { phone.songs.theirs(phoneFiles.entryId(a)) == there }
        assertEquals(there, phone.engine.copyThere(a))
        assertEquals(1, pcFiles.files.size)
        assertNull(phone.engine.copyThere("content://nothing"))
        disconnect()
        assertNull(phone.engine.copyThere(phoneFiles.files.keys.last()))
    }

    // Lost connections

    /** Hands out a file slowly, and calls [at] once when [after] bytes are out. */
    private fun slowly(bytes: ByteArray, after: Int, at: () -> Unit): InputStream = object : ByteArrayInputStream(bytes) {
        var told = false
        override fun read(b: ByteArray, off: Int, len: Int): Int {
            if (pos >= after && !told) {
                told = true
                at()
            }
            return super.read(b, off, minOf(len, 64 * 1024))
        }
    }

    @Test
    fun cutInTheMiddleOfAFile() = both {
        val big = file("Big", "B", 100_000, size = 6_000_000)
        pcFiles.add("small.mp3", file("Small", "B", 100_000))
        pcFiles.add("big.flac", big)
        phoneFiles.add("a.mp3", file("A", "X", 100_000))
        var cuts = 0
        pcFiles.stream = { song ->
            if (song.fileName == "big.flac" && cuts++ == 0) slowly(song.bytes, 4_500_000) {
                Thread.sleep(300)
                disconnect()
            } else ByteArrayInputStream(song.bytes)
        }
        phone.engine.start()
        val plan = phone.plan()
        phone.engine.copy(plan.toHere.map { it.e }.toSet(), plan.toThere.map { it.e }.toSet())
        phone.until("waiting") { it is CopyState.Copying && it.waiting }
        pc.until("waiting") { it is CopyState.Copying && it.waiting }
        assertTrue(phone.running && pc.running)
        assertTrue("A part is kept", phone.parts().any { it.name.endsWith(".part") && it.length() > 1_000_000 })
        delay(200)
        reconnect()
        assertEquals(CopyState.Done(2, 1, 0, false), phone.done())
        assertEquals(CopyState.Done(1, 2, 0, false), pc.done())
        assertArrayEquals(big, phoneFiles.files.values.last().bytes)
        // Went on where it was, and asked for nothing twice.
        val asked = phone.sent("file.get")
        assertTrue(asked.last().getLong("at") > 1_000_000 && asked.last().getString("ver").isNotEmpty())
        assertEquals(1, pcFiles.opened.count { it == "small.mp3" })
        assertEquals(1, phoneFiles.opened.size)
        assertTrue(phone.sent("sync.start").last().getBoolean("resume"))
        assertEquals(2, pcFiles.files.values.count { "Only" !in it.fileName && it.fileName != "X - A.mp3" })
        assertEquals(3, phoneFiles.files.size)
    }

    @Test
    fun cutWhileTheListsGo() = both {
        val a = phoneFiles.add("a.mp3", file("A", "X", 100_000))
        phoneFiles.lists.value = listOf(LocalPlaylist("1", "Gym", listOf(a)))
        var cut = false
        phone.link.on("nothing") {}
        scope.launch {
            phone.engine.state.first { it == CopyState.Lists }
            cut = true
            disconnect()
            delay(100)
            reconnect()
        }
        val done = phone.copyAll()
        assertTrue(cut)
        assertEquals(0, done.failed)
        assertEquals(1, pcFiles.files.size)
        assertEquals(1, pcFiles.lists.value.size)
        assertEquals(1, pcFiles.lists.value.single().uris.size)
    }

    @Test
    fun aConnectionThatNeverComesBack() = both {
        for (i in 0 until 3) pcFiles.add("$i.mp3", file("Song $i", "B", 100_000L + i * 20_000, size = 900_000))
        pcFiles.stream = { if (it.fileName == "1.mp3") slowly(it.bytes, 200_000) { disconnect() } else ByteArrayInputStream(it.bytes) }
        val done = phone.copyAll()
        assertTrue(done.stopped)
        assertEquals(1, done.here)
        assertTrue(pc.done().stopped)
        eventually("Both let go") { !phone.running && !pc.running }

        // The rest comes the next time. The half one is another file by then, so its part is no use.
        assertEquals(1, phone.parts().count { it.name.endsWith(".part") })
        val new = file("Song 1", "B", 120_000, size = 950_000, seed = 5)
        pcFiles.change(uriOf("1.mp3")) { MemoryLibrary.Song(it.fileName, new, date = 1) }
        phone.link.sent.clear()
        reconnect()
        pcFiles.stream = { ByteArrayInputStream(it.bytes) }
        assertEquals(2, phone.copyAll().here)
        assertEquals(3, phoneFiles.files.size)
        val asked = phone.sent("file.get").filter { it.getString("e") == pcFiles.entryId(uriOf("1.mp3")) }.map { it.getLong("at") }
        assertTrue("$asked", asked.size == 2 && asked[0] > 0 && asked[1] == 0L)
        assertTrue(phoneFiles.files.values.any { it.bytes.contentEquals(new) })
    }

    @Test
    fun theDriverForgetsThePairingWhileCopying() = unpairedWhileCopying { driver, _ -> driver }

    @Test
    fun theOtherSideForgetsThePairingWhileCopying() = unpairedWhileCopying { _, other -> other }

    private fun unpairedWhileCopying(forgetful: (Side, Side) -> Side) {
        timing = SyncTiming(lostMs = 60_000, changedMs = 20, progressMs = 20, stallMs = 400, retryMs = 50)
        both {
            val (driver, other) = phone to pc
            for (i in 0 until 3) other.library.add("$i.mp3", file("Song $i", "B", 100_000L + i * 20_000, size = 900_000))
            other.library.stream = { if (it.fileName == "1.mp3") slowly(it.bytes, 200_000) { disconnect() } else ByteArrayInputStream(it.bytes) }
            driver.engine.start()
            val plan = driver.plan()
            driver.engine.copy(plan.toHere.map { it.e }.toSet(), emptySet())
            driver.until("waiting") { it is CopyState.Copying && it.waiting }
            assertTrue(driver.running && other.running)
            val forgets = forgetful(driver, other)
            forgets.link.pairedName.value = null
            (if (forgets === driver) other else driver).link.problem.value = LinkProblem.NotPairedAnyMore
            driver.until("over") { it is CopyState.Done || it is CopyState.Failed }
            other.until("over") { it !is CopyState.Copying }
            eventually("Both let go") { !driver.running && !other.running }
        }
    }

    @Test
    fun aPlanClosesWhenThisSideForgetsThePairing() = planClosesWhenUnpaired { phone to pc }

    @Test
    fun aPlanClosesWhenTheOtherSideForgetsThePairing() = planClosesWhenUnpaired { pc to phone }

    private fun planClosesWhenUnpaired(sides: () -> Pair<Side, Side>) {
        timing = SyncTiming(lostMs = 60_000, changedMs = 20, progressMs = 20, stallMs = 400, retryMs = 50)
        both {
            val (forgets, told) = sides()
            pcFiles.add("b.mp3", file("B", "Y", 100_000))
            phone.engine.start()
            phone.plan()
            unpair(forgets, told)
            phone.until("the plan closed") { it == CopyState.Idle }
            pc.until("the other side let go") { it == CopyState.Idle }
            eventually("Both let go") { !phone.running && !pc.running }

            forgets.link.pairedName.value = "other"
            told.link.problem.value = null
            reconnect()
            assertEquals(1, phone.copyAll().here)
        }
    }

    private fun unpair(forgets: Side, told: Side) {
        forgets.link.pairedName.value = null
        disconnect()
        told.link.problem.value = LinkProblem.NotPairedAnyMore
    }

    @Test
    fun aSyncThatIsStillReadingClosesWhenUnpaired() = both {
        pcFiles.add("b.mp3", file("B", "Y", 100_000))
        phoneFiles.onScan = { delay(60_000) }
        phone.engine.start()
        eventually("reading") { phoneFiles.scans == 1 }
        unpair(phone, pc)
        phone.until("closed") { it == CopyState.Idle }
        pc.until("let go") { it == CopyState.Idle }
    }

    @Test
    fun aRequestThatIsCutOffBecauseThePairingIsOver() = both {
        pcFiles.onScan = { delay(1_000) }
        phone.engine.start()
        eventually("the PC reads its songs") { pcFiles.scans == 1 }
        disconnect()
        delay(100)
        phone.link.problem.value = LinkProblem.NotPairedAnyMore
        assertEquals(CopyState.Idle, phone.until("over") { it != CopyState.Reading })
    }

    @Test
    fun aRequestThatIsCutOffWithThePairingLeft() = both {
        pcFiles.onScan = { delay(1_000) }
        phone.engine.start()
        eventually("the PC reads its songs") { pcFiles.scans == 1 }
        disconnect()
        assertEquals(CopyState.Failed(CopyProblem.NotConnected), phone.until("over") { it != CopyState.Reading })
    }

    @Test
    fun aPlanStaysWhenOnlyTheConnectionGoes() {
        timing = SyncTiming(lostMs = 60_000, changedMs = 20, progressMs = 20, stallMs = 400, retryMs = 50)
        both {
            pcFiles.add("b.mp3", file("B", "Y", 100_000))
            phone.engine.start()
            val plan = phone.plan()
            disconnect()
            phone.link.problem.value = LinkProblem.Lost
            delay(200)
            assertEquals(CopyState.Ready(plan), phone.engine.state.value)
            reconnect()
            phone.engine.copy(plan.toHere.map { it.e }.toSet(), emptySet())
            assertEquals(1, phone.done().here)
        }
    }

    @Test
    fun forgottenOverThereMakesANewPlan() {
        timing = SyncTiming(lostMs = 60_000, changedMs = 20, progressMs = 20, stallMs = 400, retryMs = 50) // it isn't about giving up, and a busy PC needs more than the usual 2 s
        both { forgottenOverThere() }
    }

    private suspend fun forgottenOverThere() {
        for (i in 0 until 3) pcFiles.add("$i.mp3", file("Song $i", "B", 100_000L + i * 20_000, size = 900_000))
        // Late enough for the PC to have said that its part is done; the new plan needs that again.
        pcFiles.stream = { if (it.fileName == "1.mp3") slowly(it.bytes, 200_000) { Thread.sleep(100); disconnect() } else ByteArrayInputStream(it.bytes) }
        phone.engine.start()
        val plan = phone.plan()
        phone.engine.copy(plan.toHere.map { it.e }.toSet(), emptySet())
        phone.until("waiting") { it is CopyState.Copying && it.waiting }
        pc.engine.stop()
        pc.until("stopped") { it is CopyState.Done }
        pcFiles.stream = { ByteArrayInputStream(it.bytes) }
        phoneFiles.add("new.mp3", file("New", "N", 100_000))
        reconnect()
        val again = phone.plan()
        assertEquals(listOf("Song 1", "Song 2"), again.toHere.map { it.title })
        phone.engine.copy(again.toHere.map { it.e }.toSet(), again.toThere.map { it.e }.toSet())
        assertEquals(CopyState.Done(3, 1, 0, false), phone.done())
        assertEquals(4, phoneFiles.files.size)
    }

    // Stopping, starting

    @Test
    fun stopFromEitherSide() = both {
        for (i in 0 until 40) pcFiles.add("$i.mp3", file("Song $i", "B", 100_000L + i * 20_000, size = 300_000))
        for ((stopper, count) in listOf(phone to 3, pc to 6)) {
            phoneFiles.onSave = { if (phoneFiles.files.size == count) stopper.engine.stop() }
            phone.idle()
            pc.idle()
            phone.engine.start()
            val plan = phone.plan()
            phone.engine.copy(plan.toHere.map { it.e }.toSet(), emptySet())
            val done = phone.done()
            assertTrue(done.stopped)
            assertTrue((pc.until("stopped") { it is CopyState.Done } as CopyState.Done).stopped)
            assertTrue("${phoneFiles.files.size}", phoneFiles.files.size in count..30)
            eventually("let go") { !phone.running && !pc.running }
        }
        // What came stays, and isn't copied again.
        phoneFiles.onSave = {}
        phone.copyAll()
        assertEquals(40, phoneFiles.files.size)
        assertEquals(40, phoneFiles.files.values.map { it.bytes.contentHashCode() }.toSet().size)
    }

    @Test
    fun nothingIsComparedWhileAFolderIsOutOfReach() = both {
        pcFiles.add("a.mp3", file("A", "X", 100_000))
        phoneFiles.folderGone = true
        phone.engine.start()
        phone.until("the folder message") { it == CopyState.Failed(CopyProblem.FolderHere) }
        pc.idle()
        pc.engine.start()
        pc.until("a refusal") { it is CopyState.Failed }
        eventually("The phone is free again") { !phone.running }
        assertTrue(phoneFiles.files.isEmpty())
        phoneFiles.folderGone = false
        assertEquals(CopyState.Done(0, 1, 0, false), pc.copyAll())
    }

    @Test
    fun aSecondCopyInAPlaylistStaysAlone() = both {
        val a = phoneFiles.add("a.mp3", file("A", "X", 100_000, size = 5000))
        val b = phoneFiles.add("a.flac", file("A", "X", 100_000, size = 9000))
        pcFiles.add("a.m4a", file("A", "X", 100_100, size = 7000))
        phoneFiles.lists.value = listOf(LocalPlaylist("1", "One", listOf(a)), LocalPlaylist("2", "Two", listOf(b)))
        phone.engine.start()
        phone.plan()
        phone.engine.copy(emptySet(), emptySet())
        phone.done()
        assertEquals(listOf(listOf(a), listOf(b)), phoneFiles.lists.value.map { it.uris })
        assertEquals(listOf(1, 1), pcFiles.lists.value.map { it.uris.size })
    }

    @Test
    fun listsStayWhenTheyAreTurnedOffOnTheOtherSide() = both {
        val a = phoneFiles.add("a.mp3", file("A", "X", 100_000), loved = true)
        val b = pcFiles.add("a.mp3", file("A", "X", 100_000))
        phoneFiles.lists.value = listOf(LocalPlaylist("1", "Mine", listOf(a)))
        pcFiles.lists.value = listOf(LocalPlaylist("1", "Theirs", listOf(b)))
        phone.lists = false
        pc.engine.start()
        pc.plan()
        pc.engine.copy(emptySet(), emptySet())
        pc.done()
        assertEquals(listOf("Mine"), phoneFiles.lists.value.map { it.name })
        assertEquals(listOf("Theirs"), pcFiles.lists.value.map { it.name })
        assertFalse(pcFiles.files.getValue(b).loved)
    }

    @Test
    fun bothTapAtOnce() = both {
        phoneFiles.add("a.mp3", file("A", "X", 100_000))
        repeat(10) {
            phone.idle()
            pc.idle()
            listOf(scope.launch { phone.engine.start() }, scope.launch { pc.engine.start() }).forEach { it.join() }
            // Whoever came first, exactly one has the plan; at the same moment that's the PC.
            eventually("one plan") {
                val states = listOf(phone, pc).map { it.engine.state.value }
                states.count { it is CopyState.Ready } == 1 && states.count { it is CopyState.Copying && it.byOther } == 1
            }
            val driver = if (pc.engine.state.value is CopyState.Ready) pc else phone
            driver.engine.stop()
            phone.until("idle") { it == CopyState.Idle }
            pc.until("idle") { it == CopyState.Idle }
        }
    }

    @Test
    fun thePcGoesFirst() = both {
        // The phone has asked, and its request and the PC's cross.
        links.second.on("sync.start") { throw SyncException("busy") }
        phone.engine.start()
        links.second.ask("sync.start", JSONObject().put("lists", false))
        phone.until("the PC's sync") { it is CopyState.Copying && it.byOther }
        // One that runs already isn't thrown out, except by its own driver.
        assertEquals("sync.ready", links.second.ask("sync.start").getString("t"))
    }

    @Test
    fun aRunningSyncIsBusy() = both {
        phone.engine.start()
        phone.plan()
        assertEquals("busy", (runCatching { links.second.ask("sync.start") }.exceptionOrNull() as SyncException).code)
        assertTrue(phone.engine.state.value is CopyState.Ready)
    }

    @Test
    fun whenItCantStart() = both {
        phone.allowed = false
        pc.engine.start()
        assertEquals(CopyState.Failed(CopyProblem.OpenAppOnPhone), pc.until("failed") { it is CopyState.Failed })
        assertEquals(CopyState.Idle, phone.engine.state.value)
        phone.allowed = true
        // Without access to its music the phone doesn't say it has none.
        pcFiles.add("a.mp3", file("A", "X", 100_000))
        phoneFiles.broken = true
        pc.engine.dismiss()
        pc.engine.start()
        pc.until("failed") { it == CopyState.Failed(CopyProblem.OpenAppOnPhone) }
        phoneFiles.broken = false
        disconnect()
        pc.engine.dismiss()
        pc.engine.start()
        pc.until("not connected") { it == CopyState.Failed(CopyProblem.NotConnected) }
    }

    // Files that go wrong

    /** The PC sends other bytes than it counted, the first [times] times. */
    private fun damage(name: String, times: Int) {
        var left = times
        pcFiles.stream = { song ->
            if (song.fileName == name && left-- > 0) object : InputStream() {
                override fun read() = -1
                var at = 0
                override fun read(b: ByteArray, off: Int, len: Int): Int {
                    // Another file came in its place half-way.
                    if (at >= song.bytes.size / 2) pcFiles.change(uriOf(name)) { MemoryLibrary.Song(it.fileName, it.bytes, date = it.date + 1) }
                    val count = minOf(len, song.bytes.size - at, 100_000)
                    song.bytes.copyInto(b, off, at, at + count)
                    at += count
                    return count
                }
            } else ByteArrayInputStream(song.bytes)
        }
    }

    private fun uriOf(name: String) = pcFiles.files.entries.first { it.value.fileName == name }.key

    @Test
    fun aFileThatChangesIsTriedOnceMore() = both {
        pcFiles.add("a.mp3", file("A", "X", 100_000, size = 900_000))
        pcFiles.add("b.mp3", file("B", "X", 100_000))
        damage("a.mp3", 1)
        assertEquals(CopyState.Done(2, 0, 0, false), phone.copyAll())
        pcFiles.add("c.mp3", file("C", "X", 100_000, size = 950_000))
        damage("c.mp3", 2)
        assertEquals(CopyState.Done(0, 0, 1, false), phone.copyAll())
        assertEquals(2, phoneFiles.files.size)
        assertTrue(phone.parts().isEmpty())
    }

    @Test
    fun aSongThatCannotBeReadIsPassedOver() = both {
        pcFiles.add("a.mp3", file("A", "X", 100_000, size = 900_000))
        pcFiles.add("b.mp3", file("B", "X", 100_000))
        pcFiles.stream = { song ->
            if (song.fileName == "a.mp3") object : ByteArrayInputStream(song.bytes) {
                override fun read(b: ByteArray, off: Int, len: Int): Int = if (pos > 300_000) throw IOException("card error") else super.read(b, off, len)
            } else ByteArrayInputStream(song.bytes)
        }
        assertEquals(CopyState.Done(1, 0, 1, false), phone.copyAll())
        assertTrue(phone.parts().isEmpty())
    }

    @Test
    fun noSpace() = both {
        pcFiles.add("a.mp3", file("A", "X", 100_000))
        pcFiles.add("b.mp3", file("B", "X", 100_000))
        phoneFiles.add("c.mp3", file("C", "X", 100_000))
        phoneFiles.free = 499L * 1024 * 1024
        // The other way still works.
        assertEquals(CopyState.Done(0, 1, 2, false), phone.copyAll())
        assertEquals(1, phone.sent("file.get").size)
        assertEquals(1, phone.sent("file.cancel").size)
        assertTrue(phone.parts().isEmpty())
        phone.engine.dismiss()
        assertEquals(CopyState.Failed(CopyProblem.NoSpaceHere), runCatching { phone.copyAll() }.let { phone.engine.state.value })
    }

    @Test
    fun savingThatFailsKeepsGoing() = both {
        pcFiles.add("a.mp3", file("A", "X", 100_000))
        pcFiles.add("b.mp3", file("B", "X", 100_000))
        var first = true
        phoneFiles.onSave = {
            if (first) {
                first = false
                throw IllegalStateException("MediaStore")
            }
        }
        assertEquals(CopyState.Done(1, 0, 1, false), phone.copyAll())
        assertEquals(CopyState.Done(1, 0, 0, false), phone.copyAll())
    }

    @Test
    fun namesTheOtherDeviceMakesUp() = both {
        phoneFiles.add("Song.mp3", file("Mine", "M", 100_000))
        val evil = listOf("../../etc/passwd", "a/b\\c:d*e", "...", "\u202Egnp.exe", "歌".repeat(300), "SONG")
        evil.forEachIndexed { i, name -> pcFiles.add("$name.mp3", file("", size = 100 + i)) }
        assertEquals(evil.size, phone.copyAll().here)
        for (name in phoneFiles.names) {
            assertTrue(name, name.endsWith(".mp3") && name.none { it in "/\\:*?\"<>|\u202E" } && !name.startsWith(".") && name.toByteArray().size <= 210)
        }
        // Never one file in place of another.
        assertEquals(evil.size + 1, phoneFiles.names.map { it.lowercase() }.toSet().size)
        assertEquals(listOf("Song (2).mp3", "SONG (3).mp3"), phoneFiles.names.filter { "(" in it })
    }

    // A PC that doesn't keep to the protocol

    /** Only the phone is ours; the PC is played by the test. */
    private inner class Liar(val songs: List<JSONObject>, val begin: JSONObject, val send: suspend (FakeLink, Int) -> Unit) {
        var numbers = 0
        val cancelled = ArrayList<Int>()

        init {
            phone.lists = false
            val pc = links.second
            pc.on("sync.start") { it.answer("sync.ready", JSONObject().put("free", 1)) }
            pc.on("sync.want") { pc.tell("sync.done", JSONObject().put("copied", 0).put("failed", 0)) }
            pc.on("lib.get") { it.answer("lib.page", JSONObject().put("rev", "1").put("from", 0).put("total", 1).put("songs", JSONArray(songs))) }
            pc.on("file.cancel") { cancelled += it.json.getInt("n") }
            pc.on("file.get") {
                val n = ++numbers
                it.answer("file.begin", JSONObject(begin.toString()).put("n", n))
                send(pc, n)
            }
        }
    }

    private val id = "a".repeat(32)
    private fun song(size: Long = 1000, ext: String = "mp3") = JSONObject().put("e", id).put("title", "T").put("artist", "A").put("durMs", 5000).put("size", size).put("ext", ext)
    private fun begin(size: Long = 1000, ext: String = "mp3") = JSONObject().put("size", size).put("ver", "v").put("ext", ext).put("name", "T")

    @Test
    fun filesThatAreNotAsAnnounced() = runBlocking {
        val cases = listOf(
            Triple(song(), begin(size = 1200), 1200), // over 10% bigger
            Triple(song(size = 0), begin(size = 3L * 1024 * 1024 * 1024), 1000),
            Triple(song(), begin(size = -5), 1000),
            Triple(song(), begin(ext = "exe"), 1000),
            Triple(song(), begin(ext = "MP3"), 1000),
            Triple(song(), begin(), 1001), // longer than it said
            Triple(song(), JSONObject(), 10),
        )
        for ((song, begin, count) in cases) {
            val liar = Liar(listOf(song), begin) { pc, n -> pc.sendBytes(n, ByteArray(count), count) }
            assertEquals("$begin", CopyState.Done(0, 0, 1, false), phone.copyAll())
            eventually("told") { liar.cancelled.isNotEmpty() }
            assertTrue(phoneFiles.files.isEmpty() && phone.parts().isEmpty())
        }
    }

    @Test
    fun wrongChecksumTwice() = runBlocking {
        val liar = Liar(listOf(song()), begin()) { pc, n ->
            pc.sendBytes(n + 7, ByteArray(500), 500) // nobody asked for that
            pc.tell("file.end", JSONObject().put("n", n + 7).put("sha256", "x"))
            pc.sendBytes(n, ByteArray(1000), 1000)
            pc.tell("file.end", JSONObject().put("n", n).put("sha256", "0".repeat(64)))
        }
        assertEquals(CopyState.Done(0, 0, 1, false), phone.copyAll())
        assertEquals(2, liar.numbers)
        assertTrue(phoneFiles.files.isEmpty() && phone.parts().isEmpty())
    }

    @Test
    fun aFileThatStops() = runBlocking {
        val liar = Liar(listOf(song()), begin()) { pc, n -> if (n == 1) pc.sendBytes(n, ByteArray(300), 300) }
        assertEquals(CopyState.Done(0, 0, 1, false), phone.copyAll())
        // It asked again for the rest, a few times.
        assertEquals(listOf(0L, 300L), phone.sent("file.get").map { it.getLong("at") }.take(2))
        assertEquals(5, liar.numbers)
    }

    @Test
    fun endingsAndEntriesThatMustNotBeAskedFor() = runBlocking {
        val bad = listOf(song(ext = "exe"), song(ext = "MP3"), song(ext = ""), song().put("e", "../x"), song().put("e", "A".repeat(32)), song().put("hidden", true), JSONObject().put("e", JSONObject.NULL))
        val liar = Liar(bad.map { if (it.optString("e") == id) JSONObject(it.toString()).put("e", (bad.indexOf(it) + 1).toString().repeat(32)) else it }, begin()) { _, _ -> }
        phone.engine.start()
        val plan = phone.plan()
        assertTrue(plan.toHere.isEmpty())
        assertEquals(3, plan.unsupportedHere)
        assertEquals(0, liar.numbers)
    }

    @Test
    fun nonsenseIsAnsweredWithAnError() = both {
        val pcLink = links.second
        suspend fun ask(type: String, fields: String) = runCatching { pcLink.ask(type, JSONObject(fields)) }.exceptionOrNull().let { (it as SyncException).code }
        assertEquals("not_found", ask("sync.start", """{"resume":true}"""))
        assertEquals("not_found", ask("sync.want", """{"songs":["$id"]}"""))
        assertEquals("bad", ask("lists.put", "{}"))
        assertEquals("bad", ask("lists.get", "{}"))
        assertEquals("bad", ask("lib.get", """{"from":-1}"""))
        assertEquals("bad", ask("lib.get", """{"from":5}"""))
        for (type in listOf("sync.pairs", "sync.done", "sync.progress", "sync.stop", "sync.end", "file.end", "file.cancel", "lib.changed")) {
            pcLink.tell(type, JSONObject("""{"pairs":[[1],null,["x","y"]],"copied":-4,"done":"x","n":99,"sha256":5}"""))
        }
        pcLink.sendBytes(12, ByteArray(10), 10)
        // Asked for by someone who doesn't have it: failed, and said so.
        pcLink.ask("sync.start")
        assertEquals("bad", ask("sync.want", """{}"""))
        assertEquals("bad", ask("lists.get", """{"from":17}"""))
        pcLink.ask("sync.want", JSONObject("""{"songs":["$id","../../x",5]}"""))
        eventually("done") { phone.sent("sync.done").isNotEmpty() }
        assertEquals(3, phone.sent("sync.done").single().getInt("failed"))
        pcLink.tell("sync.end")
        assertEquals(CopyState.Done(0, 0, 3, false), phone.done())
    }

    // The lists of songs

    @Test
    fun theSongListComesInPages() = both {
        for (i in 0 until 1201) phoneFiles.add("$i.mp3", file("Song $i 😀" + "x".repeat(600), "A", i * 1000L, size = 10))
        val first = links.second.ask("lib.get", JSONObject().put("from", 0))
        assertEquals(1201, first.getInt("total"))
        assertEquals(500, first.getInt("next"))
        val last = links.second.ask("lib.get", JSONObject().put("from", 1000))
        assertEquals(201, last.getJSONArray("songs").length())
        assertFalse(last.has("next"))
        assertEquals(first.getString("rev"), last.getString("rev"))
        assertEquals(500, first.getJSONArray("songs").getJSONObject(0).getString("title").length)
    }

    @Test
    fun aListThatChangesIsReadAgain() = both {
        val names = (0 until 600).map { "Song $it" }
        var reads = 0
        links.second.on("lib.get") { message ->
            val from = message.json.getInt("from")
            if (from == 0) reads++
            val songs = names.drop(from).take(500).mapIndexed { i, name -> song().put("e", (from + i).toString().padStart(32, '0')).put("title", name + reads) }
            // The second page of the first time is from another list.
            val rev = if (reads == 1 && from > 0) "new" else "rev$reads"
            message.answer("lib.page", JSONObject().put("rev", rev).put("songs", JSONArray(songs)).also { if (from == 0) it.put("next", 500) })
        }
        val list = SyncSongs(links.first, phoneFiles, SyncMemory(File(folder.root, "m"), scope), { "x" }, scope, timing).readTheirs()
        assertEquals(600, list.songs.size)
        assertTrue(list.songs.all { it.title.endsWith(reads.toString()) || it.title.endsWith("2") })
        assertTrue(list.songs.map { it.title.last() }.toSet().size == 1)
    }

    @Test
    fun changesAreToldAndPairsFollow() = both {
        val a = phoneFiles.add("a.mp3", file("A", "X", 100_000))
        eventually("read once") { pc.sent("lib.page").isNotEmpty() && phone.sent("lib.page").isNotEmpty() }
        assertNull(phone.songs.theirs(phoneFiles.entryId(a)))
        val before = phone.songs.revision.value
        val there = pcFiles.add("a.m4a", file("A", "X", 100_500, size = 3))
        eventually("found") { phone.songs.theirs(phoneFiles.entryId(a)) == pcFiles.entryId(there) && pc.songs.theirs(pcFiles.entryId(there)) == phoneFiles.entryId(a) }
        assertTrue(phone.songs.revision.value > before)
        assertTrue(pc.sent("lib.changed").isNotEmpty())
    }

    @Test
    fun longListsAreCut() {
        val ids = (0 until 45_000).map { it.toString().padStart(32, '0') }
        val lists = SentLists(ids.take(21_000), listOf("Big" to ids, "None" to emptyList(), "\u0001\"" to ids.take(2)))
        val pages = SyncLists.pages(lists)
        assertTrue(pages.all { it.toString().toByteArray().size < SyncFrames.MAX_JSON - 1000 })
        assertFalse(pages.last().has("next"))
        assertEquals(pages.size - 1, pages.dropLast(1).map { it.getInt("next") }.also { assertEquals(it.sorted(), it) }.toSet().size)
        val read = pages.map(SyncLists::read)
        assertEquals(lists.loved, read.flatMap { it.loved })
        assertEquals(ids, read.flatMap { it.playlists }.filter { it.first == "Big" }.flatMap { it.second })
        assertEquals(listOf("None" to emptyList<String>(), "\u0001\"" to ids.take(2)), read.last().playlists.takeLast(2))
        assertEquals(1, SyncLists.pages(SentLists(emptyList(), emptyList())).size)
    }

    @Test
    fun theProcessorStaysAwakeOnlyWhileFilesMove() {
        val half = CopyProgress(done = 1, total = 2)
        val all = CopyProgress(done = 1, failed = 1, total = 2)
        assertTrue(filesMove(CopyState.Copying(all, half, waiting = false, byOther = true)))
        assertTrue(filesMove(CopyState.Copying(all, half, waiting = true, byOther = true)))
        assertFalse(filesMove(CopyState.Copying(all, all, waiting = false, byOther = false)))
        assertFalse(filesMove(CopyState.Copying(CopyProgress(), CopyProgress(), waiting = false, byOther = true)))
        assertFalse(filesMove(CopyState.Idle))
    }

    private fun Side.leavePart(entry: String, folder: String = "printoftheothero"): List<File> {
        val parts = File(home, "parts/$folder").apply { mkdirs() }
        return listOf("part", "json").map { File(parts, "$entry.$it").apply { writeText("x") } }
    }

    @Test
    fun partsOfSongsThatAreHereAreThrownAwayWithThePlan() = both {
        phoneFiles.add("a.mp3", file("A", "X", 100_000))
        val a = pcFiles.entryId(pcFiles.add("a.mp3", file("A", "X", 100_000, size = 9)))
        val b = pcFiles.entryId(pcFiles.add("b.mp3", file("B", "Y", 200_000)))
        val finished = phone.leavePart(a)
        val unfinished = phone.leavePart(b)
        val ofAnotherDevice = phone.leavePart(a, "another")
        phone.engine.start()
        phone.plan()
        assertFalse(finished.any { it.exists() })
        assertTrue(unfinished.all { it.exists() } && ofAnotherDevice.all { it.exists() })
    }

    @Test
    fun partsOfHiddenSongsThatAreHereAreThrownAwayToo() = both {
        phoneFiles.add("a.mp3", file("A", "X", 100_000), hidden = true)
        val finished = phone.leavePart(pcFiles.entryId(pcFiles.add("a.mp3", file("A", "X", 100_000, size = 9))))
        phone.engine.start()
        phone.plan()
        assertFalse(finished.any { it.exists() })
    }

    @Test
    fun aSecondCopyGoesOnWhereItWasCutOff() {
        timing = SyncTiming(lostMs = 60_000, changedMs = 20, progressMs = 20, stallMs = 400, retryMs = 50)
        both {
            for (name in listOf("1.mp3", "2.mp3")) phoneFiles.add(name, file("Twice", "B", 100_000, size = 900_000, seed = name.first().code))
            phoneFiles.stream = { if (phoneFiles.opened.size == 2) slowly(it.bytes, 200_000) { disconnect() } else ByteArrayInputStream(it.bytes) }
            phone.engine.start()
            val plan = phone.plan()
            phone.engine.copy(emptySet(), plan.toThere.map { it.e }.toSet())
            phone.until("waiting") { it is CopyState.Copying && it.waiting }
            pcFiles.add("other.mp3", file("Other", "O", 300_000))
            eventually("the PC knows its new songs") { runBlocking { pc.songs.mineNow().songs.size == 2 } }
            reconnect()
            assertEquals(2, phone.done().there)
            val asked = pc.sent("file.get").map { it.getLong("at") }
            assertTrue("$asked", asked.size == 3 && asked.last() > 0)
        }
    }

    @Test
    fun theOtherSideThrowsAwayPartsOfSongsItHas() = both {
        val a = phoneFiles.entryId(phoneFiles.add("a.mp3", file("A", "X", 100_000)))
        pcFiles.add("a.mp3", file("A", "X", 100_000, size = 9))
        val finished = pc.leavePart(a)
        phone.copyAll()
        pc.done()
        assertFalse(finished.any { it.exists() })
    }

    @Test
    fun oldPartsAreThrownAway() = both {
        val parts = File(phone.home, "parts/x").apply { mkdirs() }
        val old = File(parts, "old.part").apply { writeText("x"); setLastModified(System.currentTimeMillis() - 8L * 24 * 3600 * 1000) }
        val new = File(parts, "new.part").apply { writeText("x") }
        phone.copyAll()
        assertFalse(old.exists())
        assertTrue(new.exists())
        assertNotNull(phone)
    }
}
