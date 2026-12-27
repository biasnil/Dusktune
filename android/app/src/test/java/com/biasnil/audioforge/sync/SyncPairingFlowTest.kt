package com.biasnil.audioforge.sync

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import org.json.JSONObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import java.io.Closeable
import java.io.IOException

/** Pairing between two real connections over TLS on this computer (docs/sync/SYNC_PROTOCOL.md, section 4). */
class SyncPairingFlowTest {
    @get:Rule
    val peers = SyncPeers()

    private fun test(block: suspend kotlinx.coroutines.CoroutineScope.() -> Unit) = runBlocking { withTimeout(60_000) { block() } }

    private suspend fun problem(peer: SyncPeers.Peer): LinkProblem = (peer.link.state.wait { it is PairState.Failed } as PairState.Failed).problem

    private suspend fun checkConnected(phone: SyncPeers.Peer, pc: SyncPeers.Peer) {
        assertEquals("DESK-1", phone.connected().name)
        assertEquals("Pixel", pc.connected().name)
        assertEquals("DESK-1", phone.link.pairedName.value)
        // Remembered with the certificates that were really used, also after a restart.
        assertArrayEquals(pc.identity.fingerprint, SyncStore(phone.dir).apply { load() }.paired.value!!.fingerprint)
        assertArrayEquals(phone.identity.fingerprint, SyncStore(pc.dir).apply { load() }.paired.value!!.fingerprint)
        phone.link.on("hi") { it.answer("hello.you", JSONObject().put("n", it.json.getInt("n") + 1)) }
        assertEquals(8, pc.link.ask("hi", JSONObject().put("n", 7)).getInt("n"))
    }

    @Test
    fun phoneScansPc() = test {
        val (phone, pc) = peers.phone() to peers.pc()
        pc.link.showCode()
        phone.link.joinScanned(pc.showing().qr)
        assertEquals(PairState.Paired("DESK-1"), phone.link.state.wait { it is PairState.Paired })
        assertEquals(PairState.Paired("Pixel"), pc.link.state.wait { it is PairState.Paired })
        checkConnected(phone, pc)
        phone.link.stop()
        assertEquals(PairState.Off, phone.link.state.value)
    }

    @Test
    fun phoneTypesThePcsCode() = test {
        val (phone, pc) = peers.phone() to peers.pc()
        pc.link.showCode()
        val code = pc.showing().code
        assertFalse(phone.link.joinTyped("K7QF-2M9")) // too short: nothing starts
        assertEquals(PairState.Off, phone.link.state.value)
        assertTrue(phone.link.joinTyped(" " + code.lowercase().replace("-", " ")))
        checkConnected(phone, pc)
    }

    @Test
    fun pcScansPhone() = test {
        val (phone, pc) = peers.phone() to peers.pc()
        phone.link.showCode()
        pc.link.joinScanned(phone.showing().qr)
        assertEquals(PairState.Paired("Pixel"), pc.link.state.wait { it is PairState.Paired })
        assertEquals(PairState.Paired("DESK-1"), phone.link.state.wait { it is PairState.Paired })
        // The phone learned the PC's port from pair.start.
        checkConnected(phone, pc)
    }

    @Test
    fun pcTypesThePhonesCode() = test {
        val (phone, pc) = peers.phone() to peers.pc()
        phone.link.showCode()
        assertTrue(pc.link.joinTyped(phone.showing().code))
        checkConnected(phone, pc)
    }

    @Test
    fun wrongCode() = test {
        val (phone, pc) = peers.phone() to peers.pc()
        pc.link.showCode()
        val shown = pc.showing()
        phone.link.joinTyped(if (shown.code == "0000-0000") "1111-1111" else "0000-0000")
        assertEquals(LinkProblem.WrongCode, problem(phone))
        assertNull(phone.store.paired.value)
        assertNull(pc.store.paired.value)
        assertEquals(shown, pc.link.state.value)
        // The same code still works.
        phone.link.joinTyped(shown.code)
        checkConnected(phone, pc)
    }

    @Test
    fun codeOnlyWorksOnce() = test {
        val (phone, pc) = peers.phone() to peers.pc()
        pc.link.showCode()
        val shown = pc.showing()
        phone.link.joinScanned(shown.qr)
        phone.link.state.wait { it is PairState.Paired }
        pc.link.state.wait { it is PairState.Paired }
        val other = peers.phone(alias = "middle1")
        pc.link.showCode()
        assertNotEquals(shown.code, pc.showing().code)
        other.link.joinScanned(shown.qr)
        assertEquals(LinkProblem.Expired, problem(other))
        assertArrayEquals(phone.identity.fingerprint, pc.store.paired.value!!.fingerprint)
    }

    @Test
    fun expiredCode() = test {
        val (phone, pc) = peers.phone() to peers.pc(SyncTimes(codeLife = 3_000))
        pc.link.showCode()
        val old = pc.showing()
        pc.link.state.wait { it is PairState.Showing && it != old }
        // Read just before the new one came: "expired", not "wrong".
        phone.link.joinScanned(old.qr)
        assertEquals(LinkProblem.Expired, problem(phone))
        phone.link.joinTyped(old.code)
        phone.link.state.wait { it is PairState.Joining }
        assertEquals(LinkProblem.Expired, problem(phone))
        assertNull(pc.store.paired.value)
        assertNull(phone.store.paired.value)
    }

    @Test
    fun nothingShown() = test {
        val (phone, pc) = peers.phone() to peers.pc()
        pc.link.showCode()
        val old = pc.showing()
        pc.link.stop()
        delay(300)
        phone.link.joinScanned(old.qr)
        assertEquals(LinkProblem.Expired, problem(phone))
        phone.link.joinTyped(old.code)
        phone.link.state.wait { it is PairState.Joining }
        assertEquals(LinkProblem.NotFound, problem(phone))
    }

    @Test
    fun otherCodes() = test {
        val phone = peers.phone()
        phone.link.joinScanned("https://example.com")
        assertEquals(LinkProblem.NotDusktune, problem(phone))
        phone.link.joinScanned("AFSYNC:2?x=1")
        assertEquals(LinkProblem.UpdateHere, problem(phone))
        phone.network.current.value = null
        phone.link.joinTyped("K7QF-2M9X")
        assertEquals(LinkProblem.NoWifi, (phone.link.state.wait { it == PairState.Failed(LinkProblem.NoWifi) } as PairState.Failed).problem)
        phone.link.showCode()
        assertEquals(LinkProblem.NoWifi, problem(phone))
        phone.network.current.value = "wifi again"
        phone.showing()
    }

    /** Passes messages on between a phone and a PC, with a certificate of its own towards each. */
    private suspend fun kotlinx.coroutines.CoroutineScope.middle(pc: SyncPeers.Peer, pcPort: Int): Pair<Int, MutableList<String>> {
        val server = peers.server()
        val seen = java.util.Collections.synchronizedList(ArrayList<String>())
        peers.scope.launch {
            while (true) {
                val raw = withContext(Dispatchers.IO) { runCatching { server.accept() }.getOrNull() } ?: return@launch
                launch {
                    runCatching {
                        val phoneSide = SyncSocket.accept(testIdentity("middle1"), raw, "10.0.0.1", 5_000)
                        val pcSide = SyncSocket.connect(testIdentity("middle2"), pc.network, SyncAddress("10.0.0.1", pcPort), null, 5_000, 5_000)
                        suspend fun pass(from: SyncSocket, to: SyncSocket) {
                            while (true) from.json(20_000)!!.also { seen += it.getString("t") }.let { to.write(it) }
                        }
                        launch { runCatching { pass(phoneSide, pcSide) }; pcSide.abort() }
                        launch { runCatching { pass(pcSide, phoneSide) }; delay(200); phoneSide.abort() }
                    }
                }
            }
        }
        return server.localPort to seen
    }

    @Test
    fun someoneInTheMiddleGetsNoProof() = test {
        val pc = peers.pc()
        val phone = peers.phone()
        pc.link.showCode()
        val shown = pc.showing()
        val pcPort = (SyncQr.read(shown.qr) as SyncQr.Read.Ok).qr.addresses.first().port
        val (port, seen) = middle(pc, pcPort)
        phone.network.detour = port
        // Typed: the phone can't see that it's the wrong certificate, but the passed-on proof is wrong.
        phone.link.joinTyped(shown.code)
        // It is the PC that finds it wrong; the fake "here" key is no help either.
        assertEquals(LinkProblem.WrongCode, problem(phone))
        assertEquals(listOf("pair.start", "pair.nonce", "pair.proof", "error"), seen.toList())
        // Scanned: it stops before it says anything.
        seen.clear()
        phone.link.joinScanned(shown.qr)
        phone.link.state.wait { it is PairState.Joining }
        assertEquals(LinkProblem.NotFound, problem(phone))
        assertEquals(emptyList<String>(), seen.toList())
        assertNull(pc.store.paired.value)
        assertNull(phone.store.paired.value)
        assertEquals(shown, pc.link.state.value)
    }

    @Test
    fun severalPcsToChooseFrom() = test {
        val port = freeUdpPort()
        // A second one that shows a code: only its answer, nobody is behind it.
        peers.answerer("127.0.0.2", port, SyncFinder.here("OTHER", "pc", 9, ByteArray(32), true))
        val pc = peers.pc()
        pc.link.showCode()
        val real = (SyncQr.read(pc.showing().qr) as SyncQr.Read.Ok).qr
        peers.answerer("127.0.0.1", port, SyncFinder.here("DESK-1", "pc", real.addresses.first().port, pc.identity.fingerprint, true))
        val phone = peers.phone(finds = port)
        val both = object : SyncNetwork by phone.network {
            override fun broadcasts() = listOf("127.0.0.1", "127.0.0.2").map { java.net.InetAddress.getByName(it) }
        }
        val job = SupervisorJob()
        peers.closeLater(Closeable { job.cancel() })
        val link = SyncConnection(
            job, both, FixedIdentity(phone.identity), SyncStore(peers.newDir()), SyncSelf({ "Pixel" }, "phone", "1.5.0"),
            phone.wanted, phone.wanted, ::testClock, quickTimes, SyncConnection.Ports(find = port, tls = 0),
        )
        link.joinTyped(pc.showing().code)
        val choose = link.state.wait { it is PairState.Choose } as PairState.Choose
        assertEquals(setOf("DESK-1", "OTHER"), choose.devices.map { it.name }.toSet())
        link.choose(choose.devices.first { it.name == "DESK-1" })
        assertEquals(PairState.Paired("DESK-1"), link.state.wait { it is PairState.Paired })
    }

    @Test
    fun stopWhileJoining() = test {
        val server = peers.server() // takes the connection and says nothing
        val phone = peers.phone()
        val qr = SyncQr("DESK-1", "pc", listOf(SyncAddress("10.0.0.1", server.localPort)), ByteArray(32), SyncPairing.newQrSecret())
        phone.link.joinScanned(qr.encode())
        phone.link.state.wait { it is PairState.Joining }
        delay(200)
        phone.link.stop()
        assertEquals(PairState.Off, phone.link.state.value)
        delay(300)
        assertEquals(PairState.Off, phone.link.state.value)
    }

    @Test
    fun aNewPhoneReplacesTheOldOne() = test {
        val (phone, pc) = peers.pair()
        val second = peers.phone(alias = "middle1")
        pc.link.showCode()
        second.link.joinScanned(pc.showing().qr)
        second.connected()
        assertEquals(LinkProblem.NotPairedAnyMore, phone.link.problem.wait { it != null })
        assertNull(phone.link.peer.value)
        assertArrayEquals(second.identity.fingerprint, pc.store.paired.value!!.fingerprint)
    }

    // One exchange by itself

    /** The two ends of one TLS connection. */
    private suspend fun kotlinx.coroutines.CoroutineScope.sockets(join: SyncIdentity, show: SyncIdentity): Pair<SyncSocket, SyncSocket> {
        val server = peers.server()
        val there = async(Dispatchers.IO) { SyncSocket.accept(show, server.accept(), "10.0.0.1", 5_000) }
        val here = SyncSocket.connect(join, LoopbackNetwork(), SyncAddress("10.0.0.1", server.localPort), show.fingerprint, 5_000, 5_000)
        return here to there.await()
    }

    private val pcSelf = SyncSelf({ "DESK-1" }, "pc", "1")

    /** Plays a joiner that sends [proof], and returns what the show side says to it. */
    private suspend fun kotlinx.coroutines.CoroutineScope.tryProof(code: ShownCode, how: String, proof: String = "00".repeat(32), kind: String = "phone"): JSONObject? {
        val (here, there) = sockets(testIdentity("phone"), testIdentity("pc"))
        val showing = launch(Dispatchers.IO) {
            try {
                SyncExchange(testIdentity("pc"), pcSelf, quickTimes, ::testClock)
                    .show(there, there.json()!!, code, { code }, 1, emptyList()) { _, _, _ -> throw IOException("nothing may be saved") }
            } catch (e: IOException) {
                // closed
            }
        }
        here.write(JSONObject().put("t", "pair.start").put("v", 1).put("name", "x").put("kind", kind).put("nonce", "ab".repeat(16)).put("how", how))
        val first = here.json()
        if (first?.optString("t") == "error") return first
        here.write(JSONObject().put("t", "pair.proof").put("proof", proof))
        return here.json().also { here.abort(); showing.join() }
    }

    @Test
    fun fiftyWrongCodesEndIt() = test {
        val code = ShownCode(testClock() + 60_000).apply { wrong = 48 }
        // Wrong QR proofs don't count.
        assertEquals("wrong_code", tryProof(code, "qr")!!.getString("code"))
        assertEquals(48, code.wrong)
        assertEquals("wrong_code", tryProof(code, "code")!!.getString("code"))
        assertFalse(code.over.isCompleted)
        assertEquals("wrong_code", tryProof(code, "code")!!.getString("code"))
        assertTrue(code.over.isCompleted)
    }

    @Test
    fun hostilePairStarts() = test {
        val code = ShownCode(testClock() + 60_000)
        assertEquals("bad", tryProof(code, "guess")!!.getString("code"))
        assertEquals("bad", tryProof(code, "qr", kind = "pc")!!.getString("code"))
        assertEquals("bad", tryProof(code, "qr", proof = "zz")!!.getString("code"))
        val late = ShownCode(testClock() - 1)
        assertEquals("expired", tryProof(late, "code")!!.getString("code"))
        assertEquals(0, late.wrong)
    }

    @Test
    fun aFalsePcCantProveTheCode() = test {
        val (here, there) = sockets(testIdentity("phone"), testIdentity("middle1"))
        val joining = async {
            runCatching {
                SyncExchange(testIdentity("phone"), SyncSelf({ "Pixel" }, "phone", "1"), quickTimes, ::testClock)
                    .join(here, "code", "K7QF2M9X", 0, emptyList()) { _, _, _ -> throw AssertionError("nothing may be saved") }
            }
        }
        there.json()
        there.write(JSONObject().put("t", "pair.nonce").put("v", 1).put("name", "DESK-1").put("kind", "pc").put("nonce", "cd".repeat(16)))
        val proof = there.json(20_000)!!.getString("proof")
        // Sending the proof back, as if it were the other one.
        there.write(JSONObject().put("t", "pair.ok").put("proof", proof).put("port", 1))
        assertEquals(LinkProblem.WrongCode, (joining.await().exceptionOrNull() as LinkFailure).problem)
    }

    @Test
    fun strangersAreLimited() = test {
        val pc = peers.pc()
        pc.link.showCode()
        val port = (SyncQr.read(pc.showing().qr) as SyncQr.Read.Ok).qr.addresses.first().port
        suspend fun connect() = runCatching {
            SyncSocket.connect(testIdentity("middle1"), pc.network, SyncAddress("10.0.0.1", port), null, 3_000, 3_000)
        }
        // Three that say nothing, and the fourth isn't let in.
        val waiting = (1..3).map { async { connect() } }.awaitAll()
        assertTrue(waiting.all { it.isSuccess })
        assertTrue(connect().isFailure)
        waiting.forEach { it.getOrThrow().abort() }
        delay(300)
        // More than 4 KiB from a stranger, or a file: closed without a word.
        connect().getOrThrow().let {
            it.write(JSONObject().put("t", "pair.start").put("name", "x".repeat(5000)))
            assertNull(runCatching { it.json() }.getOrNull())
        }
        connect().getOrThrow().let {
            it.write(1, ByteArray(100))
            assertNull(runCatching { it.json() }.getOrNull())
        }
        // Something else than pairing: only "not paired".
        connect().getOrThrow().let {
            it.write(JSONObject().put("t", "lib.get").put("id", 1))
            assertEquals("not_paired", it.json()!!.getString("why"))
        }
    }
}
