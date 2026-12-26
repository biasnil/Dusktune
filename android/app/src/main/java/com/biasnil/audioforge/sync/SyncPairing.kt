package com.biasnil.audioforge.sync

import java.net.URLDecoder
import java.net.URLEncoder
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.Base64
import javax.crypto.Mac
import javax.crypto.SecretKeyFactory
import javax.crypto.spec.PBEKeySpec
import javax.crypto.spec.SecretKeySpec

/** The secrets, codes and proofs of pairing (docs/sync/SYNC_PROTOCOL.md, section 4). No Android. */
object SyncPairing {
    /** A code ends this long after it was made, by the clock of the device that shows it. */
    const val CODE_LIFE_MS = 60_000L
    /** Wrong typed codes before it is replaced. */
    const val MAX_WRONG = 50
    private const val ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ" // no I, L, O, U
    private const val CODE_LENGTH = 8
    private const val ROUNDS = 600_000

    private val random = SecureRandom()

    fun newCode(): String = String(CharArray(CODE_LENGTH) { ALPHABET[random.nextInt(ALPHABET.length)] })

    /** "K7QF2M9X" -> "K7QF-2M9X", as it's shown. */
    fun showCode(code: String): String = code.take(4) + "-" + code.drop(4)

    /** What the user typed -> the code, or null if it can't be one. */
    fun cleanCode(typed: String): String? = buildString {
        for (c in typed) {
            if (c == ' ' || c == '-') continue
            val upper = if (c in 'a'..'z') c - 32 else c
            append(when (upper) { 'O' -> '0'; 'I', 'L' -> '1'; else -> upper })
        }
    }.takeIf { it.length == CODE_LENGTH && it.all(ALPHABET::contains) }

    fun newQrSecret(): String = base64(newNonce())

    fun newNonce(): ByteArray = ByteArray(16).also(random::nextBytes)

    /** SHA-256 over the whole DER certificate: how the other device is known. */
    fun fingerprint(certificateDer: ByteArray): ByteArray = MessageDigest.getInstance("SHA-256").digest(certificateDer)

    class Proofs(val join: ByteArray, val show: ByteArray)

    /**
     * What each side has to send to show that it knows [secret] on this very
     * connection. Takes up to a second: not for the main thread.
     */
    fun proofs(secret: String, certShow: ByteArray, certJoin: ByteArray, nonceShow: ByteArray, nonceJoin: ByteArray): Proofs {
        val transcript = MessageDigest.getInstance("SHA-256").digest(
            "audioforge-pair-v1".toByteArray(Charsets.US_ASCII) + certShow + certJoin + nonceShow + nonceJoin
        )
        val key = SecretKeyFactory.getInstance("PBKDF2WithHmacSHA256")
            .generateSecret(PBEKeySpec(secret.toCharArray(), nonceShow + nonceJoin, ROUNDS, 256)).encoded
        fun proof(label: String) = hmac(key, label.toByteArray(Charsets.US_ASCII) + transcript)
        return Proofs(join = proof("join"), show = proof("show"))
    }

    fun hmac(key: ByteArray, data: ByteArray): ByteArray =
        Mac.getInstance("HmacSHA256").apply { init(SecretKeySpec(key, "HmacSHA256")) }.doFinal(data)

    /** The same time whatever differs. */
    fun same(a: ByteArray, b: ByteArray): Boolean = MessageDigest.isEqual(a, b)

    internal fun base64(bytes: ByteArray): String = Base64.getUrlEncoder().withoutPadding().encodeToString(bytes)
}

fun ByteArray.toHex(): String = joinToString("") { "%02x".format(it) }

/** Null unless it's exactly [bytes] bytes of lower-case hex. */
fun String.hexToBytes(bytes: Int): ByteArray? {
    if (length != bytes * 2 || !all { it in '0'..'9' || it in 'a'..'f' }) return null
    return ByteArray(bytes) { substring(it * 2, it * 2 + 2).toInt(16).toByte() }
}

/** An address to connect to. */
data class SyncAddress(val host: String, val port: Int)

/** What a QR code says: `AFSYNC:1?n=..&k=..&a=..&f=..&s=..`. */
data class SyncQr(val name: String, val kind: String, val addresses: List<SyncAddress>, val fingerprint: ByteArray, val secret: String) {

    fun encode(): String {
        fun enc(value: String) = URLEncoder.encode(value, "UTF-8").replace("+", "%20")
        return PREFIX + "1?n=" + enc(name) + "&k=" + enc(kind) +
            "&a=" + addresses.joinToString(",") { it.host + ":" + it.port } +
            "&f=" + SyncPairing.base64(fingerprint) + "&s=" + secret
    }

    sealed interface Read {
        class Ok(val qr: SyncQr) : Read
        /** Not an AudioForge code. */
        data object Other : Read
        /** From a newer AudioForge than this one. */
        data object Newer : Read
    }

    companion object {
        private const val PREFIX = "AFSYNC:"

        fun read(text: String): Read {
            if (!text.startsWith(PREFIX) || text.length > 1000) return Read.Other
            val version = text.removePrefix(PREFIX).substringBefore('?').toIntOrNull() ?: return Read.Other
            if (version > 1) return Read.Newer
            val values = try {
                text.substringAfter('?', "").split('&').associate { it.substringBefore('=') to URLDecoder.decode(it.substringAfter('=', ""), "UTF-8") }
            } catch (e: IllegalArgumentException) {
                return Read.Other
            }
            val addresses = values["a"].orEmpty().split(',').mapNotNull { part ->
                val port = part.substringAfterLast(':', "").toIntOrNull()?.takeIf { it in 1..65535 } ?: return@mapNotNull null
                SyncAddress(part.substringBeforeLast(':'), port).takeIf { isPrivateAddress(it.host) }
            }.take(4)
            val print = try {
                Base64.getUrlDecoder().decode(values["f"].orEmpty())
            } catch (e: IllegalArgumentException) {
                return Read.Other
            }
            val secret = values["s"].orEmpty()
            if (addresses.isEmpty() || print.size != 32 || secret.length != 22) return Read.Other
            return Read.Ok(SyncQr(cleanName(values["n"].orEmpty()), if (values["k"] == "pc") "pc" else "phone", addresses, print, secret))
        }
    }
}

/** A device's name as it may be shown: no control characters, at most 40 long. */
fun cleanName(name: String): String = name.filterNot { it.isISOControl() || it.category == CharCategory.FORMAT }.trim().take(40).ifEmpty { "AudioForge" }

/** An IPv4 address of a home network, written out; Sync talks to nothing else. "::ffff:" in front is fine. */
fun isPrivateAddress(host: String): Boolean {
    val parts = host.removePrefix("::ffff:").split('.')
    if (parts.size != 4 || parts.any { it.isEmpty() || it.length > 3 || !it.all { c -> c in '0'..'9' } || it.toInt() > 255 }) return false
    val (a, b) = parts.map(String::toInt)
    return a == 10 || a == 172 && b in 16..31 || a == 192 && b == 168 || a == 169 && b == 254
}
