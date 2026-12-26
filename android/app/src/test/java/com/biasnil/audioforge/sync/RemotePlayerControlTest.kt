package com.biasnil.audioforge.sync

import com.biasnil.audioforge.data.RadioStation
import com.biasnil.audioforge.data.Track
import com.biasnil.audioforge.playback.RepeatMode
import com.biasnil.audioforge.playback.ShuffleMode
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.runBlocking
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Base64
import kotlin.math.abs

/** Section 9 of the protocol, with two devices joined in memory. */
class RemotePlayerControlTest {
    private val minutes = 60_000L

    /** One device: a library of songs named by title, and its player. */
    private inner class Device(val name: String, val link: FakeLink, scope: CoroutineScope, titles: List<String>, val theirTitles: () -> List<String>) {
        val library = titles.associateWith { Track(uri = "$name:$it", title = it, durationMs = 4 * minutes) }.toMutableMap()
        val player = FakePlayer()
        var allow = true
        var copy: suspend (Track) -> String? = { null }
        var cover: ByteArray? = null
        private val other = if (name == "phone") "pc" else "phone"
        val pairs = object : SongPairs {
            override val revision = MutableStateFlow(0)
            override fun theirs(e: String) = e.substringAfter(':').takeIf { it in theirTitles() }?.let { "$other:$it" }
            override fun mine(e: String) = e.substringAfter(':').takeIf { it in library }?.let { "$name:$it" }
        }
        val control: RemotePlayerControl

        init {
            link.on("ping") { it.answer("pong", JSONObject().put("now", link.clock())) }
            control = RemotePlayerControl(
                scope, link, pairs, player,
                entryOf = { it },
                trackOf = { library[it.substringAfter(':')]?.takeIf { track -> track.uri == it } },
                allowControl = { allow },
                copyThere = { copy(it) },
                coverOf = { cover },
            )
        }

        fun songs(vararg titles: String) = titles.map(library::getValue)
        val playing get() = player.state.value.playing
        val title get() = player.current?.title
        val playOn get() = control.playOn.value
        val notice get() = control.notices.value
        fun sent(type: String) = synchronized(link.sent) { link.sent.filter { it.getString("t") == type } }
        fun commands(name: String) = sent("player.do").filter { it.getString("do") == name }
    }

    private class Both(val phone: Device, val pc: Device, val scope: CoroutineScope) {
        fun connect(on: Boolean) = phone.link.connect(on)
    }

    private fun together(
        phoneHas: List<String> = listOf("a", "b", "c", "d"),
        pcHas: List<String> = listOf("a", "b", "c", "d"),
        clockOffset: Long = 0,
        test: suspend Both.() -> Unit,
    ) = runBlocking {
        val scope = CoroutineScope(coroutineContext + SupervisorJob(coroutineContext[kotlinx.coroutines.Job]))
        val (phoneLink, pcLink) = FakeLink.pair(scope, clockOffset)
        lateinit var phone: Device
        lateinit var pc: Device
        phone = Device("phone", phoneLink, scope, phoneHas) { pc.library.keys.toList() }
        pc = Device("pc", pcLink, scope, pcHas) { phone.library.keys.toList() }
        try {
            until("first states") { phone.control.player.value != null && pc.control.player.value != null }
            Both(phone, pc, scope).test()
        } finally {
            scope.cancel()
        }
    }

    private suspend fun until(what: String, limitMs: Long = 5_000, condition: () -> Boolean) {
        val end = System.nanoTime() + limitMs * 1_000_000
        while (!condition()) {
            if (System.nanoTime() > end) throw AssertionError("Never happened: $what")
            delay(5)
        }
    }

    private fun near(expected: Long, actual: Long, within: Long = 400) = assertTrue("$actual is not near $expected", abs(expected - actual) <= within)

    private suspend fun codeOf(block: suspend () -> Unit): String? = try {
        block()
        null
    } catch (e: SyncException) {
        e.code
    }

    private suspend fun Both.playOnBoth(leader: Device, follower: Device, vararg titles: String = arrayOf("a", "b", "c")) {
        leader.player.load(leader.songs(*titles), 0, 60_000, true)
        leader.control.setPlayOn(PlayOn.Both)
        until("both play") { follower.playing && follower.playOn == PlayOn.Both && leader.playOn == PlayOn.Both }
    }

    // --- State -----------------------------------------------------------------

    @Test
    fun statesCountPerConnection() = together {
        phone.player.load(phone.songs("a", "b"), 0, 5_000, true)
        until("state") { pc.control.player.value?.title == "a" }
        val there = pc.control.player.value!!
        assertTrue(there.playing && there.hasNext && there.e == "phone:a")
        near(5_000, there.posMs)
        val before = phone.sent("player.state").last().getLong("seq")
        assertTrue(before >= 2)
        connect(false)
        until("gone") { pc.control.player.value == null }
        connect(true)
        until("again") { pc.control.player.value?.title == "a" }
        assertEquals(1, phone.sent("player.state").last().getLong("seq"))
    }

    @Test
    fun olderAndBrokenStatesAreIgnored() = together {
        fun state(seq: Any?, title: Any?) = JSONObject().put("seq", seq).put("title", title)
        pc.link.tell("player.state", state(100, "new"))
        pc.link.tell("player.state", state(99, "old"))
        pc.link.tell("player.state", state("x", "text"))
        pc.link.tell("player.state", state(-1, "minus"))
        delay(100)
        assertEquals("new", phone.control.player.value?.title)
        pc.link.tell("player.state", JSONObject("""{"seq":1e300,"title":"a\u0007\u202Eb","posMs":-5,"durMs":1e308,"volume":"loud","rate":0,"shuffle":7,"repeat":null,"at":-1}"""))
        until("the strange one") { phone.control.player.value?.title == "ab" }
        val now = phone.control.player.value!!
        assertEquals(listOf(0L, 100, 1f, "off", "off"), listOf(now.posMs, now.volume, now.rate, now.shuffle, now.repeat))
    }

    @Test
    fun radioHasNoPositionAndNoId() = together {
        val station = Track(uri = "http://radio", title = "Radio X", station = RadioStation(uuid = "1", name = "Radio X", streamUrl = "http://radio"))
        phone.player.load(listOf(station), 0, 77_000, true)
        until("live") { pc.control.player.value?.live == true }
        val state = phone.sent("player.state").last()
        assertFalse(state.has("e"))
        assertEquals(0, state.getLong("posMs"))
        phone.control.setPlayOn(PlayOn.Both)
        until("refused") { phone.notice == RemoteNotice.DidNotWork }
        phone.control.noticeShown()
        phone.control.setPlayOn(PlayOn.There)
        until("refused") { phone.notice == RemoteNotice.DidNotWork }
        assertTrue(phone.playing)
        assertEquals(PlayOn.Here, phone.playOn)
    }

    // --- Commands ----------------------------------------------------------------

    @Test
    fun tenQuickCommandsArriveInOrder() = together {
        val many = (0..20).map { "s$it" }
        many.forEach { phone.library[it] = Track(uri = "phone:$it", title = it, durationMs = 4 * minutes) }
        phone.player.load(many.map(phone.library::getValue), 0, 0, true)
        repeat(10) { pc.control.next() }
        pc.control.pause()
        pc.control.play()
        pc.control.pause()
        until("all done") { pc.commands("pause").size == 2 && !phone.playing }
        assertEquals("s10", phone.title)
        assertEquals(10, phone.player.log.count { it == "next" })
        assertEquals(List(10) { "next" } + listOf("pause", "play", "pause"), pc.sent("player.do").map { it.getString("do") })
    }

    @Test
    fun deniedWhenTurnedOff() = together {
        phone.allow = false
        phone.player.load(phone.songs("a", "b"), 0, 0, true)
        pc.control.pause()
        until("told") { pc.notice == RemoteNotice.NotAllowed }
        assertTrue(phone.playing)
        assertEquals("denied", codeOf { pc.link.ask("group.start") })
        assertEquals("denied", codeOf { pc.link.ask("player.do", JSONObject().put("do", "open").put("songs", JSONArray(listOf("phone:b"))).put("index", 0)) })
        assertEquals("a", phone.title)
        assertFalse(phone.player.following)
        // The state still goes out.
        until("state") { pc.control.player.value?.title == "a" }
    }

    @Test
    fun volumeFromThereIsCutTo100() = together {
        pc.link.ask("player.do", JSONObject().put("do", "volume").put("value", 200))
        assertEquals(100, phone.player.state.value.volume)
        pc.link.ask("player.do", JSONObject().put("do", "volume").put("value", -3))
        assertEquals(0, phone.player.state.value.volume)
        assertEquals("bad", codeOf { pc.link.ask("player.do", JSONObject().put("do", "volume").put("value", "200")) })
        pc.control.setVolume(180)
        until("100") { phone.player.state.value.volume == 100 }
        assertEquals(100, pc.commands("volume").last().getInt("value"))
    }

    @Test
    fun slidersSendFiveASecondAndTheLastValue() = together {
        repeat(60) {
            pc.control.setVolume(it)
            delay(10)
        }
        until("last value") { phone.player.state.value.volume == 59 }
        assertTrue("${pc.commands("volume").size} sent", pc.commands("volume").size <= 6)
    }

    @Test
    fun badCommandsAreRefused() = together {
        phone.player.load(phone.songs("a", "b"), 0, 1_000, false)
        suspend fun code(json: String) = codeOf { pc.link.ask("player.do", JSONObject(json)) }
        assertEquals("bad", code("{}"))
        assertEquals("unknown", code("""{"do":"dance"}"""))
        assertEquals("bad", code("""{"do":"seek"}"""))
        assertEquals("bad", code("""{"do":"seek","posMs":-1}"""))
        assertEquals("bad", code("""{"do":"shuffle","value":"often"}"""))
        assertEquals("bad", code("""{"do":"repeat"}"""))
        assertEquals("bad", code("""{"do":"open"}"""))
        assertEquals("bad", code("""{"do":"open","songs":[],"index":0}"""))
        assertEquals("bad", code("""{"do":"open","songs":["phone:a"],"index":1}"""))
        assertEquals("bad", code("""{"do":"open","songs":["phone:a"],"index":-1}"""))
        assertEquals("not_found", code("""{"do":"open","songs":[7,null],"index":0}"""))
        assertEquals("bad", codeOf { pc.link.ask("player.do", JSONObject().put("do", "open").put("index", 0).put("songs", JSONArray(List(5001) { "phone:a" }))) })
        assertNull(code("""{"do":"seek","posMs":1e300}"""))
        assertEquals(4 * minutes, phone.player.positionMs())
        assertEquals("a", phone.title)
    }

    @Test
    fun openPlaysTheListAsSentFromTheStart() = together {
        phone.player.queue.setShuffleMode(ShuffleMode.Smart)
        phone.player.load(phone.songs("a"), 0, 0, true)
        phone.player.queue.playNext(phone.songs("d")) // hand-picked: goes away
        pc.link.ask("player.do", JSONObject().put("do", "open").put("songs", JSONArray(listOf("phone:zzz", "phone:c", "phone:a", "phone:b"))).put("index", 2).put("posMs", 0).put("play", false))
        assertEquals(listOf("c", "a", "b"), phone.player.playOrder().first.map { it.title })
        assertEquals("a", phone.title)
        assertEquals(0, phone.player.positionMs())
        assertFalse(phone.playing)
        assertEquals(ShuffleMode.Off, phone.player.queue.shuffleMode)
    }

    @Test
    fun openOfAMissingFileChangesNothing() = together {
        phone.player.load(phone.songs("a"), 0, 0, true)
        phone.player.gone += "phone:b"
        assertEquals("not_found", codeOf { pc.link.ask("player.do", JSONObject().put("do", "open").put("songs", JSONArray(listOf("phone:b", "phone:c"))).put("index", 0)) })
        assertEquals("a", phone.title)
        assertTrue(phone.playing)
    }

    @Test
    fun covers() = together {
        // Just the header of a JPEG: SOI, a comment, SOF0 with 300 x 200.
        val jpeg = byteArrayOf(-1, -40, -1, -2, 0, 4, 1, 2, -1, -64, 0, 11, 8, 0, 200.toByte(), 1, 44, 1, 1, 17, 0)
        assertEquals(300 to 200, jpegSize(jpeg))
        assertNull(jpegSize(byteArrayOf(1, 2, 3, 4, 5)))
        assertNull(jpegSize(jpeg.copyOf(12)))
        assertNull(jpegSize(byteArrayOf(-1, -40, -1, -32, 0, 0, -1, -39, 0, 0, 0, 0)))
        phone.cover = jpeg
        phone.player.load(phone.songs("a"), 0, 0, true)
        until("cover") { pc.control.cover.value != null }
        assertArrayEquals(jpeg, pc.control.cover.value)
        assertEquals("not_found", codeOf { pc.link.ask("art.get", JSONObject().put("e", "nope")) })
        assertEquals("not_found", codeOf { pc.link.ask("art.get") })
        phone.cover = ByteArray(MAX_ART_BYTES + 1)
        assertEquals("not_found", codeOf { pc.link.ask("art.get", JSONObject().put("e", "phone:a")) })
        // 2000 px wide: not taken.
        phone.cover = jpeg.copyOf().also { it[15] = 7; it[16] = 0xd0.toByte() }
        phone.player.next()
        phone.player.load(phone.songs("b"), 0, 0, true)
        until("cover gone") { pc.control.player.value?.title == "b" && pc.control.cover.value == null }
        delay(500)
        assertNull(pc.control.cover.value)
        assertEquals(jpeg.size, Base64.getDecoder().decode(phone.sent("art").last().getString("jpeg")).size)
    }

    // --- The other device, and back ------------------------------------------------

    @Test
    fun overThereAndBack() = together(pcHas = listOf("b", "c", "d")) {
        phone.player.queue.setRepeatMode(RepeatMode.All)
        phone.player.load(phone.songs("a", "b", "c", "d"), 1, 30_000, true)
        phone.control.setPlayOn(PlayOn.There)
        until("there") { phone.playOn == PlayOn.There && pc.playing }
        assertFalse(phone.playing)
        val open = phone.commands("open").single()
        assertEquals("""["pc:b","pc:c","pc:d"]""", open.getJSONArray("songs").toString()) // "a" isn't there
        assertEquals(0, open.getInt("index"))
        near(30_000, pc.player.positionMs())
        until("repeats too") { pc.player.state.value.repeat == RepeatMode.All }

        pc.player.next()
        pc.player.seekTo(50_000)
        until("heard") { phone.control.player.value?.let { it.title == "c" && it.posMs >= 50_000 } == true }
        phone.control.setPlayOn(PlayOn.Here)
        until("back") { phone.playing && !pc.playing }
        assertEquals("c", phone.title)
        assertEquals(listOf("a", "b", "c", "d"), phone.player.queue.items.map { it.title })
        near(50_000, phone.player.positionMs(), 800)
        assertEquals(PlayOn.Here, phone.playOn)
    }

    @Test
    fun backWithASongThatWasNotInTheList() = together {
        phone.player.load(phone.songs("a", "b"), 0, 0, true)
        phone.control.setPlayOn(PlayOn.There)
        until("there") { pc.playing && phone.playOn == PlayOn.There }
        pc.player.load(pc.songs("d"), 0, 10_000, true)
        until("heard") { phone.control.player.value?.title == "d" }
        connect(false) // also without a connection
        until("gone") { phone.control.player.value == null }
        phone.control.setPlayOn(PlayOn.Here)
        until("back") { phone.playing }
        assertEquals(listOf("d"), phone.player.queue.items.map { it.title })
    }

    @Test
    fun aRefusedHandOverKeepsPlayingHere() = together {
        pc.allow = false
        phone.player.load(phone.songs("a"), 0, 0, true)
        phone.control.setPlayOn(PlayOn.There)
        until("told") { phone.notice == RemoteNotice.NotAllowed }
        assertTrue(phone.playing)
        assertEquals(PlayOn.Here, phone.playOn)
        connect(false)
        phone.control.noticeShown()
        phone.control.setPlayOn(PlayOn.There)
        until("told") { phone.notice == RemoteNotice.DidNotWork }
        assertTrue(phone.playing)
    }

    @Test
    fun aPausedListDoesNotReplaceWhatPlaysThere() = together {
        phone.player.load(phone.songs("a"), 0, 0, false)
        pc.player.load(pc.songs("d"), 0, 0, true)
        until("heard") { phone.control.player.value?.title == "d" }
        phone.control.setPlayOn(PlayOn.There)
        until("there") { phone.playOn == PlayOn.There }
        assertEquals("d", pc.title)
        assertTrue(phone.commands("open").isEmpty())
    }

    @Test
    fun aMissingSongIsCopiedFirst() = together(pcHas = listOf("b")) {
        phone.player.load(phone.songs("a", "b"), 0, 20_000, true)
        phone.control.setPlayOn(PlayOn.There)
        until("asked") { phone.notice == RemoteNotice.SongMissing("a", PlayOn.There) }
        assertTrue(phone.playing && phone.commands("open").isEmpty())
        // The copy fails first.
        phone.control.copyAndPlay()
        until("told") { phone.notice == RemoteNotice.DidNotWork }
        phone.control.setPlayOn(PlayOn.There)
        until("asked") { phone.notice is RemoteNotice.SongMissing }
        phone.copy = {
            // The pairs don't know it yet: only the answer does.
            pc.library["copy"] = Track(uri = "pc:copy", title = "copy", durationMs = 4 * minutes)
            "pc:copy"
        }
        phone.control.copyAndPlay()
        until("there") { phone.playOn == PlayOn.There && pc.playing }
        assertEquals("copy", pc.title)
        assertEquals("""["pc:copy","pc:b"]""", phone.commands("open").last().getJSONArray("songs").toString())
        // And back, by the same entry.
        phone.control.setPlayOn(PlayOn.Here)
        until("back") { phone.playing }
        assertEquals("a", phone.title)
    }

    @Test
    fun aLateCopyDoesNotUndoALaterChoice() = together(pcHas = listOf("b")) {
        phone.copy = { delay(300); "pc:b" }
        phone.player.load(phone.songs("a"), 0, 0, true)
        phone.control.setPlayOn(PlayOn.There)
        until("asked") { phone.notice is RemoteNotice.SongMissing }
        phone.control.copyAndPlay()
        phone.control.setPlayOn(PlayOn.Here)
        delay(600)
        assertTrue(phone.playing && phone.commands("open").isEmpty())
    }

    @Test
    fun moreThan5000SongsStartAtTheCurrentOne() = together {
        val many = (0 until 7000).map { "s$it" }
        for (device in listOf(phone, pc)) many.forEach { device.library[it] = Track(uri = "${device.name}:$it", title = it, durationMs = 4 * minutes) }
        phone.player.load(many.map(phone.library::getValue), 1500, 0, true)
        phone.control.setPlayOn(PlayOn.There)
        until("there", 20_000) { phone.playOn == PlayOn.There }
        val open = phone.commands("open").single()
        assertEquals(5000, open.getJSONArray("songs").length())
        assertEquals(0, open.getInt("index"))
        assertEquals("s1500", pc.title)
        assertEquals("s6499", pc.player.queue.items.last().title)
        // Exactly 5000 are all sent.
        phone.control.setPlayOn(PlayOn.Here)
        until("back") { phone.playing && !pc.playing }
        phone.player.load(many.take(5000).map(phone.library::getValue), 1500, 0, true)
        phone.control.setPlayOn(PlayOn.There)
        until("there", 20_000) { phone.playOn == PlayOn.There }
        assertEquals(1500, phone.commands("open").last().getInt("index"))
        assertEquals("s1500", pc.title)
    }

    @Test
    fun shuffledSongsGoInTheirPlayOrder() = together {
        for (mode in listOf(ShuffleMode.Smart, ShuffleMode.Random)) {
            phone.player.queue.setShuffleMode(mode)
            phone.player.load(phone.songs("a", "b", "c", "d"), 2, 0, true)
            phone.player.queue.playNext(phone.songs("b"))
            phone.control.setPlayOn(PlayOn.There)
            until("there") { phone.playOn == PlayOn.There }
            val sent = pc.player.queue.items.map { it.title }
            assertEquals(listOf("c", "b"), sent.take(2))
            assertEquals(listOf("a", "b", "b", "c", "d"), sent.sorted())
            if (mode == ShuffleMode.Smart) assertEquals(phone.player.playOrder().first.map { it.title }, sent)
            phone.control.setPlayOn(PlayOn.Here)
            until("back") { phone.playing && !pc.playing }
        }
    }

    @Test
    fun aSongChosenHerePlaysThere() = together {
        phone.player.load(phone.songs("a"), 0, 0, true)
        phone.control.setPlayOn(PlayOn.There)
        until("there") { phone.playOn == PlayOn.There }
        phone.player.choose(phone.songs("b", "c"), 1)
        until("chosen") { pc.title == "c" && pc.playing }
        assertFalse(phone.playing)
        assertEquals("c", phone.title) // its queue here, for coming back
        // Play on the lock screen: the music is here again.
        phone.player.pressPlay()
        until("here") { phone.playOn == PlayOn.Here }
        assertTrue(phone.playing)
    }

    // --- Both ------------------------------------------------------------------------

    @Test
    fun bothPlayTheSameSongThoughTheClocksDiffer() = together(clockOffset = 100_000) {
        playOnBoth(phone, pc)
        assertEquals("a", pc.title)
        near(phone.player.positionMs(), pc.player.positionMs())
        assertTrue(phone.player.leading && pc.player.following)
        val play = phone.sent("group.play").first()
        near(play.getLong("startAt"), pc.link.clock(), 2_000) // in the PC's clock
        until("role") { pc.control.player.value != null && phone.sent("player.state").last().getString("group") == "leader" && pc.sent("player.state").last().getString("group") == "follower" }

        phone.player.seekTo(100_000)
        until("seek") { pc.player.positionMs() > 99_000 }
        near(phone.player.positionMs(), pc.player.positionMs())
        phone.player.pause()
        until("pause") { !pc.playing }
        near(phone.player.positionMs(), pc.player.positionMs(), 5)
        phone.player.play()
        until("resume") { pc.playing }
        phone.player.next()
        until("next") { pc.title == "b" }
        near(phone.player.positionMs(), pc.player.positionMs())
    }

    @Test
    fun andWithTheOtherClockBehind() = together(clockOffset = 100_000) {
        playOnBoth(pc, phone)
        near(pc.player.positionMs(), phone.player.positionMs())
        pc.player.next()
        until("next") { phone.title == "b" && phone.playing }
        near(pc.player.positionMs(), phone.player.positionMs())
    }

    @Test
    fun aCrossfadeOnTheLeaderStartsWhereItIs() = together {
        playOnBoth(phone, pc)
        phone.player.crossfadeInto(6_000)
        until("next") { pc.title == "b" && pc.playing }
        near(phone.player.positionMs(), pc.player.positionMs())
        assertTrue(pc.player.positionMs() >= 5_500)
    }

    @Test
    fun bothAtOnceThePcLeads() = together {
        phone.player.load(phone.songs("a"), 0, 0, true)
        pc.player.load(pc.songs("b"), 0, 0, true)
        phone.control.setPlayOn(PlayOn.Both)
        pc.control.setPlayOn(PlayOn.Both)
        until("both") { phone.playOn == PlayOn.Both && pc.playOn == PlayOn.Both && phone.title == "b" }
        delay(300)
        assertTrue(phone.player.following && !pc.player.following && pc.player.leading && !phone.player.leading)
        assertNull(phone.notice)
        assertNull(pc.notice)
    }

    @Test
    fun followersButtonsGoToTheLeader() = together {
        playOnBoth(pc, phone)
        phone.player.pressPause()
        until("paused") { !pc.playing && !phone.playing }
        phone.player.pressPlay()
        until("plays") { pc.playing && phone.playing }
        phone.player.pressNext()
        until("next") { pc.title == "b" && phone.title == "b" }
        phone.player.choose(phone.songs("d", "c"), 0)
        until("chosen") { pc.title == "d" && phone.title == "d" }
        assertEquals(listOf("next"), pc.player.log.filter { it == "next" })
        // Volume stays here.
        phone.player.setVolume(30)
        assertEquals(100, pc.player.state.value.volume)
    }

    @Test
    fun theFollowerWaitsAtTheEndAndGetsItsQueueBack() = together {
        phone.player.load(phone.songs("c", "d"), 1, 42_000, true)
        playOnBoth(pc, phone)
        assertEquals("a", phone.title)
        pc.control.setPlayOn(PlayOn.Here)
        until("ended") { !phone.player.following }
        assertEquals("d", phone.title)
        assertFalse(phone.playing)
        near(42_000, phone.player.positionMs())
        assertEquals(listOf("c", "d"), phone.player.queue.items.map { it.title })
        assertTrue(pc.playing)
        assertFalse(pc.player.leading)
        assertEquals(PlayOn.Here, phone.playOn)
    }

    @Test
    fun theFollowerCanEndItAndTakeTheMusic() = together {
        playOnBoth(pc, phone)
        until("state") { phone.control.player.value?.title == "a" && phone.control.player.value?.playing == true }
        phone.control.setPlayOn(PlayOn.Here)
        until("here") { phone.playing && !pc.playing && !phone.player.following }
        assertEquals("a", phone.title)
        near(60_000, phone.player.positionMs(), 1_500)
        assertEquals(PlayOn.Here, pc.playOn)
    }

    @Test
    fun aSongTheFollowerLacksIsQuiet() = together(pcHas = listOf("a", "c")) {
        playOnBoth(phone, pc)
        phone.player.next()
        until("told") { phone.notice == RemoteNotice.OnlyHere("b") }
        until("told there") { pc.notice == RemoteNotice.OnlyHere("b", here = false) }
        assertFalse(pc.playing)
        assertFalse(phone.sent("group.play").last().has("e"))
        assertTrue(phone.playing)
        assertEquals(PlayOn.Both, phone.playOn)
        // Told once, not after every seek.
        phone.control.noticeShown()
        phone.player.seekTo(9_000)
        delay(300)
        assertNull(phone.notice)
        phone.player.next()
        until("together again") { pc.title == "c" && pc.playing }
    }

    @Test
    fun aFileThatIsGoneOnTheFollower() = together {
        pc.player.gone += "pc:b"
        playOnBoth(phone, pc)
        phone.player.next()
        until("told") { phone.notice == RemoteNotice.OnlyHere("b") }
        assertTrue(phone.sent("group.play").last().has("e"))
        assertFalse(pc.playing)
    }

    @Test
    fun bothWithAMissingSongAsksFirst() = together(pcHas = listOf("b")) {
        phone.player.load(phone.songs("a", "b"), 0, 0, true)
        phone.control.setPlayOn(PlayOn.Both)
        until("asked") { phone.notice == RemoteNotice.SongMissing("a", PlayOn.Both) }
        assertEquals(PlayOn.Here, phone.playOn)
        assertFalse(pc.player.following)
        phone.copy = {
            pc.library["a"] = Track(uri = "pc:a", title = "a", durationMs = 4 * minutes)
            "pc:a"
        }
        phone.control.copyAndPlay()
        until("both") { pc.title == "a" && pc.playing && phone.playOn == PlayOn.Both }
    }

    @Test
    fun onlyBigDriftIsCorrected() = together {
        playOnBoth(pc, phone)
        delay(1_100) // right after a start nothing is corrected
        phone.player.log.clear()
        fun state(offBy: Long) = JSONObject().put("seq", 1_000_000 + offBy).put("playing", true).put("e", "pc:a").put("title", "a")
            .put("durMs", 4 * minutes).put("posMs", phone.player.positionMs() + offBy).put("at", pc.link.clock())
        pc.link.tell("player.state", state(1_500))
        delay(100)
        assertEquals(emptyList<String>(), phone.player.log)
        val before = phone.player.positionMs()
        pc.link.tell("player.state", state(5_000))
        until("one jump") { phone.player.log.size == 1 }
        near(before + 5_000, phone.player.positionMs())
        // A state about another song, or a paused one, moves nothing.
        pc.link.tell("player.state", state(60_000).put("e", "pc:b"))
        pc.link.tell("player.state", state(61_000).put("playing", false))
        delay(100)
        assertEquals(1, phone.player.log.size)
    }

    @Test
    fun aLostConnectionEndsIt() = together {
        phone.player.load(phone.songs("d"), 0, 10_000, false)
        playOnBoth(pc, phone)
        connect(false)
        until("ended") { phone.playOn == PlayOn.Here && pc.playOn == PlayOn.Here }
        assertTrue(pc.playing)
        assertTrue(phone.playing && phone.player.finishing) // its song goes on to the end
        assertEquals("a", phone.title)
        connect(true)
        until("connected") { phone.control.player.value != null }
        delay(200)
        assertEquals(PlayOn.Here, phone.playOn) // doesn't start again by itself
        assertEquals("bad", codeOf { pc.link.ask("group.play", JSONObject().put("e", "phone:b").put("posMs", 0)) })
        assertEquals("a", phone.title)
    }

    @Test
    fun aQuickReconnectEndsItToo() = together {
        playOnBoth(pc, phone)
        connect(false)
        connect(true) // nobody saw the gap
        until("ended") { phone.playOn == PlayOn.Here && pc.playOn == PlayOn.Here }
    }

    @Test
    fun aCallOnTheFollowerStopsOnlyIt() = together {
        playOnBoth(pc, phone)
        phone.player.call(true)
        delay(100)
        assertTrue(pc.playing)
        phone.player.call(false) // the call ends: still quiet
        delay(100)
        assertFalse(phone.playing)
        pc.player.next()
        delay(200)
        assertFalse(phone.playing) // only remembered
        phone.player.pressPlay()
        until("joined") { phone.playing }
        assertEquals("b", phone.title)
        near(pc.player.positionMs(), phone.player.positionMs())
        assertTrue(phone.commands("play").isEmpty())
    }

    @Test
    fun aCallOnTheLeaderLetsTheFollowerPlay() = together {
        playOnBoth(phone, pc)
        phone.player.call(true)
        delay(300)
        assertTrue(pc.playing)
        assertTrue(phone.sent("group.pause").isEmpty())
        val plays = phone.sent("group.play").size
        phone.player.call(false)
        until("told where it is") { phone.sent("group.play").size == plays + 1 }
        near(phone.player.positionMs(), pc.player.positionMs())
    }

    @Test
    fun brokenGroupMessages() = together {
        assertEquals("bad", codeOf { pc.link.ask("group.play", JSONObject().put("e", "phone:a")) }) // no group
        pc.link.tell("group.pause")
        pc.link.tell("group.stop")
        assertNull(codeOf { pc.link.ask("group.start") })
        assertEquals("not_found", codeOf { pc.link.ask("group.play") })
        assertEquals("not_found", codeOf { pc.link.ask("group.play", JSONObject().put("e", 7)) })
        // Times that make no sense count as now; past the end, it waits there.
        assertNull(codeOf { pc.link.ask("group.play", JSONObject().put("e", "phone:a").put("posMs", 1_000).put("startAt", 1e18)) })
        until("plays") { phone.playing }
        near(1_000, phone.player.positionMs())
        assertNull(codeOf { pc.link.ask("group.play", JSONObject().put("e", "phone:b").put("posMs", 1e200)) })
        assertFalse(phone.playing)
        assertEquals("bad", codeOf { pc.link.ask("player.do", JSONObject().put("do", "next")) }) // would come back to the leader
        phone.allow = false
        assertEquals("denied", codeOf { pc.link.ask("group.play", JSONObject().put("e", "phone:a")) })
        assertFalse(phone.player.following)
    }

    @Test
    fun aStartThatIsAheadIsWaitedFor() = together {
        pc.link.ask("group.start")
        // As in the protocol's example: from 0, in 500 ms.
        pc.link.ask("group.play", JSONObject().put("e", "phone:a").put("posMs", 0).put("startAt", phone.link.clock() + 500))
        assertFalse(phone.playing)
        assertEquals("a", phone.title)
        delay(300)
        assertFalse(phone.playing)
        until("starts") { phone.playing }
        near(0, phone.player.positionMs(), 200)
        // A pause before the start wins.
        pc.link.ask("group.play", JSONObject().put("e", "phone:b").put("posMs", 0).put("startAt", phone.link.clock() + 400))
        pc.link.tell("group.pause", JSONObject().put("posMs", 0))
        delay(700)
        assertFalse(phone.playing)
        assertNotNull(phone.player.followed)
    }

    @Test
    fun radioOnTheLeaderEndsIt() = together {
        playOnBoth(phone, pc)
        phone.player.choose(listOf(Track(uri = "http://radio", title = "X", station = RadioStation(uuid = "1", name = "X", streamUrl = "http://radio"))), 0)
        until("ended") { phone.playOn == PlayOn.Here && !pc.player.following }
        assertTrue(phone.playing)
        assertFalse(pc.playing)
    }

    @Test
    fun fromThereToBoth() = together {
        phone.player.load(phone.songs("a", "b"), 0, 0, true)
        phone.control.setPlayOn(PlayOn.There)
        until("there") { phone.playOn == PlayOn.There && pc.playing }
        until("heard") { phone.control.player.value?.playing == true }
        phone.control.setPlayOn(PlayOn.Both)
        until("both") { phone.playing && pc.playing && phone.playOn == PlayOn.Both && pc.player.following }
        assertTrue(phone.player.leading)
        // And from both to there.
        phone.control.setPlayOn(PlayOn.There)
        until("there") { phone.playOn == PlayOn.There && pc.playing && !phone.playing && !pc.player.following }
        assertEquals("a", pc.title)
    }
}
