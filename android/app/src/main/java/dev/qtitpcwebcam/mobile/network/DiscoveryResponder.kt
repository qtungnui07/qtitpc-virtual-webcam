package dev.qtitpcwebcam.mobile.network

import android.content.Context
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.util.Log
import org.json.JSONObject
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.SocketTimeoutException

/**
 * Device discovery (protocol/pairing.md §1):
 *  - Answers the desktop's UDP broadcast on port 48100 (unicast reply).
 *  - Registers an NSD (mDNS) service _qtitpcwebcam._tcp so the desktop's
 *    mDNS querier can see this phone.
 *  - Remember the desktop's address so the phone can connect back (the phone
 *    is the TCP client).
 */
class DiscoveryResponder(
  private val context: Context,
  private val pairing: PairingManager,
  private val onDesktopFound: (ip: String, port: Int, host: String) -> Unit,
) {
  companion object {
    private const val TAG = "qtw.Discovery"
    const val BCAST_PORT = 48100
    private const val NSD_TYPE = "_qtitpcwebcam._tcp."
  }

  private var socket: DatagramSocket? = null
  private var thread: Thread? = null
  private val running = java.util.concurrent.atomic.AtomicBoolean(false)
  private var nsdManager: NsdManager? = null
  @Volatile var respondEnabled = true

  fun start() {
    if (running.getAndSet(true)) return
    startUdpResponder()
    registerNsd()
  }

  fun stop() {
    running.set(false)
    try {
      socket?.close()
    } catch (_: Exception) {
    }
    thread?.join(2000)
    thread = null
    try {
      nsdManager?.unregisterService(registrationListener)
    } catch (_: Exception) {
    }
    nsdManager = null
  }

  // ------------------------------------------------------------ UDP responder

  private fun startUdpResponder() {
    thread = Thread {
      try {
        val s = DatagramSocket(BCAST_PORT)
        s.reuseAddress = true
        s.soTimeout = 1000
        socket = s
        val buf = ByteArray(2048)
        Log.i(TAG, "UDP responder on 48100")
        while (running.get()) {
          try {
            val pkt = DatagramPacket(buf, buf.size)
            s.receive(pkt)
            val text = String(pkt.data, 0, pkt.length, Charsets.UTF_8)
            val msg = try {
              JSONObject(text)
            } catch (_: Exception) {
              continue
            }
            if (msg.optString("t") != "qt-discover-v1") continue

            val host = msg.optString("host", "desktop")
            val port = msg.optInt("tcp_port", StreamTransport.DEFAULT_PORT)
            val ip = pkt.address.hostAddress ?: continue

            // Remember the desktop so the phone can connect back.
            if (respondEnabled) {
              onDesktopFound(ip, port, host)
            }

            val reply = JSONObject().apply {
              put("t", "qt-advertise-v1")
              put("device", android.os.Build.MANUFACTURER.uppercase() + " " + android.os.Build.MODEL)
              put("tcp_port", StreamTransport.DEFAULT_PORT)
              put("app", "1.0.0")
              put("paired", pairing.allDesktopIds().isNotEmpty())
            }.toString().toByteArray(Charsets.UTF_8)
            s.send(DatagramPacket(reply, reply.size, InetAddress.getByName(ip), pkt.port))
          } catch (_: SocketTimeoutException) {
          } catch (e: Exception) {
            if (running.get()) Log.w(TAG, "udp loop: ${e.message}")
          }
        }
      } catch (e: Exception) {
        Log.e(TAG, "UDP responder failed: ${e.message}")
      }
    }.apply { name = "qtw-udp"; start() }
  }

  // ------------------------------------------------------------ NSD (mDNS)

  private val registrationListener = object : NsdManager.RegistrationListener {
    override fun onServiceRegistered(info: NsdServiceInfo) {
      Log.i(TAG, "NSD registered: ${info.serviceName}")
    }

    override fun onRegistrationFailed(info: NsdServiceInfo, errorCode: Int) {
      Log.w(TAG, "NSD registration failed: $errorCode")
    }

    override fun onServiceUnregistered(info: NsdServiceInfo) {}
    override fun onUnregistrationFailed(info: NsdServiceInfo, errorCode: Int) {}
  }

  private fun registerNsd() {
    try {
      val nsd = context.getSystemService(Context.NSD_SERVICE) as NsdManager
      nsdManager = nsd
      val info = NsdServiceInfo().apply {
        serviceName = android.os.Build.MODEL
        serviceType = NSD_TYPE
        port = StreamTransport.DEFAULT_PORT
        if (android.os.Build.VERSION.SDK_INT >= 21) {
          // TXT metadata is optional (API 21+); discovery works without it.
          setAttribute("v", "1")
          setAttribute("app", "1.0.0")
          setAttribute("model", android.os.Build.MODEL)
        }
      }
      nsd.registerService(info, NsdManager.PROTOCOL_DNS_SD, registrationListener)
    } catch (e: Exception) {
      Log.w(TAG, "NSD unavailable: ${e.message}")
    }
  }
}
