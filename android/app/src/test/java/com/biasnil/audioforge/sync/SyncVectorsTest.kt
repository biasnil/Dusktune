package com.biasnil.audioforge.sync

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.IOException
import kotlin.random.Random

/** The parts that have to be exactly like the PC app's, with the values both apps share (docs/sync). */
class SyncVectorsTest {
    private val vectors = JSONObject(File("../docs/sync/sync_vectors.json").readText())

    private fun JSONArray.objects() = (0 until length()).map(::getJSONObject)
    private fun JSONArray.strings() = (0 until length()).map(::getString)
    private fun hex(text: String) = text.hexToBytes(text.length / 2)!!
    private fun song(o: JSONObject) = SyncSong(o.optString("e", "?"), o.getString("title"), o.getString("artist"), durMs = o.getLong("durMs"), size = o.getLong("size"), hidden = o.optBoolean("hidden"))

    @Test
    fun codes() = vectors.getJSONArray("codes").objects().forEach {
        assertEquals(it.getString("typed"), if (it.isNull("code")) null else it.getString("code"), SyncPairing.cleanCode(it.getString("typed")))
    }

    @Test
    fun pairingProofs() = vectors.getJSONObject("pairing").getJSONArray("cases").objects().forEach {
        val proofs = SyncPairing.proofs(it.getString("secret"), hex(it.getString("certShow")), hex(it.getString("certJoin")), hex(it.getString("nonceShow")), hex(it.getString("nonceJoin")))
        assertEquals(it.getString("proofJoin"), proofs.join.toHex())
        assertEquals(it.getString("proofShow"), proofs.show.toHex())
    }

    @Test
    fun frames() = vectors.getJSONArray("frames").objects().forEach {
        val bytes = hex(it.getString("hex"))
        when (val frame = SyncFrames.read(ByteArrayInputStream(bytes))) {
            is SyncFrame.Json -> assertEquals(JSONObject(it.getString("payloadUtf8")).toString(), frame.json.toString())
            is SyncFrame.Bytes -> {
                val out = ByteArrayOutputStream()
                SyncFrames.writeBytes(out, frame.n, frame.data, frame.data.size)
                assertArrayEquals(bytes, out.toByteArray())
            }
            null -> fail("no frame")
        }
    }

    @Test
    fun badFramesAreRefused() {
        assertNull(SyncFrames.read(ByteArrayInputStream(ByteArray(0))))
        for (bad in listOf("7fffffff01", "0000000101", "00000003ff0000", "00000003015b5d", "ffffffff01", "0000000302ab00")) {
            try {
                SyncFrames.read(ByteArrayInputStream(hex(bad)))
                fail(bad)
            } catch (e: IOException) {
                // as it should
            }
        }
        // A stranger may not send much, and no files.
        val long = SyncFrames.encode(JSONObject().put("x", "y".repeat(5000)))
        assertTrue(runCatching { SyncFrames.read(ByteArrayInputStream(long), SyncFrames.MAX_STRANGER) }.isFailure)
        assertTrue(runCatching { SyncFrames.read(ByteArrayInputStream(hex("000000080200000007aabbcc")), SyncFrames.MAX_STRANGER) }.isFailure)
    }

    @Test
    fun names() = vectors.getJSONArray("norm").objects().forEach { assertEquals(it.getString("norm"), SongMatch.norm(it.getString("text"))) }

    @Test
    fun titles() = vectors.getJSONArray("titles").objects().forEach {
        assertEquals(
            SongMatch.TitleParts(it.getString("name"), it.getJSONArray("versions").strings().toSet(), it.getJSONArray("words").strings().toSet()),
            SongMatch.titleParts(it.getString("title")),
        )
    }

    @Test
    fun artists() = vectors.getJSONArray("artists").objects().forEach {
        assertEquals(it.getString("artist"), it.getJSONArray("names").strings().toSet(), SongMatch.artistNames(it.getString("artist")))
    }

    @Test
    fun songs() = vectors.getJSONArray("songs").objects().forEach {
        val a = song(it.getJSONObject("a"))
        val b = song(it.getJSONObject("b"))
        assertEquals("$a / $b", it.getString("result"), SongMatch.compare(a, b).name.lowercase())
        assertEquals("$b / $a", it.getString("result"), SongMatch.compare(b, a).name.lowercase())
    }

    @Test
    fun partners() {
        val v = vectors.getJSONObject("partners")
        val result = SongMatch.partners(v.getJSONArray("pc").objects().map(::song), v.getJSONArray("phone").objects().map(::song))
        val expected = v.getJSONArray("pairs").let { p -> (0 until p.length()).map { p.getJSONArray(it).strings() } }
        assertEquals(expected, result.pairs.map { listOf(it.pc.e, it.phone.e, it.match.name.lowercase()) })
        assertEquals(listOf("p4"), result.pcOnly.map { it.e }) // p1 is a second copy of p2
        assertEquals(listOf("q3"), result.phoneOnly.map { it.e })
        assertEquals("q1", result.phoneOf["p1"])
        assertEquals(listOf("p3"), result.pcToCheck.map { it.e })
    }

    @Test
    fun hiddenSongsAreNeverPlayed() = vectors.getJSONArray("standIns").objects().forEach { v ->
        val pc = v.getJSONArray("pc").objects().map(::song)
        val phone = v.getJSONArray("phone").objects().map(::song)
        val shown = (pc + phone).filterNot { it.hidden }.mapTo(HashSet()) { it.e }
        fun JSONObject.map() = keys().asSequence().associateWith(::getString)
        val result = SongMatch.partners(pc, phone)
        assertEquals(v.getJSONObject("phoneOf").map(), result.phoneOf.filter { it.key in shown && it.value in shown })
        assertEquals(v.getJSONObject("pcOf").map(), result.pcOf.filter { it.key in shown && it.value in shown })
        assertEquals(emptyList<String>(), result.phoneOnly.map { it.e } - "q3")
    }

    @Test
    fun aSecondCopyIsNotToCheck() {
        val songs = vectors.getJSONArray("standIns").getJSONObject(2)
        val result = SongMatch.partners(songs.getJSONArray("pc").objects().map(::song), songs.getJSONArray("phone").objects().map(::song))
        assertEquals("q1", result.phoneOf["p2"])
        assertEquals(emptyList<String>(), result.pcToCheck.map { it.e })
        assertEquals(listOf("q2"), result.phoneToCheck.map { it.e })
        val turned = SongMatch.partners(songs.getJSONArray("phone").objects().map(::song), songs.getJSONArray("pc").objects().map(::song))
        assertEquals(emptyList<String>(), turned.phoneToCheck.map { it.e })
        assertEquals(listOf("q2"), turned.pcToCheck.map { it.e })
    }

    @Test
    fun knownCopiesAlwaysMatch() {
        val pc = listOf(SyncSong("p", "Track 01.old name", durMs = 100_000))
        val phone = listOf(SyncSong("q", "Hello", "Adele", durMs = 200_000))
        assertEquals(1, SongMatch.partners(pc, phone).pcOnly.size)
        assertEquals("q", SongMatch.partners(pc, phone, known = setOf("p" to "q")).phoneOf["p"])
    }

    @Test
    fun aLargeLibraryIsQuick() {
        val random = Random(1)
        fun library(prefix: String) = List(20_000) { SyncSong("$prefix$it", "Song ${random.nextInt(15_000)} (feat. Someone)", "Artist ${random.nextInt(50)}", durMs = 200_000L + random.nextInt(4000)) }
        val started = System.nanoTime()
        SongMatch.partners(library("p"), library("q"))
        assertTrue("${(System.nanoTime() - started) / 1_000_000} ms", System.nanoTime() - started < 10_000_000_000)
    }

    @Test
    fun qrRoundTrip() {
        val qr = SyncQr("Café’s PC & co", "pc", listOf(SyncAddress("192.168.1.20", 45833), SyncAddress("10.0.0.4", 45900)), ByteArray(32) { it.toByte() }, SyncPairing.newQrSecret())
        val read = (SyncQr.read(qr.encode()) as SyncQr.Read.Ok).qr
        assertEquals(qr.name, read.name)
        assertEquals(qr.addresses, read.addresses)
        assertArrayEquals(qr.fingerprint, read.fingerprint)
        assertEquals(qr.secret, read.secret)
        assertTrue(SyncQr.read("https://example.com") is SyncQr.Read.Other)
        assertTrue(SyncQr.read(qr.encode().replace("AFSYNC:1", "AFSYNC:2")) is SyncQr.Read.Newer)
        // Never an address outside the home network.
        assertTrue(SyncQr.read(qr.encode().replace("192.168.1.20:45833,10.0.0.4:45900", "8.8.8.8:80")) is SyncQr.Read.Other)
    }

    @Test
    fun privateAddresses() {
        for (ok in listOf("10.0.2.2", "192.168.1.5", "172.16.0.1", "172.31.9.9", "169.254.1.1", "::ffff:192.168.1.5")) assertTrue(ok, isPrivateAddress(ok))
        for (bad in listOf("8.8.8.8", "172.32.0.1", "172.15.0.1", "192.169.1.1", "127.0.0.1", "example.com", "1", "10.0.0", "10.0.0.256", "::1", "")) assertFalse(bad, isPrivateAddress(bad))
    }

    @Test
    fun fileNamesAreMadeSafe() {
        assertEquals("....etcpasswd".trim('.'), safeSongName("../../etc/passwd"))
        assertEquals("AC DC - TNT".replace(" DC", "DC"), safeSongName("AC/DC - T:N*T?"))
        assertEquals("CON_", safeSongName("CON"))
        for (name in listOf("COM1", "com¹", "LPT².live", "Lpt³")) assertEquals("${name}_", safeSongName(name))
        assertEquals("COM⁴", safeSongName("COM⁴"))
        assertEquals("Song", safeSongName(" ..\u0000/ "))
        assertTrue(safeSongName("歌".repeat(300)).toByteArray().size <= 200)
        assertFalse(safeSongName("😀".repeat(100)).last().isHighSurrogate())
        assertEquals("Mr. Brightside", safeSongName("Mr. Brightside."))
    }
}
