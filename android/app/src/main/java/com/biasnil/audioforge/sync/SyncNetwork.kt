package com.biasnil.audioforge.sync

import android.content.Context
import android.net.ConnectivityManager
import android.net.LinkProperties
import android.net.Network
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.net.wifi.WifiManager
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import java.io.Closeable
import java.io.IOException
import java.net.DatagramSocket
import java.net.Inet4Address
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Socket

/** The home network, and the one place that decides who may be talked to: private IPv4 addresses on it, nobody else. */
interface SyncNetwork {
    /** The Wi-Fi or Ethernet network in use, null without one. Changes when the network does. */
    val current: StateFlow<Any?>
    /** This device's own addresses on it. */
    fun addresses(): List<String>
    /** Where a "find" goes. */
    fun broadcasts(): List<InetAddress>
    /** The address of someone who sent something to [own], or null if they must be ignored. */
    fun sender(from: InetAddress, own: InetAddress? = null): String?
    /** Connects [socket] over this network. Blocking. */
    fun connect(socket: Socket, to: SyncAddress, timeoutMs: Int)
    fun bind(socket: DatagramSocket)
    /** Lets broadcasts in until it's closed. */
    fun hearBroadcasts(): Closeable
}

/** An address that is written out, never looked up. */
internal fun numericAddress(host: String): InetAddress? {
    if (!isPrivateAddress(host)) return null
    return InetAddress.getByAddress(host.removePrefix("::ffff:").split('.').map { it.toInt().toByte() }.toByteArray())
}

internal fun broadcastOf(address: ByteArray, prefix: Int): InetAddress {
    val host = if (prefix <= 0) -1 else if (prefix >= 32) 0 else -1 ushr prefix
    return InetAddress.getByAddress(ByteArray(4) { (address[it].toInt() or (host ushr (24 - 8 * it))).toByte() })
}

/** Everything goes over the Wi-Fi (or Ethernet) itself: with mobile data or a VPN on, the system would pick the wrong way. */
class AndroidSyncNetwork(context: Context) : SyncNetwork {
    private val connectivity = context.getSystemService(ConnectivityManager::class.java)
    private val wifi = context.getSystemService(WifiManager::class.java)
    private val links = LinkedHashMap<Network, LinkProperties>()

    private data class Link(val network: Network, val addresses: List<Pair<String, Int>>)

    private val _current = MutableStateFlow<Any?>(null)
    override val current: StateFlow<Any?> = _current
    private val link get() = _current.value as Link?

    init {
        val request = NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
            .addTransportType(NetworkCapabilities.TRANSPORT_ETHERNET)
            // A Wi-Fi without internet is as good as any other here.
            .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
            .build()
        try {
            connectivity.registerNetworkCallback(request, object : ConnectivityManager.NetworkCallback() {
                override fun onLinkPropertiesChanged(network: Network, properties: LinkProperties) = changed { links[network] = properties }
                override fun onLost(network: Network) = changed { links.remove(network) }
            })
        } catch (e: RuntimeException) {
            // Too many callbacks, or a broken system service: the same as no Wi-Fi.
        }
    }

    private fun changed(change: () -> Unit) = synchronized(links) {
        change()
        _current.value = links.entries.map { (network, properties) ->
            val gateway = properties.routes.any { it.isDefaultRoute && it.gateway is Inet4Address }
            val own = properties.linkAddresses.mapNotNull { a ->
                (a.address as? Inet4Address)?.hostAddress?.takeIf(::isPrivateAddress)?.let { it to a.prefixLength }
            }
            gateway to Link(network, own)
        }.filter { it.second.addresses.isNotEmpty() }.sortedByDescending { it.first }.firstOrNull()?.second
    }

    override fun addresses(): List<String> = link?.addresses.orEmpty().map { it.first }

    override fun broadcasts(): List<InetAddress> = link?.addresses.orEmpty().let { own ->
        if (own.isEmpty()) emptyList()
        else (own.map { (host, prefix) -> broadcastOf(numericAddress(host)!!.address, prefix) } + broadcastOf(ByteArray(4), 0)).distinct()
    }

    // The own address too: mobile networks use 10.x.x.x as well.
    override fun sender(from: InetAddress, own: InetAddress?): String? =
        from.hostAddress?.removePrefix("::ffff:")?.takeIf { isPrivateAddress(it) && (own == null || own.hostAddress?.removePrefix("::ffff:") in addresses()) }

    override fun connect(socket: Socket, to: SyncAddress, timeoutMs: Int) {
        val address = numericAddress(to.host) ?: throw IOException("Not a home network address")
        (link ?: throw IOException("No Wi-Fi")).network.bindSocket(socket)
        socket.connect(InetSocketAddress(address, to.port), timeoutMs)
    }

    override fun bind(socket: DatagramSocket) {
        (link ?: throw IOException("No Wi-Fi")).network.bindSocket(socket)
    }

    override fun hearBroadcasts(): Closeable {
        val lock = wifi?.createMulticastLock("audioforge-sync")?.apply { setReferenceCounted(false) }
        try {
            lock?.acquire()
        } catch (e: RuntimeException) {
            return Closeable { } // typing the code may not work then; the QR code does
        }
        return Closeable { lock?.release() }
    }
}
