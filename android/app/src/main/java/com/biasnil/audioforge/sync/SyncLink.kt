package com.biasnil.audioforge.sync

import kotlinx.coroutines.flow.StateFlow
import org.json.JSONObject
import java.io.IOException

/** An error answer from the other device, or one for it: [code] is one of the protocol's (section 5.3), or [LOST]. */
class SyncException(val code: String, cause: Throwable? = null) : IOException(code, cause) {
    companion object {
        /** The connection went, or there was no answer in time. Never sent. */
        const val LOST = "lost"
    }
}

/** The other device, while it's connected and has said hello. */
data class SyncPeer(
    val name: String,
    /** "pc" or "phone". */
    val kind: String,
    val can: Set<String>,
    /** File endings it can list and play. */
    val exts: Set<String>,
    /** Goes up with every new connection, so that a reconnect is seen as a change. */
    val connection: Int,
) {
    val isPc: Boolean get() = kind == "pc"
}

/** A message from the other device, for a handler set with [SyncLink.on]. */
interface SyncIncoming {
    val json: JSONObject
    /** Whether an answer is expected (it has an id). */
    val isRequest: Boolean
    /** Answers it: `t` = [type]. At most once; a request nobody answered is answered with "ok" when its handler returns. */
    suspend fun answer(type: String, fields: JSONObject = JSONObject())
}

/**
 * The connection to the paired device, as the rest of Sync sees it. It
 * reconnects by itself; [peer] says whether there's one now. Hello, ping,
 * bye and pairing stay inside it.
 *
 * `file.*` messages and file bytes go over the transfer connection, all
 * others over control; that is decided here, from the message's name.
 */
interface SyncLink {
    /** Null while there's no connection. */
    val peer: StateFlow<SyncPeer?>
    /** Null while no device is paired. Its name, for "Not connected to ...". */
    val pairedName: StateFlow<String?>
    val problem: StateFlow<LinkProblem?>

    /**
     * Sends a request and waits for the answer (15 s at most). Throws
     * [SyncException] with the other side's error code, or [SyncException.LOST].
     * [onAnswer] sees the answer before anything that came after it is read:
     * the place to get ready for the bytes that follow a `file.begin`.
     */
    suspend fun ask(type: String, fields: JSONObject = JSONObject(), onAnswer: (JSONObject) -> Unit = {}): JSONObject

    /** Sends a message without an answer. Throws [SyncException.LOST] without a connection. */
    suspend fun tell(type: String, fields: JSONObject = JSONObject())

    /** Sends a piece of file [n]. Waits while the connection is busy, so a file is never read into memory whole. */
    suspend fun sendBytes(n: Int, data: ByteArray, count: Int)

    /**
     * Handles messages of [type] from now on, on every connection. Requests
     * each run in a coroutine of their own, started in the order they came.
     * Messages without an id run one after the other before the next frame is
     * read: they must be quick and never [ask]. A [SyncException] is sent as
     * the error answer, any other exception as "bad".
     *
     * That also goes for a request that has its answer already: a file that can't
     * be read to its end is reported after `file.begin`. On the asking side such
     * a late error (its `re` has nobody waiting any more) goes to the handler of
     * "error", in order with the file pieces.
     */
    fun on(type: String, handler: suspend (SyncIncoming) -> Unit)

    /** File pieces, in order, before the next frame is read: a slow writer slows the sender down. */
    fun onBytes(handler: suspend (n: Int, data: ByteArray) -> Unit)

    /** Milliseconds of a clock that never jumps; what `now`, `at` and `startAt` are in. */
    fun clock(): Long
}

/** Which song over there is which song here. */
interface SongPairs {
    /** Goes up when the pairs change. */
    val revision: StateFlow<Int>
    /** The other device's entry for my entry [e], or null if it doesn't have that song. */
    fun theirs(e: String): String?
    fun mine(e: String): String?
}
