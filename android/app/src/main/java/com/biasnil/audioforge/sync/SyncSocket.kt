package com.biasnil.audioforge.sync

import android.annotation.SuppressLint
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.Socket
import java.security.Principal
import java.security.PrivateKey
import java.security.cert.CertificateException
import java.security.cert.X509Certificate
import javax.net.ssl.SSLContext
import javax.net.ssl.SSLEngine
import javax.net.ssl.SSLSocket
import javax.net.ssl.X509ExtendedKeyManager
import javax.net.ssl.X509ExtendedTrustManager
import kotlin.coroutines.EmptyCoroutineContext
import kotlin.coroutines.resumeWithException

/** Threads that wait on sockets. They sit there for as long as a connection lasts, so not the app's usual ones. */
internal val socketIo: CoroutineDispatcher = Dispatchers.IO.limitedParallelism(40)
/** Closing has its own: it is what frees the others. */
private val closing: CoroutineDispatcher = Dispatchers.IO.limitedParallelism(4)

/** Runs [block] on a socket thread. Cancelled, it returns at once, and [abort] makes the block give up. */
internal suspend fun <T> blocking(abort: () -> Unit, block: () -> T): T = suspendCancellableCoroutine { waiting ->
    waiting.invokeOnCancellation { abort() }
    socketIo.dispatch(EmptyCoroutineContext) {
        val result = runCatching(block).recoverCatching {
            // E.g. a SecurityException where the system doesn't allow the network: not a reason to crash.
            throw if (it is RuntimeException) IOException(it) else it
        }
        result.fold({ waiting.resume(it) { _, _, _ -> abort() } }, { waiting.resumeWithException(it) })
    }
}

/** The other side's certificate isn't the one that was expected. */
internal class WrongDeviceException : IOException("Another certificate")

/**
 * One TLS connection, with the other side's certificate already looked at.
 * One reader and one writer at a time.
 */
internal class SyncSocket private constructor(
    private val raw: Socket,
    private val tls: SSLSocket,
    /** Of the certificate that was really used on this connection. */
    val fingerprint: ByteArray,
    /** Where it leads. */
    val address: SyncAddress,
) {
    private val input: InputStream = BufferedInputStream(tls.inputStream, 64 * 1024)
    private val output: OutputStream = BufferedOutputStream(tls.outputStream, 16 * 1024)

    /** The next frame, or null at the end. A longer silence than [timeoutMs] ends the connection. */
    suspend fun read(timeoutMs: Long, maxJson: Int = SyncFrames.MAX_JSON): SyncFrame? {
        val got = withTimeoutOrNull(timeoutMs) {
            blocking(::abort) {
                try {
                    Got(SyncFrames.read(input, maxJson))
                } catch (e: StackOverflowError) {
                    throw IOException("Nested too deep") // Android's org.json has no limit of its own
                }
            }
        }
        return (got ?: throw IOException("Silence")).frame
    }

    private class Got(val frame: SyncFrame?)

    suspend fun write(json: JSONObject) = blocking(::abort) {
        output.write(SyncFrames.encode(json))
        output.flush()
    }

    suspend fun write(encoded: ByteArray) = blocking(::abort) {
        output.write(encoded)
        output.flush()
    }

    suspend fun write(n: Int, data: ByteArray) = blocking(::abort) {
        SyncFrames.writeBytes(output, n, data, data.size)
        output.flush()
    }

    /** Nothing more will be sent. What was sent still arrives, which closing outright doesn't promise. */
    suspend fun finish() = blocking(::abort) { raw.shutdownOutput() }

    /** Sends [last] and closes once the other side has had the time to read it. */
    suspend fun leave(last: JSONObject, withinMs: Long = 2_000) {
        try {
            withTimeoutOrNull(withinMs) {
                write(last)
                finish()
                val rest = ByteArray(4096)
                // At most 64 KiB is listened to.
                blocking(::abort) { for (i in 0 until 16) if (input.read(rest) < 0) break }
            }
        } catch (e: IOException) {
            // It's going anyway.
        } finally {
            abort()
        }
    }

    /** Closes at once, from any thread; whoever reads or writes gets an [IOException]. */
    fun abort() = abort(raw, tls)

    companion object {
        /**
         * Connects to [to]. With [expected], anyone but the owner of that
         * certificate is a [WrongDeviceException]; without, the caller has to
         * decide what [fingerprint] is worth.
         */
        suspend fun connect(me: SyncIdentity, network: SyncNetwork, to: SyncAddress, expected: ByteArray?, connectMs: Int, handshakeMs: Long): SyncSocket {
            val raw = Socket()
            try {
                blocking({ abort(raw) }) { network.connect(raw, to, connectMs) }
                return handshake(me, raw, to, server = false, expected, handshakeMs)
            } catch (e: Throwable) {
                abort(raw)
                throw e
            }
        }

        /** The other end of [connect]. Whoever it is gets in: see [fingerprint]. */
        suspend fun accept(me: SyncIdentity, raw: Socket, from: String, handshakeMs: Long): SyncSocket = try {
            handshake(me, raw, SyncAddress(from, raw.port), server = true, null, handshakeMs)
        } catch (e: Throwable) {
            SyncLog.log("$from came, but no TLS", e)
            abort(raw)
            throw e
        }

        private suspend fun handshake(me: SyncIdentity, raw: Socket, address: SyncAddress, server: Boolean, expected: ByteArray?, timeoutMs: Long): SyncSocket {
            val done = withTimeoutOrNull(timeoutMs) {
                blocking({ abort(raw) }) {
                    raw.tcpNoDelay = true // Pause shouldn't wait for company
                    // A context for this connection alone: with nothing kept, no session can be
                    // resumed, and a resumed one would not show its certificate again.
                    val context = SSLContext.getInstance("TLS").apply { init(arrayOf(OwnKey(me)), arrayOf(OneDevice(expected)), null) }
                    val tls = context.socketFactory.createSocket(raw, address.host, address.port, true) as SSLSocket
                    tls.useClientMode = !server
                    if (server) tls.needClientAuth = true
                    tls.enabledProtocols = arrayOf("TLSv1.3", "TLSv1.2")
                    try {
                        tls.startHandshake()
                    } catch (e: IOException) {
                        throw if (generateSequence<Throwable>(e) { it.cause }.take(10).any { it is WrongCertificate }) WrongDeviceException() else e
                    } catch (e: RuntimeException) {
                        throw IOException(e) // the Keystore, now and then
                    }
                    // The check that counts, on the finished connection.
                    val seen = SyncPairing.fingerprint(tls.session.peerCertificates.first().encoded)
                    if (expected != null && !SyncPairing.same(seen, expected)) throw WrongDeviceException()
                    SyncSocket(raw, tls, seen, address)
                }
            }
            return done ?: throw IOException("No TLS answer")
        }

        private fun abort(raw: Socket, tls: SSLSocket? = null) = closing.dispatch(EmptyCoroutineContext) {
            // First the connection below: closing TLS politely waits for whoever is writing.
            runCatching { raw.shutdownInput() }
            runCatching { raw.shutdownOutput() }
            runCatching { tls?.close() }
            runCatching { raw.close() }
        }
    }
}

private class WrongCertificate : CertificateException("Another certificate")

/** Always this device's one key, whatever the other side would like. */
private class OwnKey(private val me: SyncIdentity) : X509ExtendedKeyManager() {
    private fun alias(types: Array<out String>?) = if (types == null || types.any { it.startsWith("EC") }) ALIAS else null
    override fun chooseClientAlias(keyType: Array<out String>?, issuers: Array<out Principal>?, socket: Socket?): String = ALIAS
    override fun chooseEngineClientAlias(keyType: Array<out String>?, issuers: Array<out Principal>?, engine: SSLEngine?): String = ALIAS
    override fun chooseServerAlias(keyType: String, issuers: Array<out Principal>?, socket: Socket?): String? = alias(arrayOf(keyType))
    override fun chooseEngineServerAlias(keyType: String, issuers: Array<out Principal>?, engine: SSLEngine?): String? = alias(arrayOf(keyType))
    override fun getClientAliases(keyType: String, issuers: Array<out Principal>?): Array<String> = arrayOf(ALIAS)
    override fun getServerAliases(keyType: String, issuers: Array<out Principal>?): Array<String> = arrayOf(ALIAS)
    override fun getCertificateChain(alias: String?): Array<X509Certificate> = arrayOf(me.certificate)
    override fun getPrivateKey(alias: String?): PrivateKey = me.key

    private companion object {
        const val ALIAS = "audioforge"
    }
}

/**
 * Certificates here are self-made and known by their fingerprint, so names,
 * dates and issuers mean nothing. Before pairing ([expected] is null) any
 * proper one will do, and the code proves the rest (section 4.3).
 */
@SuppressLint("CustomX509TrustManager")
private class OneDevice(private val expected: ByteArray?) : X509ExtendedTrustManager() {
    private fun check(chain: Array<out X509Certificate>?) {
        val certificate = chain?.firstOrNull() ?: throw CertificateException("No certificate")
        if (certificate.publicKey.algorithm != "EC") throw CertificateException("Not an AudioForge certificate")
        if (expected != null && !SyncPairing.same(SyncPairing.fingerprint(certificate.encoded), expected)) throw WrongCertificate()
    }

    override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?) = check(chain)
    override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?) = check(chain)
    override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?, socket: Socket?) = check(chain)
    override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?, socket: Socket?) = check(chain)
    override fun checkClientTrusted(chain: Array<out X509Certificate>?, authType: String?, engine: SSLEngine?) = check(chain)
    override fun checkServerTrusted(chain: Array<out X509Certificate>?, authType: String?, engine: SSLEngine?) = check(chain)
    override fun getAcceptedIssuers(): Array<X509Certificate> = emptyArray()
}
