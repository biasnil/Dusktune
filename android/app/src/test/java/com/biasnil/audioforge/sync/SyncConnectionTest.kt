package com.biasnil.audioforge.sync

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import java.io.File
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import kotlin.random.Random

/** The connection between a paired phone and PC, over TLS on this computer (docs/sync/SYNC_PROTOCOL.md, sections 3 and 5). */
class SyncConnectionTest {
    @get:Rule
    val peers = SyncPeers()

    private fun test(block: suspend CoroutineScope.() -> Unit) = runBlocking { withTimeout(90_000) { block() } }

    private suspend fun failure(block: suspend () -> Unit): String = try {
        block()
        "none"
    } catch (e: SyncException) {
        e.code
    }

    private fun json(vararg fields: Pair<String, Any>) = JSONObject().apply { fields.forEach { put(it.first, it.second) } }

    @Test
    fun hello() = test {
        val (phone, pc) = peers.pair()
        val seen = phone.link.peer.value!!
        assertTrue(seen.isPc)
        assertEquals(setOf("library", "sync", "player", "both", "lists"), seen.can)
        assertEquals(SYNC_EXTENSIONS, seen.exts)
        assertEquals("phone", pc.link.peer.value!!.kind)
        assertNull(phone.link.problem.value)
        // For the clock difference of "Both".
        assertTrue(phone.link.ask("ping").getLong("now") > 0)
        assertEquals("pong", pc.link.ask("ping").getString("t"))
    }

    @Test
    fun errorAnswers() = test {
        val (phone, pc) = peers.pair()
        pc.link.on("busy") { throw SyncException("busy") }
        pc.link.on("bug") { error("a bug") }
        pc.link.on("lost") { throw SyncException(SyncException.LOST) }
        pc.link.on("quiet") { }
        pc.link.on("told") { error("nobody waits") }
        assertEquals("busy", failure { phone.link.ask("busy") })
        assertEquals("bad", failure { phone.link.ask("bug") })
        assertEquals("bad", failure { phone.link.ask("lost") })
        assertEquals("unknown", failure { phone.link.ask("something.new") })
        phone.link.tell("told")
        phone.link.tell("something.new")
        assertEquals("ok", phone.link.ask("quiet").getString("t"))
        // Too long to send: the caller hears it, the connection stays.
        assertEquals("bad", failure { phone.link.ask("quiet", json("x" to "y".repeat(SyncFrames.MAX_JSON))) })
        pc.link.on("long") { it.answer("long", json("x" to "y".repeat(SyncFrames.MAX_JSON))) }
        assertEquals("bad", failure { phone.link.ask("long") })
        assertEquals(1, phone.link.peer.value!!.connection)
        assertEquals("ok", phone.link.ask("quiet").getString("t"))
    }

    @Test
    fun noAnswer() = test {
        val (phone, pc) = peers.pair(SyncTimes(answer = 300, retries = quickTimes.retries, askAt = quickTimes.askAt, listen = 900))
        pc.link.on("slow") { delay(1_000) }
        assertEquals(SyncException.LOST, failure { phone.link.ask("slow") })
        // The answer that comes too late bothers nobody.
        delay(1_000)
        assertEquals("pong", phone.link.ask("ping").getString("t"))
    }

    @Test
    fun requestsStartInTheirOrder() = test {
        val (phone, pc) = peers.pair()
        val started = java.util.Collections.synchronizedList(ArrayList<Int>())
        pc.link.on("count") {
            started += it.json.getInt("n")
            delay(Random.nextLong(5)) // answered in any order
            it.answer("counted", json("n" to it.json.getInt("n")))
        }
        val told = java.util.Collections.synchronizedList(ArrayList<Int>())
        pc.link.on("tell") {
            delay(if (it.json.getInt("n") % 50 == 0) 5 else 0)
            told += it.json.getInt("n")
        }
        val answers = (0 until 200).map { n ->
            async { phone.link.ask("count", json("n" to n)).getInt("n") }.also { phone.link.tell("tell", json("n" to n)) }
        }.awaitAll()
        assertEquals((0 until 200).toList(), answers)
        assertEquals((0 until 200).toList(), started.toList())
        withTimeout(5_000) { while (told.size < 200) delay(10) }
        assertEquals((0 until 200).toList(), told.toList())
    }

    @Test
    fun aHandlerMayAskBack() = test {
        val (phone, pc) = peers.pair()
        phone.link.on("your.name") { it.answer("name", json("name" to "Pixel")) }
        pc.link.on("greet") { it.answer("greeting", json("text" to "Hello " + pc.link.ask("your.name").getString("name"))) }
        assertEquals("Hello Pixel", phone.link.ask("greet").getString("text"))
    }

    @Test
    fun aBigFileWithASlowReader() = test {
        val (phone, pc) = peers.pair()
        val size = 20 * 1024 * 1024
        val file = Random(7).nextBytes(size)
        val piece = 256 * 1024
        val sent = AtomicLong()
        pc.link.on("file.get") {
            it.answer("file.begin", json("n" to 3, "size" to size))
            val buffer = ByteArray(piece)
            for (at in 0 until size step piece) {
                val count = minOf(piece, size - at)
                System.arraycopy(file, at, buffer, 0, count) // the same buffer again and again
                pc.link.sendBytes(3, buffer, count)
                sent.addAndGet(count.toLong())
            }
            pc.link.tell("file.end", json("n" to 3))
        }
        var ready = false
        var got = 0L
        var lead = 0L
        val digest = MessageDigest.getInstance("SHA-256")
        val done = kotlinx.coroutines.CompletableDeferred<Long>()
        phone.link.onBytes { n, data ->
            assertTrue(ready && n == 3)
            if (got < 6 * 1024 * 1024) delay(30) // a slow card, at first
            lead = maxOf(lead, sent.get() - got)
            digest.update(data)
            got += data.size
        }
        phone.link.on("file.end") { done.complete(got) }
        // The phone opens the transfer connection by itself.
        phone.link.ask("file.get", json("e" to "x")) { ready = it.getInt("size") == size }
        // Meanwhile Pause isn't held up.
        repeat(5) {
            val asked = testClock()
            phone.link.ask("ping")
            assertTrue(testClock() - asked < 1_000)
            delay(50)
        }
        assertEquals(size.toLong(), done.await())
        assertArrayEquals(MessageDigest.getInstance("SHA-256").digest(file), digest.digest())
        assertTrue("$lead bytes ahead", lead < 12 * 1024 * 1024) // 1 MiB here, the rest is what this computer's sockets hold
        assertEquals(1, phone.link.peer.value!!.connection)
    }

    @Test
    fun thePcAsksForFilesToo() = test {
        val (phone, pc) = peers.pair()
        phone.link.on("file.get") {
            it.answer("file.begin", json("n" to 1))
            phone.link.sendBytes(1, byteArrayOf(1, 2, 3), 2)
            throw SyncException("not_found") // it went away while it was read
        }
        val events = java.util.Collections.synchronizedList(ArrayList<String>())
        pc.link.onBytes { n, data -> events += "$n:${data.size}" }
        pc.link.on("error") { events += it.json.getInt("re").toString() + it.json.getString("code") }
        val begin = pc.link.ask("file.get", json("e" to "x")) { events += "begin" }
        withTimeout(5_000) { while (events.size < 3) delay(10) }
        assertEquals(listOf("begin", "1:2", "${begin.getInt("re")}not_found"), events.toList())
        // Both at once, over the one transfer connection.
        pc.link.on("file.get") { it.answer("file.begin", json("n" to 9)) }
        assertEquals(9, phone.link.ask("file.get").getInt("n"))
    }

    @Test
    fun theTransferConnectionClosesByItself() = test {
        val (phone, pc) = peers.pair(SyncTimes(idleTransfer = 300, retries = quickTimes.retries, askAt = quickTimes.askAt, listen = 900))
        pc.link.on("file.get") { it.answer("file.begin", json("n" to 1)) }
        assertEquals("lost", failure { phone.link.sendBytes(1, ByteArray(1), 1) })
        phone.link.ask("file.get")
        phone.link.sendBytes(1, ByteArray(1), 1)
        delay(1_000)
        assertEquals("lost", failure { phone.link.tell("file.cancel", json("n" to 1)) })
        // Not a lost connection, and it's there again when it's needed.
        assertEquals(1, phone.link.peer.value!!.connection)
        phone.link.ask("file.get")
    }

    @Test
    fun aFileThatBreaksOffCountsAsLost() = test {
        val (phone, pc) = peers.pair()
        pc.link.on("file.get") { it.answer("file.begin", json("n" to 1)) }
        phone.link.ask("file.get")
        phone.network.sockets.last().close() // only the transfer connection
        // Whoever waits for the rest sees a new connection.
        assertEquals(2, phone.connected(after = 1).connection)
    }

    @Test
    fun reconnects() = test {
        val (phone, pc) = peers.pair()
        pc.link.on("never") { delay(60_000) }
        val asking = async { failure { phone.link.ask("never") } }
        delay(200)
        phone.network.cut()
        assertEquals("lost", asking.await())
        phone.connected(after = 1)
        pc.connected(after = 1)
        assertEquals("pong", pc.link.ask("ping").getString("t"))
        assertNull(phone.link.problem.value)
        // And with another network.
        phone.network.current.value = "another"
        phone.connected(after = 2)
        // Handlers are still there.
        phone.link.on("still") { }
        pc.connected(after = 2)
        assertEquals("ok", pc.link.ask("still").getString("t"))
    }

    @Test
    fun findsThePcOnAnotherPort() = test {
        val (phone, pc) = peers.pair()
        val pcDir = pc.dir
        pc.close()
        assertEquals(LinkProblem.NotFound, phone.link.problem.wait { it != null })
        assertNull(phone.link.peer.value)
        assertEquals("DESK-1", phone.link.pairedName.value)
        val again = peers.pc(dir = pcDir)
        phone.connected(after = 1)
        again.connected()
        assertNull(phone.link.problem.value)
    }

    @Test
    fun onlyWhileWanted() = test {
        val (phone, pc) = peers.pair()
        phone.wanted.value = false
        phone.link.peer.wait { it == null }
        pc.link.peer.wait { it == null }
        assertEquals("lost", failure { phone.link.ask("ping") })
        delay(500)
        assertNull(phone.link.peer.value)
        assertNull(phone.link.problem.value)
        phone.wanted.value = true
        phone.connected(after = 1)
    }

    @Test
    fun forgottenByThePhone() = test {
        val (phone, pc) = peers.pair()
        phone.link.forget()
        assertEquals(LinkProblem.NotPairedAnyMore, pc.link.problem.wait { it != null })
        pc.link.peer.wait { it == null }
        phone.link.pairedName.wait { it == null }
        assertNull(phone.link.problem.value)
        assertTrue(!SyncStore.hasPaired(phone.dir))
    }

    @Test
    fun forgottenByThePcWhileThePhoneWasAway() = test {
        val (phone, pc) = peers.pair()
        phone.wanted.value = false
        pc.link.peer.wait { it == null }
        pc.link.forget()
        pc.link.pairedName.wait { it == null }
        phone.wanted.value = true
        assertEquals(LinkProblem.NotPairedAnyMore, phone.link.problem.wait { it != null })
        // It doesn't keep trying...
        val tried = phone.network.sockets.size
        delay(1_000)
        assertEquals(tried, phone.network.sockets.size)
        // ...except when the user asks.
        phone.link.connectNow()
        withTimeout(5_000) { while (phone.network.sockets.size == tried) delay(10) }
        // Pairing again puts it right.
        pc.link.showCode()
        phone.link.joinScanned(pc.showing().qr)
        phone.connected(after = 1)
        assertNull(phone.link.problem.value)
    }

    @Test
    fun aCertificateNobodyKnows() = test {
        val (phone, _) = peers.pair()
        val port = phone.store.addresses.first().port
        val stranger = SyncSocket.connect(testIdentity("middle1"), phone.network, SyncAddress("10.0.0.1", port), null, 3_000, 3_000)
        // Asks at once, and gets the one word there is for it.
        runCatching { stranger.write(json("t" to "hello", "v" to 1, "kind" to "phone", "channel" to "control")) }
        val bye = stranger.json()!!
        assertEquals("bye", bye.getString("t"))
        assertEquals("not_paired", bye.getString("why"))
        assertNull(runCatching { stranger.json() }.getOrNull())
        // The real phone wasn't disturbed.
        assertEquals(1, phone.link.peer.value!!.connection)
    }

    @Test
    fun aFalsePcGetsNothing() = test {
        val phoneId = testIdentity("phone").fingerprint
        val dir = peers.newDir()
        val server = peers.server()
        // Its address and key are right, its certificate isn't.
        SyncStore(dir).pair(PairedDevice(testIdentity("pc").fingerprint, "pc", phoneId), "DESK-1", listOf(SyncAddress("10.0.0.1", server.localPort)))
        val heard = AtomicInteger()
        peers.scope.launch(kotlinx.coroutines.Dispatchers.IO) {
            while (true) {
                val raw = runCatching { server.accept() }.getOrNull() ?: return@launch
                runCatching { SyncSocket.accept(testIdentity("middle1"), raw, "10.0.0.1", 3_000).json()?.let { heard.incrementAndGet() } }
            }
        }
        val phone = peers.phone(dir = dir)
        assertEquals(LinkProblem.NotFound, phone.link.problem.wait { it != null })
        assertEquals(0, heard.get())
        assertNull(phone.link.peer.value)
    }

    /** Plays the PC by hand: [talk] gets the connection after both hellos. */
    private fun handmadePc(hello: JSONObject, talk: suspend (SyncSocket) -> Unit): File {
        val server = peers.server()
        peers.scope.launch(kotlinx.coroutines.Dispatchers.IO) {
            while (true) {
                val raw = runCatching { server.accept() }.getOrNull() ?: return@launch
                launch {
                    runCatching {
                        val socket = SyncSocket.accept(testIdentity("pc"), raw, "10.0.0.1", 3_000)
                        assertEquals("control", socket.json()!!.getString("channel"))
                        socket.write(hello)
                        talk(socket)
                    }
                }
            }
        }
        return peers.newDir().also {
            SyncStore(it).pair(PairedDevice(testIdentity("pc").fingerprint, "pc", testIdentity("phone").fingerprint), "DESK-1", listOf(SyncAddress("10.0.0.1", server.localPort)))
        }
    }

    private val pcHello = json("t" to "hello", "v" to 1, "min" to 1, "name" to "DESK\u0007-1", "kind" to "pc", "can" to JSONArray(listOf("player", "fly", 7)), "exts" to JSONArray(listOf("mp3", "exe")))

    @Test
    fun hostileFrames() = test {
        for (bad in listOf("7fffffff01", "0000000109", "00000003015b5d", "000000080200000001aabbcc", "00000000")) {
            val phone = peers.phone(dir = handmadePc(pcHello) { it.write(bad.hexToBytes(bad.length / 2)!!); delay(5_000) })
            // Closed, and tried again; never a crash.
            phone.connected(after = 1)
            assertEquals("DESK-1", phone.link.pairedName.value)
            phone.close()
        }
        val odd = listOf("""{}""", """{"t":5,"id":1}""", """{"re":"x"}""", """{"t":"ok","re":99}""", """{"t":"ping","id":"x"}""", """{"t":"ping","id":4}""")
        var answer: JSONObject? = null
        val phone = peers.phone(dir = handmadePc(pcHello) { socket ->
            odd.forEach { socket.write(JSONObject(it)) }
            answer = socket.json()
            delay(20_000)
        })
        val peer = phone.connected()
        assertEquals("DESK-1", peer.name) // without the control character
        assertEquals(setOf("player"), peer.can)
        assertEquals(setOf("mp3"), peer.exts)
        withTimeout(5_000) { while (answer == null) delay(10) }
        assertEquals("pong", answer!!.getString("t"))
        assertEquals(4, answer!!.getInt("re"))
        assertEquals(1, phone.link.peer.value!!.connection)
    }

    @Test
    fun silenceIsTheEnd() = test {
        val phone = peers.phone(SyncTimes(silence = 400, retries = quickTimes.retries), handmadePc(pcHello) { delay(20_000) })
        phone.connected()
        phone.connected(after = 1)
    }

    @Test
    fun pingsWhenItIsQuiet() = test {
        val (phone, _) = peers.pair(SyncTimes(ping = 100, silence = 600, retries = quickTimes.retries, askAt = quickTimes.askAt, listen = 900))
        delay(2_000)
        assertEquals(1, phone.link.peer.value!!.connection)
    }

    @Test
    fun versionsThatDontFit() = test {
        val newer = peers.phone(dir = handmadePc(JSONObject(pcHello.toString()).put("v", 3).put("min", 2)) { })
        assertEquals(LinkProblem.UpdateHere, newer.link.problem.wait { it != null })
        newer.close()
        val older = peers.phone(dir = handmadePc(JSONObject(pcHello.toString()).put("v", 0).put("min", 0)) { })
        assertEquals(LinkProblem.UpdateThere, older.link.problem.wait { it != null })
    }

    @Test
    fun cancelledCallers() = test {
        val (phone, pc) = peers.pair()
        pc.link.on("never") { delay(60_000) }
        assertNull(withTimeoutOrNull(200) { phone.link.ask("never") })
        // A sender that is stuck behind a reader that doesn't read can be cancelled, and nothing else suffers.
        pc.link.on("file.get") { it.answer("file.begin", json("n" to 1)) }
        pc.link.onBytes { _, _ -> delay(200) }
        phone.link.ask("file.get")
        val sending = launch { while (true) phone.link.sendBytes(1, ByteArray(256 * 1024), 256 * 1024) }
        delay(300)
        val asked = testClock()
        sending.cancel()
        sending.join()
        assertTrue(testClock() - asked < 500)
        assertEquals("pong", phone.link.ask("ping").getString("t"))
        assertEquals(1, phone.link.peer.value!!.connection)
    }

    @Test
    fun anotherKeyMeansNotPaired() = test {
        val dir = peers.newDir()
        SyncStore(dir).pair(PairedDevice(testIdentity("pc").fingerprint, "pc", testIdentity("middle1").fingerprint), "DESK-1", emptyList())
        val phone = peers.phone(dir = dir)
        withTimeout(5_000) { while (SyncStore.hasPaired(dir)) delay(10) }
        assertNull(phone.link.pairedName.value)
    }

    @Test
    fun store() {
        val dir = File(peers.newDir(), "sync") // made when it's needed
        val store = SyncStore(dir)
        store.load()
        assertNull(store.paired.value)
        val id = store.entryId("content://media/1")
        assertTrue(id, Regex("[0-9a-f]{32}").matches(id))
        assertEquals(id, SyncStore(dir).entryId("content://media/1"))
        assertNotEquals(id, store.entryId("content://media/2"))
        assertNotEquals(id, SyncStore(peers.newDir()).entryId("content://media/1"))

        val device = PairedDevice(ByteArray(32) { 1 }, "pc", ByteArray(32) { 2 })
        store.pair(device, "DESK-1", listOf(SyncAddress("192.168.1.2", 45833)))
        store.reached(device, SyncAddress("192.168.1.3", 45900), "DESK-2")
        store.reached(PairedDevice(ByteArray(32), "pc", ByteArray(32)), SyncAddress("192.168.1.9", 1), "X") // of a pairing that is over
        val read = SyncStore(dir).apply { load() }
        assertEquals("DESK-2", read.name.value)
        assertEquals(listOf(SyncAddress("192.168.1.3", 45900), SyncAddress("192.168.1.2", 45833)), read.addresses)
        assertArrayEquals(device.own, read.paired.value!!.own)
        // An address that isn't at home is never read, and a broken file is no pairing.
        File(dir, "paired.json").writeText(File(dir, "paired.json").readText().replace("192.168.1.3", "8.8.8.8"))
        assertEquals(listOf(SyncAddress("192.168.1.2", 45833)), SyncStore(dir).apply { load() }.addresses)
        File(dir, "paired.json").writeText("{\"f\":")
        assertNull(SyncStore(dir).apply { load() }.paired.value)
    }

    @Test
    fun broadcastAddresses() {
        fun of(host: String, prefix: Int) = broadcastOf(numericAddress(host)!!.address, prefix).hostAddress
        assertEquals("192.168.1.255", of("192.168.1.20", 24))
        assertEquals("10.0.3.255", of("10.0.1.4", 22))
        assertEquals("10.0.1.4", of("10.0.1.4", 32))
        assertEquals("255.255.255.255", broadcastOf(ByteArray(4), 0).hostAddress)
        assertNull(numericAddress("127.0.0.1"))
        assertNull(numericAddress("example.com"))
        assertEquals("192.168.1.5", numericAddress("::ffff:192.168.1.5")!!.hostAddress)
    }

    @Test
    fun answersAreHintsOnly() = test {
        val port = freeUdpPort()
        val good = SyncFinder.here("PC\u202e", "pc", 45833, ByteArray(32), true)
        suspend fun ask(answer: JSONObject): List<SyncFinder.Answer> {
            val free = freeUdpPort()
            peers.answerer("127.0.0.1", free, answer)
            val found = ArrayList<SyncFinder.Answer>()
            SyncFinder.find(LoopbackNetwork(), free, listOf(0), 300).collect { found += it }
            return found
        }
        assertEquals(FoundDevice("PC", "pc", SyncAddress("10.0.0.1", 45833), "00000000"), ask(good).single().device)
        for ((key, value) in listOf("port" to 0, "port" to "45833", "kind" to "tv", "key" to "zz", "v" to 2, "af" to "find", "name" to 5, "extra" to "x".repeat(500))) {
            assertEquals("$key $value", 0, ask(JSONObject(good.toString()).put(key, value)).size)
        }
        // At most five answers a second, and only to the exact question.
        val answering = launch { SyncFinder.answer(LoopbackNetwork(), port, ::testClock) { good } }
        delay(200)
        java.net.DatagramSocket().use { socket ->
            socket.soTimeout = 500
            fun send(text: String) = socket.send(java.net.DatagramPacket(text.toByteArray(), text.length, java.net.InetSocketAddress("127.0.0.1", port)))
            fun answers() = generateSequence { runCatching { socket.receive(java.net.DatagramPacket(ByteArray(600), 600)) }.getOrNull() }.count()
            kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
                for (other in listOf("hello", """{"af":"find"}""", """{"af":"find","v":2}""", """{"af":"find","v":1,"x":1}""")) send(other)
                assertEquals(0, answers())
                repeat(20) { send("""{"af":"find","v":1}""") }
                assertEquals(5, answers())
            }
        }
        answering.cancel()
    }
}
