package com.biasnil.audioforge.sync

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject
import org.junit.rules.ExternalResource
import org.junit.rules.TemporaryFolder
import java.io.Closeable
import java.io.File
import java.io.IOException
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.security.KeyStore
import java.security.PrivateKey
import java.security.cert.X509Certificate
import java.util.concurrent.CopyOnWriteArrayList

/** 10.0.0.x stands for 127.0.0.x: the rest of the code only ever sees home addresses, as in the app. */
class LoopbackNetwork : SyncNetwork {
    override val current = MutableStateFlow<Any?>("wifi")
    /** Instead of the port that was asked for: someone in the middle. */
    @Volatile var detour: Int? = null
    val sockets = CopyOnWriteArrayList<Socket>()

    override fun addresses() = listOf("10.0.0.1")
    override fun broadcasts() = listOf<InetAddress>(InetAddress.getByName("127.0.0.1"))
    override fun sender(from: InetAddress, own: InetAddress?): String? =
        from.hostAddress!!.takeIf { it.startsWith("127.0.0.") }?.replace("127.0.0.", "10.0.0.")

    override fun connect(socket: Socket, to: SyncAddress, timeoutMs: Int) {
        if (!isPrivateAddress(to.host)) throw IOException("Not a home network address")
        sockets += socket
        socket.connect(InetSocketAddress(to.host.replace("10.0.0.", "127.0.0."), detour ?: to.port), timeoutMs)
    }

    override fun bind(socket: DatagramSocket) = Unit
    override fun hearBroadcasts() = Closeable { }

    /** Pulls the plug: no goodbye. */
    fun cut() = sockets.forEach { it.close() }
}

class FixedIdentity(private val identity: SyncIdentity) : SyncIdentitySource {
    override fun load() = identity
    override fun make() = identity
}

fun testIdentity(alias: String): SyncIdentity {
    val password = "audioforge-test".toCharArray()
    val store = KeyStore.getInstance("PKCS12").apply { load(FixedIdentity::class.java.getResourceAsStream("/sync/identities.p12"), password) }
    return SyncIdentity(store.getKey(alias, password) as PrivateKey, store.getCertificate(alias) as X509Certificate)
}

fun testClock(): Long = System.nanoTime() / 1_000_000

val quickTimes = SyncTimes(
    retries = listOf(50, 100, 200, 200, 200), connect = 3_000, connectAgain = 1_000, askAt = listOf(0, 200, 600), listen = 900, moreAnswers = 250, network = 200,
)

fun freeUdpPort(): Int = DatagramSocket(0).use { it.localPort }

/** Makes real [SyncConnection]s that talk over TLS on this computer, and closes them after the test. */
class SyncPeers : ExternalResource() {
    private val folder = TemporaryFolder()
    private val jobs = CopyOnWriteArrayList<Job>()
    private val closing = CopyOnWriteArrayList<Closeable>()
    val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private val pcFinds = freeUdpPort()
    private val phoneFinds = freeUdpPort()

    inner class Peer(val kind: String, alias: String, val dir: File, times: SyncTimes, finds: Int) {
        val network = LoopbackNetwork()
        val store = SyncStore(dir)
        val identity = testIdentity(alias)
        val wanted = MutableStateFlow(true)
        private val job = SupervisorJob().also(jobs::add)
        val link = SyncConnection(
            job, network, FixedIdentity(identity), store, SyncSelf({ if (kind == "pc") "DESK-1" else "Pixel" }, kind, "1.5.0"), wanted, wanted,
            ::testClock, times, SyncConnection.Ports(find = finds, answer = if (kind == "pc") phoneFinds else pcFinds, tls = 0),
        )

        fun close() = job.cancel()
        suspend fun showing() = link.state.wait { it is PairState.Showing } as PairState.Showing
        suspend fun connected(after: Int = 0) = link.peer.wait { it != null && it.connection > after }!!
    }

    override fun before() = folder.create()

    override fun after() {
        jobs.forEach { it.cancel() }
        closing.forEach { runCatching { it.close() } }
        scope.cancel()
        runBlocking { jobs.forEach { withTimeoutOrNull(5_000) { it.children.forEach { child -> child.join() } } } }
        folder.delete()
    }

    fun <T : Closeable> closeLater(it: T): T = it.also(closing::add)
    fun newDir(): File = folder.newFolder()

    fun phone(times: SyncTimes = quickTimes, dir: File = newDir(), alias: String = "phone", finds: Int = phoneFinds) = Peer("phone", alias, dir, times, finds)
    fun pc(times: SyncTimes = quickTimes, dir: File = newDir(), alias: String = "pc", finds: Int = pcFinds) = Peer("pc", alias, dir, times, finds)

    /** A phone and a PC that know each other and are connected. */
    suspend fun pair(times: SyncTimes = quickTimes): Pair<Peer, Peer> {
        val phoneId = testIdentity("phone").fingerprint
        val pcId = testIdentity("pc").fingerprint
        val pcDir = newDir().also { SyncStore(it).pair(PairedDevice(phoneId, "phone", pcId), "Pixel", emptyList()) }
        val phoneDir = newDir().also { SyncStore(it).pair(PairedDevice(pcId, "pc", phoneId), "DESK-1", emptyList()) }
        val pc = pc(times, pcDir)
        val phone = phone(times, phoneDir)
        phone.connected()
        pc.connected()
        return phone to pc
    }

    /** Answers every "find" on [host] with [answer]. */
    fun answerer(host: String, port: Int, answer: JSONObject) {
        val socket = closeLater(DatagramSocket(null))
        socket.bind(InetSocketAddress(host, port))
        Thread {
            runCatching {
                while (true) {
                    val packet = DatagramPacket(ByteArray(1000), 1000)
                    socket.receive(packet)
                    val bytes = answer.toString().toByteArray()
                    socket.send(DatagramPacket(bytes, bytes.size, packet.socketAddress))
                }
            }
        }.apply { isDaemon = true }.start()
    }

    fun server(host: String = "127.0.0.1"): ServerSocket = closeLater(ServerSocket(0, 50, InetAddress.getByName(host)))
}

suspend fun <T> Flow<T>.wait(ms: Long = 15_000, until: (T) -> Boolean): T = withTimeout(ms) { first { until(it) } }

internal suspend fun SyncSocket.json(timeoutMs: Long = 5_000): JSONObject? = (read(timeoutMs) as? SyncFrame.Json)?.json
