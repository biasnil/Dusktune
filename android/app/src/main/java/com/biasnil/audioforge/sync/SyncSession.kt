package com.biasnil.audioforge.sync

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject
import java.io.IOException
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.coroutines.AbstractCoroutineContextElement
import kotlin.coroutines.CoroutineContext

/** What the other parts of Sync do with what arrives; the same on every connection. */
internal class SyncHandlers {
    val messages = ConcurrentHashMap<String, suspend (SyncIncoming) -> Unit>()
    @Volatile
    var bytes: suspend (Int, ByteArray) -> Unit = { _, _ -> }
}

/** How a connection ended. */
internal enum class SyncEnd { Closed, Broken, NotPaired }

/**
 * One connection after `hello`: control or transfer. Keeps the promises of
 * [SyncLink] about order. [scope] is where requests are handled; they go on
 * when the connection ends, and find out when they answer.
 */
internal class SyncSession(
    private val socket: SyncSocket,
    val transfer: Boolean,
    /** Whose connection it is. */
    val device: PairedDevice,
    private val scope: CoroutineScope,
    private val handlers: SyncHandlers,
    private val times: SyncTimes,
    private val clock: () -> Long,
    /** Called once, before the waiting requests fail: who sees one fail finds [SyncLink.peer] up to date. */
    private val onEnd: (SyncSession) -> Unit,
) {
    private class Out(val json: JSONObject?, val n: Int = 0, val data: ByteArray? = null, val last: Boolean = false)
    private class Waiting(val onAnswer: (JSONObject) -> Unit, val answer: CompletableDeferred<JSONObject>)

    /** Bounded: whoever sends more has to wait. For files that is 1 MiB, besides what the system holds. */
    private val out = Channel<Out>(if (transfer) 4 else 64)
    private val waiting = ConcurrentHashMap<Int, Waiting>()
    private val ids = AtomicInteger()
    private val handling = AtomicInteger()
    private val ended = CompletableDeferred<Unit>()
    @Volatile private var lastSent = clock()
    /** When something of a file last went either way. */
    @Volatile private var lastFile = clock()

    val address: SyncAddress get() = socket.address
    val isOpen: Boolean get() = !ended.isCompleted

    /** For how long nothing has been copied. */
    fun idleMs(): Long = if (handling.get() > 0 || waiting.isNotEmpty()) 0 else clock() - lastFile

    /** Reads until the connection ends, and says how. Call once. */
    suspend fun run(): SyncEnd = try {
        coroutineScope {
            val writer = launch { write() }
            val pinger = launch { ping() }
            try {
                read()
            } finally {
                writer.cancel()
                pinger.cancel()
            }
        }
    } finally {
        close()
    }

    /** Ends it at once; every [ask] that waits fails. */
    fun close() {
        if (ended.complete(Unit)) onEnd(this)
        out.cancel()
        socket.abort()
        for (id in waiting.keys.toList()) waiting.remove(id)?.answer?.completeExceptionally(SyncException(SyncException.LOST))
    }

    /** Ends it with a `bye`. */
    suspend fun bye(why: String) {
        withTimeoutOrNull(times.bye) {
            try {
                send(Out(JSONObject().put("t", "bye").put("why", why), last = true))
                ended.await()
            } catch (e: SyncException) {
                // Gone already.
            }
        }
        close()
    }

    // --- Sending -----------------------------------------------------------

    suspend fun ask(type: String, fields: JSONObject, onAnswer: (JSONObject) -> Unit): JSONObject {
        val id = ids.incrementAndGet()
        val mine = Waiting(onAnswer, CompletableDeferred())
        waiting[id] = mine
        try {
            if (!isOpen) throw SyncException(SyncException.LOST)
            val got = withTimeoutOrNull(if (transfer) times.answer * 4 else times.answer) { // it may stand behind a lot of file data
                send(Out(message(type, fields).put("id", id)))
                mine.answer.await()
            } ?: throw SyncException(SyncException.LOST)
            if (got.opt("t") == "error") throw SyncException(errorCode(got))
            return got
        } finally {
            waiting.remove(id)
        }
    }

    suspend fun tell(type: String, fields: JSONObject) = send(Out(message(type, fields)))

    suspend fun sendBytes(n: Int, data: ByteArray, count: Int) {
        require(count in 0..SyncFrames.MAX_FILE_DATA)
        send(Out(null, n, data.copyOf(count)))
    }

    private fun message(type: String, fields: JSONObject): JSONObject {
        val json = JSONObject()
        for (key in fields.keys()) json.put(key, fields.get(key))
        return json.put("t", type)
    }

    private suspend fun send(item: Out) {
        try {
            out.send(item)
        } catch (e: CancellationException) {
            // The channel's end looks like a cancelled caller, which it isn't.
            currentCoroutineContext().ensureActive()
            throw SyncException(SyncException.LOST)
        } catch (e: IllegalStateException) { // ClosedSendChannelException
            throw SyncException(SyncException.LOST)
        }
    }

    private suspend fun write() {
        try {
            for (item in out) {
                if (item.data != null) {
                    socket.write(item.n, item.data)
                    lastFile = clock()
                } else {
                    // Here and not in send(): that would let two callers overtake each other.
                    encode(item.json!!)?.let { socket.write(it) }
                    if (item.json.optString("t").startsWith("file.")) lastFile = clock()
                }
                lastSent = clock()
                if (item.last) {
                    socket.finish()
                    return
                }
            }
        } catch (e: IOException) {
            socket.abort() // read() ends with it
        }
    }

    /** Null for a message that is too long to send: the one who wanted it is told, and the connection stays. */
    private fun encode(json: JSONObject): ByteArray? = try {
        SyncFrames.encode(json)
    } catch (e: IOException) {
        waiting.remove(json.optInt("id", -1))?.answer?.completeExceptionally(SyncException("bad", e))
        if (json.has("re")) SyncFrames.encode(error("bad").put("re", json.get("re"))) else null
    }

    private suspend fun ping() {
        while (true) {
            val quiet = clock() - lastSent
            if (quiet >= times.ping) {
                // A full queue is no silence. Nobody waits for the pong: that it comes is enough.
                out.trySend(Out(JSONObject().put("t", "ping").put("id", ids.incrementAndGet())))
                delay(times.ping)
            } else {
                delay(times.ping - quiet)
            }
        }
    }

    // --- Receiving ---------------------------------------------------------

    private suspend fun read(): SyncEnd {
        while (true) {
            val frame = try {
                socket.read(times.silence)
            } catch (e: IOException) {
                return SyncEnd.Broken
            } ?: return SyncEnd.Closed
            when (frame) {
                is SyncFrame.Bytes -> {
                    if (!transfer) return SyncEnd.Broken
                    lastFile = clock()
                    try {
                        handlers.bytes(frame.n, frame.data)
                    } catch (e: CancellationException) {
                        currentCoroutineContext().ensureActive()
                    } catch (e: Exception) {
                        // The one who writes the file knows; the connection is fine.
                    }
                    lastFile = clock()
                }
                is SyncFrame.Json -> {
                    if (frame.json.opt("t") == "bye") return if (frame.json.opt("why") == "not_paired") SyncEnd.NotPaired else SyncEnd.Closed
                    if (!receive(frame.json)) return SyncEnd.Broken
                }
            }
        }
    }

    /** False when the other side can't be taken seriously any more. */
    private suspend fun receive(json: JSONObject): Boolean {
        val type = json.opt("t") as? String ?: return true
        if (type.startsWith("file.")) lastFile = clock()
        if (json.has("re")) {
            val mine = waiting.remove(json.opt("re") as? Int ?: return true)
            when {
                mine != null -> {
                    try {
                        if (type != "error") mine.onAnswer(json)
                        mine.answer.complete(json)
                    } catch (e: Exception) {
                        mine.answer.completeExceptionally(e)
                    }
                    return true
                }
                // An error after the answer: a file that couldn't be read to its end (section 7.2).
                type != "error" -> return true
            }
        }
        if (!json.has("id")) {
            val handler = handlers.messages[type] ?: return true
            try {
                handler(Incoming(json, null))
            } catch (e: CancellationException) {
                currentCoroutineContext().ensureActive()
            } catch (e: Exception) {
                // Nobody waits for an answer.
            }
            return true
        }
        val id = json.opt("id") as? Int ?: return true
        val request = Incoming(json, id)
        if (type == "ping") {
            val pong = JSONObject().put("t", "pong").put("re", id).put("now", clock())
            // Never wait here: with both sides waiting to write, nobody would read.
            if (!out.trySend(Out(pong)).isSuccess) serve(request) { request.answer("pong", JSONObject().put("now", clock())) }
            return true
        }
        return serve(request, handlers.messages[type] ?: { throw SyncException("unknown") })
    }

    /** Runs a request's [handler]: at once up to where it first waits, so that requests start in their order. */
    private fun serve(request: Incoming, handler: suspend (SyncIncoming) -> Unit): Boolean {
        if (handling.incrementAndGet() > MAX_REQUESTS) {
            handling.decrementAndGet()
            return false
        }
        val job: Job = scope.launch(OnSession(this), CoroutineStart.UNDISPATCHED) {
            try {
                try {
                    handler(request)
                    request.answerIfNone("ok")
                } catch (e: CancellationException) {
                    currentCoroutineContext().ensureActive()
                    request.fail("bad")
                } catch (e: Exception) {
                    request.fail((e as? SyncException)?.code?.takeIf { it != SyncException.LOST } ?: "bad")
                }
            } catch (e: SyncException) {
                // The connection went in the meantime.
            }
        }
        job.invokeOnCompletion { handling.decrementAndGet() }
        return true
    }

    private inner class Incoming(override val json: JSONObject, private val id: Int?) : SyncIncoming {
        private val answered = AtomicBoolean()
        override val isRequest: Boolean get() = id != null

        override suspend fun answer(type: String, fields: JSONObject) {
            check(id != null && answered.compareAndSet(false, true)) { "No answer expected" }
            send(Out(message(type, fields).put("re", id)))
        }

        suspend fun answerIfNone(type: String) {
            if (!answered.get()) answer(type, JSONObject())
        }

        /** Also after an answer: `file.begin` may be followed by an error with the same `re`. */
        suspend fun fail(code: String) {
            if (!answered.getAndSet(true) || json.optString("t") == "file.get") send(Out(error(code).put("re", id)))
        }
    }

    private fun error(code: String) = JSONObject().put("t", "error").put("code", code)

    private fun errorCode(json: JSONObject): String =
        (json.opt("code") as? String)?.takeIf { it.length <= 40 && it != SyncException.LOST } ?: "bad"

    /** Lets a handler's file pieces go to the connection that asked for them, and to no later one. */
    class OnSession(val session: SyncSession) : AbstractCoroutineContextElement(OnSession) {
        companion object Key : CoroutineContext.Key<OnSession>
    }

    private companion object {
        /** Far more than either app has open at a time. */
        const val MAX_REQUESTS = 1000
    }
}
