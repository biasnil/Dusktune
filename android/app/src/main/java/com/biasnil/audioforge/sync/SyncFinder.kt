package com.biasnil.audioforge.sync

import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.channels.ProducerScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.channelFlow
import kotlinx.coroutines.launch
import org.json.JSONException
import org.json.JSONObject
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetSocketAddress

/**
 * Asking who is there, and answering (docs/sync/SYNC_PROTOCOL.md, section 3).
 * Answers are hints: anyone can send one, and only TLS shows who it really is.
 */
internal object SyncFinder {
    const val PORT = 45832
    private const val MAX_PACKET = 512
    private const val MAX_ANSWERS = 16
    private const val ANSWERS_A_SECOND = 5

    class Answer(val device: FoundDevice, val pairing: Boolean)

    /** Asks at [askAt] ms, listens until [untilMs], and gives every answer as it comes; the same address may answer again. */
    fun find(network: SyncNetwork, port: Int, askAt: List<Long>, untilMs: Long): Flow<Answer> = channelFlow {
        val socket = open(network, 0)
        val asking = launch {
            var passed = 0L
            for (at in askAt) {
                delay(at - passed)
                passed = at
                blocking(socket::close) {
                    for (target in network.broadcasts()) {
                        try {
                            socket.send(DatagramPacket(ASK, ASK.size, InetSocketAddress(target, port)))
                        } catch (e: IOException) {
                            // One of the addresses may still work.
                        }
                    }
                }
            }
            delay(untilMs - passed)
            socket.close()
        }
        try {
            listen(socket, network)
        } finally {
            asking.cancel()
            socket.close()
        }
    }

    private suspend fun ProducerScope<Answer>.listen(socket: DatagramSocket, network: SyncNetwork) {
        val heard = HashSet<String>()
        while (true) {
            val packet = receive(socket) ?: return
            val from = network.sender(packet.address) ?: continue
            if (from !in heard && heard.size == MAX_ANSWERS) continue
            val answer = readAnswer(packet, from) ?: continue
            heard += from
            send(answer)
        }
    }

    private fun readAnswer(packet: DatagramPacket, from: String): Answer? {
        val json = read(packet) ?: return null
        if (json.opt("af") != "here" || json.opt("v") != 1) return null
        val port = (json.opt("port") as? Int)?.takeIf { it in 1..65535 } ?: return null
        val kind = (json.opt("kind") as? String)?.takeIf { it == "pc" || it == "phone" } ?: return null
        val key = (json.opt("key") as? String)?.takeIf { it.hexToBytes(4) != null } ?: return null
        val name = json.opt("name") as? String ?: return null
        return Answer(FoundDevice(cleanName(name), kind, SyncAddress(from, port), key), json.opt("pairing") == true)
    }

    /** Answers until cancelled; [here] makes the answer. */
    suspend fun answer(network: SyncNetwork, port: Int, clock: () -> Long, here: () -> JSONObject) {
        val socket = open(network, port)
        try {
            val sent = ArrayDeque<Long>()
            while (true) {
                val packet = receive(socket) ?: awaitCancellation()
                if (network.sender(packet.address) == null) continue
                val ask = read(packet) ?: continue
                if (ask.length() != 2 || ask.opt("af") != "find" || ask.opt("v") != 1) continue
                val now = clock()
                while (sent.isNotEmpty() && now - sent.first() >= 1000) sent.removeFirst()
                if (sent.size == ANSWERS_A_SECOND) continue
                sent += now
                val bytes = here().toString().toByteArray(Charsets.UTF_8)
                blocking(socket::close) {
                    try {
                        socket.send(DatagramPacket(bytes, bytes.size, packet.socketAddress))
                    } catch (e: IOException) {
                        // They ask three times.
                    }
                }
            }
        } finally {
            socket.close()
        }
    }

    fun here(name: String, kind: String, port: Int, fingerprint: ByteArray, pairing: Boolean): JSONObject = JSONObject()
        .put("af", "here").put("v", 1).put("kind", kind).put("name", name).put("port", port)
        .put("key", PairedDevice.keyOf(fingerprint)).put("pairing", pairing)

    private val ASK = """{"af":"find","v":1}""".toByteArray()

    private suspend fun open(network: SyncNetwork, port: Int): DatagramSocket = blocking({}) {
        val socket = DatagramSocket(null)
        try {
            socket.reuseAddress = port != 0
            socket.broadcast = true
            network.bind(socket)
            socket.bind(InetSocketAddress(port))
            socket
        } catch (e: IOException) {
            socket.close()
            throw e
        }
    }

    /** The next packet, or null when the socket was closed. */
    private suspend fun receive(socket: DatagramSocket): DatagramPacket? {
        while (true) {
            // One byte more than allowed, so that a longer packet shows.
            val packet = DatagramPacket(ByteArray(MAX_PACKET + 1), MAX_PACKET + 1)
            val got = blocking(socket::close) {
                try {
                    socket.receive(packet)
                    true
                } catch (e: IOException) {
                    false
                }
            }
            if (got && packet.length <= MAX_PACKET) return packet
            if (socket.isClosed) return null
            if (!got) delay(100) // e.g. "port unreachable" from a device that isn't listening
        }
    }

    private fun read(packet: DatagramPacket): JSONObject? = try {
        JSONObject(String(packet.data, 0, packet.length, Charsets.UTF_8))
    } catch (e: JSONException) {
        null
    }
}
