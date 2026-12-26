package com.biasnil.audioforge.sync

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException

/** What this device says about itself. */
class SyncSelf(
    val name: () -> String,
    /** "phone". Only tests have a "pc": the side that listens. */
    val kind: String,
    /** The app's version. */
    val app: String,
    val can: Set<String> = setOf("library", "sync", "player", "both", "lists"),
    val exts: Set<String> = SYNC_EXTENSIONS,
)

/** How long things may take, in ms: the protocol's own numbers. Only tests have others. */
class SyncTimes(
    val answer: Long = 15_000,
    val ping: Long = 10_000,
    /** Without a word from the other side for this long, it's gone. */
    val silence: Long = 25_000,
    /** Between tries to connect; after the last one it stays at that. */
    val retries: List<Long> = listOf(1_000, 2_000, 5_000, 10_000, 30_000),
    val connect: Int = 5_000,
    /** The last known address, which may be long out of date. */
    val connectAgain: Int = 3_000,
    /** For a TLS handshake or a message, before the other side is known. */
    val stranger: Long = 10_000,
    /** For a whole pairing. */
    val pairing: Long = 30_000,
    val codeLife: Long = SyncPairing.CODE_LIFE_MS,
    val askAt: List<Long> = listOf(0, 1_000, 3_000),
    val listen: Long = 4_500,
    /** After the first answer, to see whether there are more. */
    val moreAnswers: Long = 1_200,
    val idleTransfer: Long = 60_000,
    val bye: Long = 1_000,
    /** Until a network that is just coming up counts as none. */
    val network: Long = 1_500,
)

/** Pairing or connecting didn't work, for a reason the user should read. */
internal class LinkFailure(val problem: LinkProblem) : IOException(problem.name)

/** What the user types, or the camera reads. */
internal class CodeSecrets(val code: String = SyncPairing.newCode(), val qr: String = SyncPairing.newQrSecret()) {
    fun of(how: Any?): String = if (how == "qr") qr else code
}

/** The code on screen, and how it ends. [before] is the one it replaced. */
internal class ShownCode(val endsAt: Long, val before: CodeSecrets? = null) {
    val secrets = CodeSecrets()
    /** Proofs are checked one at a time. */
    val lock = Mutex()
    @Volatile var used = false
    var wrong = 0
    /** The paired device's name, or null when the code has to be replaced early. */
    val over = CompletableDeferred<String?>()
}

/** The messages of a pairing connection (docs/sync/SYNC_PROTOCOL.md, 4.3), from both ends. */
internal class SyncExchange(private val me: SyncIdentity, private val self: SyncSelf, private val times: SyncTimes, private val clock: () -> Long) {
    /** Saves the new pairing; throws if it couldn't. Not cancelled half-way. */
    fun interface Remember {
        fun paired(device: PairedDevice, name: String, at: List<SyncAddress>)
    }

    /** The join side. Returns the other device's name once it's remembered; throws [LinkFailure]. Closes [socket]. */
    suspend fun join(socket: SyncSocket, how: String, secret: String, port: Int, addresses: List<String>, remember: Remember): String {
        try {
            // Its own deadline: someone in the middle could go on guessing for as long as this waits.
            return withTimeoutOrNull(times.pairing) {
                val nonce = SyncPairing.newNonce()
                val start = JSONObject().put("t", "pair.start").put("v", 1).put("name", self.name()).put("kind", self.kind)
                    .put("nonce", nonce.toHex()).put("how", how)
                if (port > 0) start.put("port", port).put("addresses", JSONArray(addresses))
                socket.write(start)

                val theirs = read(socket, "pair.nonce", times.stranger)
                if (theirs.opt("v") != 1) throw LinkFailure(LinkProblem.UpdateHere)
                val nonceShow = theirs.optString("nonce").hexToBytes(16) ?: throw LinkFailure(LinkProblem.Lost)
                val kind = kindOf(theirs) ?: throw LinkFailure(LinkProblem.Lost)
                val name = cleanName(theirs.optString("name"))
                val proofs = withContext(proving) { SyncPairing.proofs(secret, socket.fingerprint, me.fingerprint, nonceShow, nonce) }
                socket.write(JSONObject().put("t", "pair.proof").put("proof", proofs.join.toHex()))

                // The other side has as much to compute, on whatever it runs on.
                val ok = read(socket, "pair.ok", times.pairing)
                val proof = ok.optString("proof").hexToBytes(32)
                if (proof == null || !SyncPairing.same(proof, proofs.show)) throw LinkFailure(LinkProblem.WrongCode)
                blocking({}) { remember.paired(PairedDevice(socket.fingerprint, kind, me.fingerprint), name, addressesIn(ok, socket)) }
                // Paired from here on, whatever becomes of the goodbye.
                socket.leave(JSONObject().put("t", "pair.done"))
                name
            } ?: throw LinkFailure(LinkProblem.Lost)
        } catch (e: LinkFailure) {
            throw e
        } catch (e: IOException) {
            throw LinkFailure(LinkProblem.Lost)
        } finally {
            socket.abort()
        }
    }

    /** The show side, after [start] was read. [current] is the code on screen when it's asked, [port] this device's listener. */
    suspend fun show(socket: SyncSocket, start: JSONObject, code: ShownCode, current: () -> ShownCode?, port: Int, addresses: List<String>, remember: Remember) {
        val nonceJoin = start.optString("nonce").hexToBytes(16)
        val how = start.opt("how")
        val kind = kindOf(start)
        if (start.opt("v") !is Int || nonceJoin == null || kind == null || how != "qr" && how != "code") return socket.leave(error("bad"))
        val name = cleanName(start.optString("name"))
        val nonce = SyncPairing.newNonce()
        socket.write(JSONObject().put("t", "pair.nonce").put("v", 1).put("name", self.name()).put("kind", self.kind).put("nonce", nonce.toHex()))

        val (proof, proofs) = coroutineScope {
            val proofs = async(proving) {
                SyncPairing.proofs(code.secrets.of(how), me.fingerprint, socket.fingerprint, nonce, nonceJoin)
            }
            val message = json(socket, times.stranger)
            (if (message.opt("t") == "pair.proof") message.optString("proof").hexToBytes(32) else null) to proofs.await()
        }
        if (proof == null) return socket.leave(error("bad"))

        // Read off the screen just before the code changed: that is an old code, not a wrong one.
        val old = code.before
        if (old != null && !SyncPairing.same(proof, proofs.join)) {
            val before = withContext(proving) {
                SyncPairing.proofs(old.of(how), me.fingerprint, socket.fingerprint, nonce, nonceJoin)
            }
            if (SyncPairing.same(proof, before.join)) return socket.leave(error("expired"))
        }

        val refused = code.lock.withLock {
            if (code.used || current() !== code || clock() >= code.endsAt) return@withLock "expired"
            if (!SyncPairing.same(proof, proofs.join)) {
                if (how == "code" && ++code.wrong >= SyncPairing.MAX_WRONG) code.over.complete(null)
                return@withLock "wrong_code"
            }
            code.used = true
            try {
                blocking({}) { remember.paired(PairedDevice(socket.fingerprint, kind, me.fingerprint), name, addressesIn(start, socket)) }
                null
            } catch (e: IOException) {
                code.over.complete(null)
                "bad"
            }
        }
        if (refused != null) return socket.leave(error(refused))
        try {
            socket.write(JSONObject().put("t", "pair.ok").put("proof", proofs.show.toHex()).put("port", port).put("addresses", JSONArray(addresses)))
            socket.read(times.stranger, SyncFrames.MAX_STRANGER) // pair.done, or the end
        } catch (e: IOException) {
            // It is paired all the same.
        } finally {
            code.over.complete(name)
            socket.abort()
        }
    }

    /** The two apps are a phone and a PC; two of a kind have nothing to connect with. */
    private fun kindOf(json: JSONObject): String? = (json.opt("kind") as? String)?.takeIf { (it == "pc" || it == "phone") && it != self.kind }

    /** Where to find the other device's own listener: where it is now first, then what it says, if that is at home. */
    private fun addressesIn(json: JSONObject, socket: SyncSocket): List<SyncAddress> {
        val port = (json.opt("port") as? Int)?.takeIf { it in 1..65535 } ?: DEFAULT_PORT
        val named = json.optJSONArray("addresses")
        val hosts = (0 until minOf(named?.length() ?: 0, 4)).map { named!!.optString(it) }.filter(::isPrivateAddress)
        return (listOf(socket.address.host) + hosts).distinct().map { SyncAddress(it, port) }
    }

    private suspend fun json(socket: SyncSocket, timeoutMs: Long): JSONObject =
        (socket.read(timeoutMs, SyncFrames.MAX_STRANGER) as? SyncFrame.Json ?: throw IOException("Closed")).json

    private suspend fun read(socket: SyncSocket, type: String, timeoutMs: Long): JSONObject {
        val json = json(socket, timeoutMs)
        when (json.opt("t")) {
            type -> return json
            // "bye": there is no code on screen any more.
            "bye" -> throw LinkFailure(LinkProblem.Expired)
            "error" -> throw LinkFailure(
                when (json.opt("code")) {
                    "wrong_code" -> LinkProblem.WrongCode
                    "expired" -> LinkProblem.Expired
                    "unknown" -> LinkProblem.UpdateThere
                    else -> LinkProblem.Lost
                }
            )
            else -> throw LinkFailure(LinkProblem.Lost)
        }
    }

    companion object {
        const val DEFAULT_PORT = 45833

        /** 600,000 rounds each: strangers shouldn't be able to keep every core busy. */
        private val proving: CoroutineDispatcher = Dispatchers.Default.limitedParallelism(2)

        fun error(code: String): JSONObject = JSONObject().put("t", "error").put("code", code)
    }
}
