package com.biasnil.audioforge.sync

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger

/**
 * Two [SyncLink]s joined in memory, for tests of everything above the
 * network. Keeps the real one's promises about order: see [SyncLink.on].
 */
class FakeLink private constructor(private val scope: CoroutineScope, private val me: String, private val clockOffset: Long) : SyncLink {
    override val peer = MutableStateFlow<SyncPeer?>(null)
    override val pairedName = MutableStateFlow<String?>("other")
    override val problem = MutableStateFlow<LinkProblem?>(null)
    private lateinit var other: FakeLink
    private val handlers = ConcurrentHashMap<String, suspend (SyncIncoming) -> Unit>()
    private var bytes: suspend (Int, ByteArray) -> Unit = { _, _ -> }
    private val waiting = ConcurrentHashMap<Int, Pair<(JSONObject) -> Unit, CompletableDeferred<JSONObject>>>()
    private val ids = AtomicInteger()
    private val inbox = mapOf(false to Channel<Any>(16), true to Channel<Any>(16)) // control, transfer
    /** Everything this side sent, for looking at in a test. */
    val sent: MutableList<JSONObject> = java.util.Collections.synchronizedList(ArrayList())

    override suspend fun ask(type: String, fields: JSONObject, onAnswer: (JSONObject) -> Unit): JSONObject {
        val id = ids.incrementAndGet()
        val answer = CompletableDeferred<JSONObject>()
        waiting[id] = onAnswer to answer
        send(type, JSONObject(fields.toString()).put("id", id))
        val got = withTimeoutOrNull(15_000) { answer.await() } ?: throw SyncException(SyncException.LOST)
        if (got.getString("t") == "error") throw SyncException(got.getString("code"))
        return got
    }

    override suspend fun tell(type: String, fields: JSONObject) = send(type, JSONObject(fields.toString()))

    private suspend fun send(type: String, json: JSONObject, transfer: Boolean = type.startsWith("file.")) {
        if (peer.value == null) throw SyncException(SyncException.LOST)
        json.put("t", type)
        sent += json
        other.inbox.getValue(transfer).send(JSONObject(json.toString()))
    }

    override suspend fun sendBytes(n: Int, data: ByteArray, count: Int) {
        if (peer.value == null) throw SyncException(SyncException.LOST)
        other.inbox.getValue(true).send(n to data.copyOf(count))
    }

    override fun on(type: String, handler: suspend (SyncIncoming) -> Unit) {
        handlers[type] = handler
    }

    override fun onBytes(handler: suspend (n: Int, data: ByteArray) -> Unit) {
        bytes = handler
    }

    override fun clock(): Long = System.nanoTime() / 1_000_000 + clockOffset

    private suspend fun run(transfer: Boolean) {
        for (item in inbox.getValue(transfer)) {
            if (item is Pair<*, *>) {
                bytes(item.first as Int, item.second as ByteArray)
                continue
            }
            val json = item as JSONObject
            if (json.has("re")) {
                val (before, answer) = waiting.remove(json.getInt("re")) ?: run {
                    if (json.getString("t") == "error") handlers["error"]?.invoke(Incoming(json, transfer))
                    null
                } ?: continue
                if (json.getString("t") != "error") before(json)
                answer.complete(json)
                continue
            }
            val incoming = Incoming(json, transfer)
            if (incoming.isRequest) scope.launch { incoming.handle() } else incoming.handle()
        }
    }

    private inner class Incoming(override val json: JSONObject, val transfer: Boolean) : SyncIncoming {
        override val isRequest = json.has("id")
        private var answered = false

        override suspend fun answer(type: String, fields: JSONObject) {
            check(isRequest && !answered)
            answered = true
            send(type, JSONObject(fields.toString()).put("re", json.getInt("id")), transfer)
        }

        suspend fun handle() {
            try {
                val handler = handlers[json.getString("t")] ?: if (isRequest) throw SyncException("unknown") else return
                handler(this)
                if (isRequest && !answered) answer("ok")
            } catch (e: SyncException) {
                if (isRequest && peer.value != null) send("error", JSONObject().put("code", e.code).put("re", json.getInt("id")), transfer)
            }
        }
    }

    /** Cuts the connection on both sides, or joins it again. */
    fun connect(on: Boolean) {
        for (side in listOf(this, other)) {
            if (!on) {
                side.peer.value = null
                side.inbox.values.forEach { box -> while (box.tryReceive().isSuccess) Unit }
                ArrayList(side.waiting.keys).forEach { id -> side.waiting.remove(id)?.second?.completeExceptionally(SyncException(SyncException.LOST)) }
            } else {
                side.peer.value = SyncPeer(side.other.me, side.other.me, setOf("library", "sync", "player", "both", "lists"), SYNC_EXTENSIONS, next.incrementAndGet())
            }
        }
    }

    companion object {
        private val next = AtomicInteger()

        /** A phone and a PC, connected. The PC's clock is [clockOffset] ahead. */
        fun pair(scope: CoroutineScope, clockOffset: Long = 0): Pair<FakeLink, FakeLink> {
            val phone = FakeLink(scope, "phone", 0)
            val pc = FakeLink(scope, "pc", clockOffset)
            phone.other = pc
            pc.other = phone
            phone.connect(true)
            for (side in listOf(phone, pc)) for (transfer in listOf(false, true)) scope.launch { side.run(transfer) }
            return phone to pc
        }
    }
}
