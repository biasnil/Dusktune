package com.biasnil.audioforge.sync

import android.content.Context
import android.os.Build
import android.os.SystemClock
import android.provider.Settings
import com.biasnil.audioforge.BuildConfig
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineExceptionHandler
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.filter
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.firstOrNull
import kotlinx.coroutines.flow.mapNotNull
import kotlinx.coroutines.flow.onEach
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.security.UnrecoverableKeyException
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.atomic.AtomicInteger

/**
 * The connection to the paired PC, and pairing (docs/sync/SYNC_PROTOCOL.md,
 * sections 3, 4 and 5). The phone connects and the PC listens; the phone
 * listens only while it shows a code.
 *
 * It connects while a device is paired and [wanted] is true: the app is on
 * screen, music plays, or a sync runs. [persistent] says whether to go on
 * trying every 30 seconds when that doesn't work at first (on screen, or a
 * sync isn't finished); otherwise it waits for another network or the user.
 *
 * All functions return at once and may be called on the main thread, except
 * [entryId]. Nothing below this line needs Android but [create], so that the
 * tests run two of these against each other.
 */
class SyncConnection(
    parent: Job?,
    private val network: SyncNetwork,
    private val identities: SyncIdentitySource,
    private val store: SyncStore,
    private val self: SyncSelf,
    private val wanted: StateFlow<Boolean>,
    private val persistent: StateFlow<Boolean> = wanted,
    private val now: () -> Long,
    private val times: SyncTimes = SyncTimes(),
    private val ports: Ports = Ports(),
) : SyncLink, PairingControl {
    /** [find] is asked, [answer] is listened on for the same, [tls] is the listener's first choice. */
    class Ports(val find: Int = SyncFinder.PORT, val answer: Int = SyncFinder.PORT, val tls: Int = SyncExchange.DEFAULT_PORT)

    // A bug in here must not close the app while music plays.
    private val scope = CoroutineScope(SupervisorJob(parent) + Dispatchers.IO + CoroutineExceptionHandler { _, e -> SyncLog.log("Bug in the connection", e) })
    /** The paired device, the same for as long as it is paired: its certificate's fingerprint. */
    fun deviceId(): String? = store.paired.value?.fingerprintHex

    private val listens = self.kind == "pc"

    private val _peer = MutableStateFlow<SyncPeer?>(null)
    override val peer: StateFlow<SyncPeer?> = _peer
    override val pairedName: StateFlow<String?> = store.name
    private val _state = MutableStateFlow<PairState>(PairState.Off)
    override val state: StateFlow<PairState> = _state
    private val _problem = MutableStateFlow<LinkProblem?>(null)
    override val problem: StateFlow<LinkProblem?> = _problem

    private val handlers = SyncHandlers()
    private val lock = Any()
    @Volatile private var control: SyncSession? = null
    private val transfer = MutableStateFlow<SyncSession?>(null)
    private val opening = Mutex()
    private val connections = AtomicInteger()

    /** Try again now: the network changed, the app came to the front, or the user asked. */
    private val again = Channel<Unit>(Channel.CONFLATED)
    /** Only the user: after "not paired" nothing else helps. */
    private val asked = Channel<Unit>(Channel.CONFLATED)

    private val identityLock = Mutex()
    private var identity: SyncIdentity? = null

    /** The code on screen. */
    @Volatile private var shown: ShownCode? = null
    @Volatile private var lastShown: CodeSecrets? = null
    /** This device's listener while there is one, else 0. */
    private val port = MutableStateFlow(0)
    /** Pairings that are being talked about on that listener. */
    private val exchanges = MutableStateFlow(0)
    private var run: PairRun? = null
    /** The typed code and who shows one, while the user chooses. */
    private var choice: Pair<String, List<FoundDevice>>? = null

    init {
        if (!listens) on("transfer.open") { openTransfer() }
        scope.launch {
            blocking({}) { store.load() }
            store.paired.value?.let { paired ->
                try {
                    checkIdentity(paired)
                } catch (e: IOException) {
                    // The Keystore isn't there at the moment; asked again before connecting.
                }
            }
            launch { store.paired.collect { onPairedChanged(it) } }
            launch {
                network.current.drop(1).collect {
                    // The old connection hangs on a network that is gone.
                    control?.close()
                    again.trySend(Unit)
                }
            }
            launch { persistent.drop(1).collect { if (it) again.trySend(Unit) } }
            if (listens) {
                network.current.collectLatest { if (it != null) listen() }
            } else {
                combine(store.paired, wanted) { paired, wanted -> paired.takeIf { wanted } }.distinctUntilChanged().collectLatest { paired ->
                    if (paired != null) keepConnected(paired)
                }
            }
        }
    }

    override fun clock(): Long = now()

    /** The entry id of the song at [uri]. Reads a file the first time. */
    fun entryId(uri: String): String = store.entryId(uri)

    // SyncLink

    override suspend fun ask(type: String, fields: JSONObject, onAnswer: (JSONObject) -> Unit): JSONObject {
        val session = if (type.startsWith(FILE)) openTransfer() else control ?: throw SyncException(SyncException.LOST)
        val answer = session.ask(type, fields, onAnswer)
        if (type == "sync.start") openSoon()
        return answer
    }

    override suspend fun tell(type: String, fields: JSONObject) {
        // Without a transfer connection there is no file it could be about.
        val session = if (type.startsWith(FILE)) fileSession() else control
        (session ?: throw SyncException(SyncException.LOST)).tell(type, fields)
    }

    override suspend fun sendBytes(n: Int, data: ByteArray, count: Int) =
        (fileSession() ?: throw SyncException(SyncException.LOST)).sendBytes(n, data, count)

    override fun on(type: String, handler: suspend (SyncIncoming) -> Unit) {
        handlers.messages[type] = if (type != "sync.start" || listens) handler else { message ->
            handler(message)
            openSoon()
        }
    }

    override fun onBytes(handler: suspend (n: Int, data: ByteArray) -> Unit) {
        handlers.bytes = handler
    }

    /** The connection a file belongs to: the one it was asked for on, if that is known. */
    private suspend fun fileSession(): SyncSession? =
        currentCoroutineContext()[SyncSession.OnSession]?.session?.takeIf { it.transfer } ?: transfer.value

    // Connecting

    /** With [renew] (the user is pairing), a key that can't be read any more is replaced: nothing else would ever help. */
    private suspend fun me(renew: Boolean = false): SyncIdentity = identityLock.withLock {
        // Not to be left half-way: a key made after all would take the place of the next one.
        identity ?: withContext(NonCancellable) {
            blocking({}) {
                try {
                    val saved = try {
                        identities.load()
                    } catch (e: UnrecoverableKeyException) {
                        if (!renew) throw e
                        null
                    }
                    saved ?: identities.make()
                } catch (e: Exception) {
                    SyncLog.log("No key", e)
                    throw IOException("No key", e)
                }
            }.also { identity = it }
        }
    }

    /** This device's identity, or null if it isn't the one that was paired: then it's not paired any more. */
    private suspend fun checkIdentity(paired: PairedDevice): SyncIdentity? {
        val me = me()
        if (SyncPairing.same(me.fingerprint, paired.own)) return me
        blocking({}) { if (store.paired.value === paired) store.forget() }
        return null
    }

    private fun onPairedChanged(paired: PairedDevice?) {
        _problem.value = null
        control?.takeIf { it.device !== paired }?.let(::dismiss)
    }

    /** Ends the connection of a pairing that is over. */
    private fun dismiss(old: SyncSession) {
        // Gone for the rest of the app at once; the goodbye may take a moment.
        unlink(old)
        val now = store.paired.value
        if (now != null && SyncPairing.same(now.fingerprint, old.device.fingerprint)) old.close() // paired again: no goodbye
        else scope.launch { old.bye("not_paired") }
    }

    private suspend fun keepConnected(paired: PairedDevice) {
        var tries = 0
        try {
            // The PC that scanned this phone remembers it a moment later than the other way round,
            // and would turn it away until then.
            withTimeoutOrNull(times.stranger) { exchanges.first { it == 0 } }
            while (true) {
                val me = checkIdentityOrNull(paired)
                val problem = if (me == null) LinkProblem.Lost else try {
                    val started = now()
                    val (socket, hello) = reach(me, paired)
                    val session = link(socket, hello, paired)
                    val end = scope.async { session.run() }
                    try {
                        val how = end.await()
                        if (now() - started > SETTLED_MS) tries = 0
                        // Not a problem yet: mostly it's back in a second.
                        if (how == SyncEnd.NotPaired) LinkProblem.NotPairedAnyMore else null
                    } finally {
                        if (store.paired.value === paired) session.close() else dismiss(session)
                    }
                } catch (e: LinkFailure) {
                    e.problem
                } catch (e: IOException) {
                    LinkProblem.Lost
                }
                if (store.paired.value !== paired) awaitCancellation()
                if (problem != null) _problem.value = problem
                SyncLog.log("Connection over: $problem")
                if (problem == LinkProblem.NotPairedAnyMore) {
                    asked.tryReceive()
                    asked.receive()
                    tries = 0
                    continue
                }
                val wait = times.retries[minOf(tries, times.retries.size - 1)]
                val early = if (tries >= times.retries.size && !persistent.value) again.receive() else withTimeoutOrNull(wait) { again.receive() }
                tries = if (early != null) 0 else tries + 1
            }
        } finally {
            _problem.value = null
        }
    }

    private suspend fun checkIdentityOrNull(paired: PairedDevice): SyncIdentity? = try {
        checkIdentity(paired)
    } catch (e: IOException) {
        null
    }

    /** Finds the paired PC and says hello to it. */
    private suspend fun reach(me: SyncIdentity, paired: PairedDevice): Pair<SyncSocket, JSONObject> {
        if (!hasNetwork()) throw LinkFailure(LinkProblem.NoWifi)
        var failure = LinkFailure(LinkProblem.NotFound)
        suspend fun attempt(addresses: List<SyncAddress>): Pair<SyncSocket, JSONObject>? = try {
            greet(connectAny(me, addresses, paired.fingerprint, times.connectAgain), "control")
        } catch (e: LinkFailure) {
            // It was the right device, and it said why not.
            if (e.problem == LinkProblem.NotPairedAnyMore) throw e
            if (e.problem != LinkProblem.NotFound) failure = e
            null
        } catch (e: IOException) {
            failure = LinkFailure(LinkProblem.Lost)
            null
        }
        attempt(store.addresses)?.let { return it }
        val tried = HashSet<String>() // one go for each device, however many answers it sends
        return SyncFinder.find(network, ports.find, times.askAt, times.listen)
            .filter { it.device.kind == "pc" && it.device.key == paired.key && tried.add(it.device.address.host) }
            .mapNotNull { attempt(listOf(it.device.address)) }
            .firstOrNull() ?: throw failure
    }

    /** Connects to all [addresses] at once and keeps the first with the right certificate. */
    private suspend fun connectAny(me: SyncIdentity, addresses: List<SyncAddress>, fingerprint: ByteArray, connectMs: Int): SyncSocket {
        var first: SyncSocket? = null
        try {
            return coroutineScope { connectAny(me, addresses, fingerprint, connectMs) { first = it } }
        } catch (e: Throwable) {
            first?.abort() // cancelled just as it was there
            throw e
        }
    }

    private suspend fun CoroutineScope.connectAny(
        me: SyncIdentity, addresses: List<SyncAddress>, fingerprint: ByteArray, connectMs: Int, onFirst: (SyncSocket) -> Unit,
    ): SyncSocket {
        val results = Channel<Result<SyncSocket>>(Channel.UNLIMITED)
        val tries = addresses.map { address ->
            launch {
                try {
                    results.send(Result.success(SyncSocket.connect(me, network, address, fingerprint, connectMs, times.stranger)))
                } catch (e: IOException) {
                    SyncLog.log("No connection to $address", e)
                    results.send(Result.failure(e))
                }
            }
        }
        try {
            for (i in addresses.indices) return (results.receive().getOrNull() ?: continue).also(onFirst)
            throw LinkFailure(LinkProblem.NotFound)
        } finally {
            tries.forEach { it.cancel() }
            // One that got through at the same moment.
            withContext(NonCancellable) {
                tries.forEach { it.join() }
                results.close()
                for (result in results) result.getOrNull()?.abort()
            }
        }
    }

    /** Says hello on [socket] and returns the answer. */
    private suspend fun greet(socket: SyncSocket, channel: String): Pair<SyncSocket, JSONObject> {
        try {
            socket.write(hello().put("channel", channel))
            val first = (socket.read(times.stranger) as? SyncFrame.Json ?: throw IOException("Closed")).json
            if (first.opt("t") == "bye" && first.opt("why") == "not_paired") throw LinkFailure(LinkProblem.NotPairedAnyMore)
            if (first.opt("t") != "hello") throw IOException("No hello")
            versionProblem(first)?.let { throw LinkFailure(it) }
            return socket to first
        } catch (e: Throwable) {
            socket.abort()
            throw e
        }
    }

    private fun hello() = JSONObject().put("t", "hello").put("v", VERSION).put("min", VERSION).put("app", self.app)
        .put("name", self.name()).put("kind", self.kind).put("can", JSONArray(self.can)).put("exts", JSONArray(self.exts))

    private fun versionProblem(hello: JSONObject): LinkProblem? {
        val newest = hello.opt("v") as? Int ?: 0
        val oldest = hello.opt("min") as? Int ?: newest
        return if (newest < VERSION) LinkProblem.UpdateThere else if (oldest > VERSION) LinkProblem.UpdateHere else null
    }

    /** Makes [socket] the control connection; the one before it, if there is one, ends. */
    private fun link(socket: SyncSocket, hello: JSONObject, paired: PairedDevice): SyncSession {
        val session = session(socket, transfer = false, paired)
        val kind = if (hello.opt("kind") == "pc") "pc" else "phone"
        val name = cleanName(hello.optString("name"))
        // The PC sees only the port the phone happened to use, which is no address to keep.
        if (!listens) store.reached(paired, socket.address, name)
        control?.close()
        synchronized(lock) {
            control = session
            _peer.value = SyncPeer(
                name, kind,
                // Only what both can do counts.
                can = strings(hello, "can") intersect self.can,
                exts = strings(hello, "exts") intersect SYNC_EXTENSIONS,
                connection = connections.incrementAndGet(),
            )
        }
        _problem.value = null
        return session
    }

    private fun session(socket: SyncSocket, transfer: Boolean, paired: PairedDevice) =
        SyncSession(socket, transfer, paired, scope, handlers, times, now, ::unlink)

    private fun unlink(session: SyncSession) {
        val files = synchronized(lock) {
            if (transfer.value === session) transfer.value = null
            if (control !== session) return
            control = null
            _peer.value = null
            transfer.value.also { transfer.value = null }
        }
        files?.close()
    }

    private fun strings(json: JSONObject, key: String): Set<String> {
        val array = json.optJSONArray(key) ?: return emptySet()
        return (0 until minOf(array.length(), 100)).mapNotNullTo(HashSet()) { array.opt(it) as? String }
    }

    private suspend fun hasNetwork(): Boolean = withTimeoutOrNull(times.network) { network.current.first { it != null } } != null

    // The transfer connection

    private fun openSoon() {
        if (listens) return
        scope.launch {
            try {
                openTransfer()
            } catch (e: IOException) {
                // Tried again when a file needs it.
            }
        }
    }

    private suspend fun openTransfer(): SyncSession {
        transfer.value?.let { return it }
        val main = control ?: throw SyncException(SyncException.LOST)
        if (listens) {
            main.ask("transfer.open", JSONObject()) {}
            return withTimeoutOrNull(times.answer) { transfer.first { it != null } } ?: throw SyncException(SyncException.LOST)
        }
        return opening.withLock {
            transfer.value?.let { return it }
            val session = try {
                val socket = SyncSocket.connect(me(), network, main.address, main.device.fingerprint, times.connect, times.stranger)
                session(greet(socket, "transfer").first, transfer = true, main.device)
            } catch (e: IOException) {
                throw SyncException(SyncException.LOST, e)
            }
            if (!attach(session, main)) {
                session.close()
                throw SyncException(SyncException.LOST)
            }
            scope.launch { runTransfer(session, main) }
            session
        }
    }

    private fun attach(files: SyncSession, main: SyncSession): Boolean {
        val old = synchronized(lock) {
            if (control !== main || !main.isOpen) return false
            transfer.value.also { transfer.value = files }
        }
        old?.close()
        return true
    }

    private suspend fun runTransfer(session: SyncSession, main: SyncSession) = coroutineScope {
        var done = false
        val idle = launch {
            while (true) {
                delay(minOf(times.idleTransfer, 5_000))
                if (session.idleMs() < times.idleTransfer) continue
                done = true
                session.close()
            }
        }
        session.run()
        idle.cancel()
        // It broke off while a file was on its way. Whoever waits for the rest of it learns that
        // from the connection as a whole: it goes, and comes back in a second.
        // (Not when this device let go of both: then the goodbye is still on its way.)
        if (!done && control === main && session.idleMs() < times.silence + 5_000) main.close()
    }

    // Listening

    /** Lets others connect, and answers who asks for this device, until cancelled. */
    private suspend fun listen(): Unit = coroutineScope {
        val me = me()
        val server = blocking({}) { openListener() }
        try {
            port.value = server.localPort
            launch {
                while (isActive) {
                    try {
                        SyncFinder.answer(network, ports.answer, now) { SyncFinder.here(self.name(), self.kind, server.localPort, me.fingerprint, shown != null) }
                    } catch (e: IOException) {
                        delay(5_000) // the port is taken; the QR code works without
                    }
                }
            }
            val strangers = HashMap<String, Int>()
            while (true) {
                val raw = try {
                    blocking({ server.close() }) { server.accept() }
                } catch (e: IOException) {
                    if (server.isClosed) return@coroutineScope
                    delay(200)
                    continue
                }
                val from = network.sender(raw.inetAddress, raw.localAddress)
                val fits = from != null && synchronized(strangers) {
                    val count = strangers[from] ?: 0
                    (count < STRANGERS_EACH && strangers.values.sum() < STRANGERS).also { if (it) strangers[from] = count + 1 }
                }
                if (!fits) {
                    runCatching { raw.close() }
                    continue
                }
                launch {
                    val guest = try {
                        receive(me, raw, from!!)
                    } catch (e: IOException) {
                        null
                    } finally {
                        synchronized(strangers) { strangers[from!!] = strangers.getValue(from) - 1 }
                    }
                    guest?.invoke()
                }
            }
        } finally {
            port.value = 0
            server.close()
        }
    }

    private fun openListener(): ServerSocket {
        for (wish in listOf(ports.tls, 0)) {
            val server = ServerSocket()
            try {
                // Its last connections may still be fading away.
                server.reuseAddress = wish != 0
                server.bind(InetSocketAddress(wish), 16)
                return server
            } catch (e: IOException) {
                server.close()
                if (wish == 0) throw e
            }
        }
        throw IOException("No port")
    }

    /** Finds out who [raw] is and what they want; what they are let in for is returned, and doesn't count as a stranger any more. */
    private suspend fun receive(me: SyncIdentity, raw: Socket, from: String): (suspend () -> Unit)? {
        var socket: SyncSocket? = null
        var welcome: (suspend () -> Unit)? = null
        try {
            welcome = withTimeoutOrNull(times.pairing) {
                val guest = SyncSocket.accept(me, raw, from, times.stranger).also { socket = it }
                val paired = store.paired.value?.takeIf { SyncPairing.same(it.fingerprint, guest.fingerprint) }
                // Nothing of a stranger is even read without a code on screen.
                if (paired == null && shown == null) {
                    guest.leave(BYE)
                    return@withTimeoutOrNull null
                }
                val first = (guest.read(times.stranger, if (paired == null) SyncFrames.MAX_STRANGER else SyncFrames.MAX_JSON) as? SyncFrame.Json)?.json
                val code = shown
                when {
                    first == null -> null
                    first.opt("t") == "pair.start" && code != null -> {
                        exchanges.update { it + 1 }
                        try {
                            SyncExchange(me, self, times, now).show(guest, first, code, { shown }, port.value, network.addresses(), store::pair)
                        } finally {
                            exchanges.update { it - 1 }
                        }
                        null
                    }
                    paired == null -> null.also { guest.leave(BYE) }
                    first.opt("t") == "pair.start" -> null.also { guest.leave(SyncExchange.error("expired")) }
                    first.opt("t") == "hello" && listens -> welcome(guest, first, paired)
                    else -> null // the phone is the one who connects
                }
            }
            return welcome
        } finally {
            if (welcome == null) socket?.abort()
        }
    }

    /** The PC's half of [greet]. */
    private suspend fun welcome(socket: SyncSocket, hello: JSONObject, paired: PairedDevice): (suspend () -> Unit)? {
        socket.write(hello())
        if (versionProblem(hello) != null) return null
        if (hello.opt("channel") != "transfer") {
            return {
                val session = link(socket, hello, paired)
                if (session.run() == SyncEnd.NotPaired) _problem.value = LinkProblem.NotPairedAnyMore
            }
        }
        return {
            val session = session(socket, transfer = true, paired)
            val main = control
            if (main != null && attach(session, main)) session.run() else session.close()
        }
    }

    // Pairing

    /** One go at pairing. What it says counts only as long as no other has begun. */
    private inner class PairRun(val showing: Boolean) {
        var job: Job? = null
        fun show(state: PairState) = synchronized(lock) { if (run === this) _state.value = state }
    }

    private fun start(first: PairState, showing: Boolean = false, block: suspend PairRun.() -> Unit) = synchronized(lock) {
        val before = run?.job
        before?.cancel()
        choice = null
        val mine = PairRun(showing)
        run = mine
        _state.value = first
        mine.job = scope.launch {
            before?.join() // its port is free again then
            try {
                mine.block()
            } catch (e: LinkFailure) {
                mine.show(PairState.Failed(e.problem))
            } catch (e: IOException) {
                mine.show(PairState.Failed(LinkProblem.Lost))
            }
        }
    }

    override fun stop() = synchronized(lock) {
        run?.job?.cancel()
        run = null
        choice = null
        _state.value = PairState.Off
    }

    override fun showCode() {
        synchronized(lock) { if (run?.showing == true && run?.job?.isActive == true) return }
        start(PairState.Off, showing = true) {
            val me = me(renew = true)
            if (listens) return@start showCodes(me)
            val hearing = network.hearBroadcasts()
            try {
                if (!hasNetwork()) show(PairState.Failed(LinkProblem.NoWifi))
                // Another network has another address, so another QR code. Without one the page says so and waits.
                network.current.mapToRun { up ->
                    if (!up) return@mapToRun show(PairState.Failed(LinkProblem.NoWifi)).let { false }
                    coroutineScope {
                        val listening = launch { listen() }
                        try {
                            showCodes(me)
                        } finally {
                            listening.cancelAndJoin()
                        }
                    }
                    true
                }
            } finally {
                hearing.close()
            }
        }
    }

    /** Runs [block] for each network, until it returns true. */
    private suspend fun StateFlow<Any?>.mapToRun(block: suspend (up: Boolean) -> Boolean) {
        val finished = CompletableDeferred<Unit>()
        coroutineScope {
            val networks = launch { collectLatest { if (block(it != null)) finished.complete(Unit) } }
            finished.await()
            networks.cancel()
        }
    }

    /** One code after the other, until one was used. */
    private suspend fun PairRun.showCodes(me: SyncIdentity) {
        val port = port.first { it > 0 }
        while (true) {
            val code = ShownCode(now() + times.codeLife, lastShown)
            lastShown = code.secrets
            val qr = SyncQr(self.name().let(::cleanName), self.kind, network.addresses().take(4).map { SyncAddress(it, port) }, me.fingerprint, code.secrets.qr)
            shown = code
            try {
                show(PairState.Showing(qr.encode(), SyncPairing.showCode(code.secrets.code), code.endsAt))
                val early = withTimeoutOrNull(times.codeLife) { code.over.await() }
                // Used in its last second: the other side is still being told.
                val name = early ?: if (code.used) code.over.await() else null
                if (name != null) return show(PairState.Paired(name))
            } finally {
                if (shown === code) shown = null
            }
        }
    }

    override fun joinScanned(text: String) {
        val qr = when (val read = SyncQr.read(text)) {
            is SyncQr.Read.Ok -> read.qr
            SyncQr.Read.Other -> return fail(LinkProblem.NotDusktune)
            SyncQr.Read.Newer -> return fail(LinkProblem.UpdateHere)
        }
        start(PairState.Joining) {
            // Two phones, or two PCs, have nothing to connect with.
            if (qr.kind == self.kind) throw LinkFailure(LinkProblem.NotFound)
            if (!hasNetwork()) throw LinkFailure(LinkProblem.NoWifi)
            val me = me(renew = true)
            join(me, connectAny(me, qr.addresses, qr.fingerprint, times.connect), "qr", qr.secret)
        }
    }

    private fun fail(problem: LinkProblem) {
        start(PairState.Failed(problem)) {}
    }

    override fun joinTyped(typed: String): Boolean {
        val code = SyncPairing.cleanCode(typed) ?: return false
        start(PairState.Joining) {
            if (!hasNetwork()) throw LinkFailure(LinkProblem.NoWifi)
            val devices = whoShowsCode()
            val names = devices.distinctBy { it.name }
            when (names.size) {
                0 -> throw LinkFailure(LinkProblem.NotFound)
                1 -> joinAny(devices, code)
                else -> synchronized(lock) {
                    if (run === this) {
                        choice = code to devices
                        _state.value = PairState.Choose(names)
                    }
                }
            }
        }
        return true
    }

    override fun choose(device: FoundDevice): Unit = synchronized(lock) {
        val (code, devices) = choice ?: return
        start(PairState.Joining) { joinAny(devices.filter { it.name == device.name }.sortedByDescending { it == device }, code) }
    }

    private suspend fun whoShowsCode(): List<FoundDevice> = coroutineScope {
        val found = LinkedHashMap<String, FoundDevice>()
        val any = CompletableDeferred<Unit>()
        val finding = launch {
            try {
                SyncFinder.find(network, ports.find, times.askAt, times.listen)
                    .filter { it.pairing && it.device.kind != self.kind }
                    .onEach { found[it.device.address.host] = it.device }
                    .collect { any.complete(Unit) }
            } catch (e: IOException) {
                // As if nobody had answered.
            }
            any.complete(Unit)
        }
        any.await()
        withTimeoutOrNull(times.moreAnswers) { finding.join() }
        finding.cancelAndJoin()
        found.values.toList()
    }

    /** Tries the code with each of [devices], all with the name the user knows: a false answer can carry any name. */
    private suspend fun PairRun.joinAny(devices: List<FoundDevice>, code: String) {
        val me = me(renew = true)
        var failure = LinkFailure(LinkProblem.NotFound)
        for (device in devices) {
            try {
                val socket = SyncSocket.connect(me, network, device.address, null, times.connect, times.stranger)
                return join(me, socket, "code", code)
            } catch (e: LinkFailure) {
                if (failure.problem == LinkProblem.NotFound || e.problem == LinkProblem.WrongCode) failure = e
            } catch (e: IOException) {
                // Try the next.
            }
        }
        throw failure
    }

    private suspend fun PairRun.join(me: SyncIdentity, socket: SyncSocket, how: String, secret: String) {
        val name = SyncExchange(me, self, times, now).join(socket, how, secret, if (listens) port.value else 0, network.addresses(), store::pair)
        show(PairState.Paired(name))
    }

    override fun forget() {
        scope.launch { blocking({}) { store.forget() } }
    }

    override fun connectNow() {
        if (_peer.value == null) _problem.value = null // it's being tried again
        again.trySend(Unit)
        asked.trySend(Unit)
    }

    companion object {
        private const val VERSION = 1
        private const val FILE = "file."
        /** A connection that held this long was a good one. */
        private const val SETTLED_MS = 30_000L
        private const val STRANGERS_EACH = 3
        private const val STRANGERS = 12
        private val BYE = JSONObject().put("t", "bye").put("why", "not_paired")

        /** Where the pairing is kept: see [SyncStore.hasPaired] before making anything of Sync at the start of the app. */
        fun folder(context: Context): File = File(context.noBackupFilesDir, "sync")

        fun create(context: Context, parent: Job?, wanted: StateFlow<Boolean>, persistent: StateFlow<Boolean> = wanted): SyncConnection {
            val name = Settings.Global.getString(context.contentResolver, Settings.Global.DEVICE_NAME)?.takeIf { it.isNotBlank() } ?: Build.MODEL
            return SyncConnection(
                parent, AndroidSyncNetwork(context), KeystoreIdentity(), SyncStore(folder(context)),
                SyncSelf({ cleanName(name) }, "phone", BuildConfig.VERSION_NAME), wanted, persistent, SystemClock::elapsedRealtime,
            )
        }
    }
}
