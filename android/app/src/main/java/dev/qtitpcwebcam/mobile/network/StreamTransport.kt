package dev.qtitpcwebcam.mobile.network

import android.util.Log
import org.json.JSONObject
import java.io.DataInputStream
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.thread
import kotlin.concurrent.withLock

/** One negotiated stream profile (mirrors desktop kProfiles). */
data class StreamProfile(val name: String, val width: Int, val height: Int, val fps: Int, val bitrateKbps: Int) {
  override fun toString() = "$name ${width}x${height}@${fps}"
}

val PROFILES = listOf(
  StreamProfile("low", 640, 480, 30, 1500),
  StreamProfile("standard", 1280, 720, 30, 3000),
  StreamProfile("high", 1920, 1080, 30, 6000),
  StreamProfile("experimental", 1920, 1080, 60, 8000),
)

fun profileByName(name: String): StreamProfile = PROFILES.firstOrNull { it.name == name } ?: PROFILES[1]

/** Events surfaced to the service/UI layer. */
interface TransportListener {
  fun onStateChange(state: String, detail: String = "")
  /** Blocking pairing prompt: show host + PIN, return true when the user approves. */
  fun onPairingRequest(hostName: String, pin: String): Boolean
  fun onPairingResult(ok: Boolean, reused: Boolean)
  fun onControl(msg: JSONObject)
  fun onDesktopAddress(ip: String, port: Int, host: String)  // from UDP discovery
}

/**
 * TCP session with the Windows desktop. The phone is the TCP client; the
 * desktop listens on port 48011 (see protocol/streaming.md).
 */
class StreamTransport(
  private val pairing: PairingManager,
  private val listener: TransportListener,
) {
  companion object {
    private const val TAG = "qtw.Transport"
    const val DEFAULT_PORT = 48011
    private const val HEARTBEAT_MS = 2000L
    private const val IDLE_TIMEOUT_MS = 10_000L
  }

  val running = AtomicBoolean(false)
  private val wantStreaming = AtomicBoolean(false)
  private var socket: Socket? = null
  private var out: OutputStream? = null
  private var input: DataInputStream? = null
  private val crypto = SessionCrypto()
  private val sendLock = ReentrantLock()
  private var sendSeq = 0

  private var desktopIp: String? = null
  private var desktopPort = DEFAULT_PORT
  private var desktopId: String? = null
  private var desktopName: String? = null

  private class PendingPairing(val desktopId: String, val host: String, val salt: ByteArray, val key: ByteArray)
  @Volatile private var pendingPairing: PendingPairing? = null

  /** Desktop we answered with a reused pairing on the CURRENT session (stale-detection). */
  @Volatile private var reusedAttemptFor: String? = null

  private var encoderStatsListener: ((Double, Double, Int, Double, Int) -> Unit)? = null
  fun setStatsProvider(p: (fps: Double, kbps: Double, dropped: Int, encMs: Double, battery: Int) -> Unit) {
    encoderStatsListener = p
  }

  fun setDesktop(ip: String, port: Int, host: String) {
    desktopIp = ip
    desktopPort = if (port in 1..65535) port else DEFAULT_PORT
    desktopName = host
    listener.onDesktopAddress(ip, desktopPort, host)
  }

  fun start() {
    if (running.getAndSet(true)) return
    thread(name = "qtw-connect") { connectLoop() }
  }

  fun stop() {
    running.set(false)
    wantStreaming.set(false)
    closeSocket()
  }

  fun requestStreaming(profile: StreamProfile) {
    wantStreaming.set(true)
    pendingProfileField = profile
    sendControl {
      put("t", "start_stream")
      put("profile", profile.name)
      put("width", profile.width)
      put("height", profile.height)
      put("fps", profile.fps)
      put("bitrate_kbps", profile.bitrateKbps)
      put("keyframe_interval_s", 2)
    }
  }

  fun requestStopStreaming() {
    wantStreaming.set(false)
    sendControl { put("t", "stop_stream") }
  }

  fun switchCamera(facing: String) {
    sendControl {
      put("t", "switch_camera")
      put("facing", facing)
    }
  }

  fun requestKeyframe() {
    sendControl { put("t", "request_keyframe") }
  }

  fun reportCameraInterrupted(reason: String) {
    sendControl {
      put("t", "camera_interrupted")
      put("reason", reason)
    }
  }

  fun reportStats(fps: Double, kbps: Double, dropped: Int, encMs: Double, battery: Int) {
    if (!running.get()) return
    sendRawControl(JSONObject().apply {
      put("t", "stats")
      put("fps", fps)
      put("kbps", kbps)
      put("dropped", dropped)
      put("enc_ms", encMs)
      put("battery", battery)
    })
  }

  // ------------------------------------------------------------ video path

  @Volatile private var pendingProfileField: StreamProfile? = null

  /** Encoded access units from the encoder. Bounded queue, drops stale frames. */
  fun sendVideo(annexb: ByteArray, keyframe: Boolean, codecConfig: Boolean, fpsHint: Int) {
    if (!running.get() || !crypto.enabled) return
    val sock = socket ?: return
    if (!sock.isConnected || sock.isClosed) return
    sendLock.withLock {
      try {
        val payload = Proto.videoPayload(sendSeq, keyframe, codecConfig, fpsHint, annexb)
        var flags: Short = 0
        if (keyframe) flags = (flags.toInt() or Proto.FLAG_KEYFRAME.toInt()).toShort()
        if (codecConfig) flags = (flags.toInt() or Proto.FLAG_CODEC_CONFIG.toInt()).toShort()
        val seq = ++sendSeq
        val header = Proto.packHeader(Proto.TYPE_VIDEO, flags, seq, System.nanoTime() / 1000, payload.size, 0)
        val encrypted = crypto.encrypt(Proto.TYPE_VIDEO, payload, header)
        val finalHeader = Proto.packHeader(
          Proto.TYPE_VIDEO, (flags.toInt() or Proto.FLAG_ENCRYPTED.toInt()).toShort(),
          seq, headerTimestamp(), encrypted.size, Proto.crc32(encrypted),
        )
        out?.let { o ->
          o.write(finalHeader)
          o.write(encrypted)
          o.flush()
        }
      } catch (e: Exception) {
        Log.w(TAG, "sendVideo failed: ${e.message}")
        closeSocket()
      }
    }
  }

  private fun headerTimestamp(): Long = System.nanoTime() / 1000

  // ------------------------------------------------------------ control path

  private fun sendControl(build: JSONObject.() -> Unit): Boolean {
    if (!running.get()) return false
    val msg = JSONObject().apply(build)
    return sendRawControl(msg)
  }

  private fun sendRawControl(msg: JSONObject, encrypt: Boolean = true): Boolean {
    val sock = socket ?: return false
    if (sock.isClosed) return false
    sendLock.withLock {
      try {
        val payload = msg.toString().toByteArray(Charsets.UTF_8)
        val seq = ++sendSeq
        val ts = System.nanoTime() / 1000
        if (encrypt && crypto.enabled) {
          val header = Proto.packHeader(Proto.TYPE_CONTROL, 0, seq, ts, payload.size, 0)
          val encrypted = crypto.encrypt(Proto.TYPE_CONTROL, payload, header)
          val finalHeader = Proto.packHeader(
            Proto.TYPE_CONTROL, Proto.FLAG_ENCRYPTED,
            seq, ts, encrypted.size, Proto.crc32(encrypted),
          )
          out?.let { o ->
            o.write(finalHeader)
            o.write(encrypted)
            o.flush()
          }
        } else {
          val header = Proto.packHeader(Proto.TYPE_CONTROL, 0, seq, ts, payload.size, Proto.crc32(payload))
          out?.let { o ->
            o.write(header)
            o.write(payload)
            o.flush()
          }
        }
        return true
      } catch (e: Exception) {
        Log.w(TAG, "sendControl failed: ${e.message}")
        closeSocket()
        return false
      }
    }
  }

  fun sendPong(t0: Double, t1: Double) {
    sendRawControl(JSONObject().apply {
      put("t", "pong")
      put("t0_us", t0)
      put("t1_us", t1)
    })
  }

  // ------------------------------------------------------------ connect loop

  private fun closeSocket() {
    try {
      socket?.close()
    } catch (_: Exception) {
    }
    socket = null
    out = null
  }

  private fun connectLoop() {
    var backoff = 1000L
    while (running.get()) {
      val ip = desktopIp
      if (ip == null) {
        listener.onStateChange("waiting", "Chưa biết địa chỉ máy tính — đợi discovery…")
        Thread.sleep(1000)
        continue
      }
      try {
        listener.onStateChange("connecting", "Đang kết nối $ip:$desktopPort…")
        val s = Socket()
        s.tcpNoDelay = true
        s.connect(InetSocketAddress(ip, desktopPort), 5000)
        s.soTimeout = 10_000
        socket = s
        out = s.getOutputStream()
        input = DataInputStream(s.getInputStream())
        backoff = 1000
        onConnected(s)
      } catch (e: Exception) {
        if (!running.get()) break
        listener.onStateChange("reconnecting", "Mất kết nối — thử lại sau ${backoff / 1000}s (${e.message})")
        try {
          Thread.sleep(backoff)
        } catch (_: InterruptedException) {
        }
        backoff = (backoff * 2).coerceAtMost(10_000)
      }
    }
  }

  private fun onConnected(sock: Socket) {
    crypto.reset()
    reusedAttemptFor = null
    sendRawControl(JSONObject().apply {
      put("t", "hello")
      put("v", 1)
      put("proto", 1)
      put("app", "1.0.0")
      put("phone_id", pairing.phoneId)
      put("device", android.os.Build.MANUFACTURER.uppercase() + " " + android.os.Build.MODEL)
      put("android", android.os.Build.VERSION.RELEASE)
      put("paired", false)
    })
    listener.onStateChange("connected", "Đã kết nối — chờ ghép đôi/tiếp tục…")
    readLoop(sock)
  }

  // ------------------------------------------------------------ read loop

  private fun readLoop(sock: Socket) {
    val header = ByteArray(Proto.HEADER_SIZE)
    try {
      while (running.get() && !sock.isClosed) {
        readFully(sock, header)
        val h = Proto.unpackHeader(header) ?: throw IllegalStateException("bad header")
        val payload = ByteArray(h.payloadLen)
        if (h.payloadLen > 0) readFully(sock, payload)

        if (Proto.crc32(payload, 0, h.payloadLen) != h.crc) {
          throw IllegalStateException("CRC mismatch")
        }
        val plain: ByteArray = if (h.flags.toInt() and Proto.FLAG_ENCRYPTED.toInt() != 0) {
          crypto.decrypt(h.type, payload, header) ?: throw IllegalStateException("decrypt failed")
        } else {
          payload
        }

        when (h.type) {
          Proto.TYPE_CONTROL -> handleControl(String(plain, Charsets.UTF_8))
          Proto.TYPE_VIDEO -> Unit // desktop does not stream video in v1
          Proto.TYPE_HEARTBEAT -> Unit
        }
      }
    } catch (e: Exception) {
      if (running.get()) Log.w(TAG, "readLoop ended: ${e.message}")
    } finally {
      closeSocket()
      listener.onStateChange("disconnected", "Mất kết nối")
    }
  }

  private fun readFully(sock: Socket, buf: ByteArray) {
    val stream = input ?: throw IllegalStateException("no input")
    var got = 0
    while (got < buf.size) {
      val r = stream.read(buf, got, buf.size - got)
      if (r <= 0) throw IllegalStateException("EOF")
      got += r
    }
  }

  private fun handleControl(text: String) {
    val msg = try {
      JSONObject(text)
    } catch (e: Exception) {
      Log.w(TAG, "bad control json")
      return
    }
    when (msg.optString("t")) {
      "welcome" -> {
        desktopName = msg.optString("host", desktopName ?: "desktop")
      }
      "pairing_begin" -> {
        val id = msg.optString("desktop_id", "")
        if (id.isNotEmpty() && reusedAttemptFor == id) {
          // The desktop re-began pairing right after our reused announcement:
          // its own trusted record is gone. Forget ours and pair fresh.
          Log.w(TAG, "desktop lacks our stored key — forgetting stale trusted record")
          pairing.forget(id)
          reusedAttemptFor = null
        }
        handlePairingBegin(msg)
      }
      "pairing_ok" -> {
        val reused = msg.optBoolean("reused", false)
        // New pairing confirmed by the desktop's proof check — persist now.
        pendingPairing?.let { pending ->
          pairing.putTrusted(TrustedDesktop(pending.desktopId, pending.host, pending.salt, pending.key))
          pendingPairing = null
        }
        listener.onPairingResult(true, reused)
        listener.onStateChange("paired", "Đã ghép đôi${if (reused) " (tái sử dụng)" else ""}")
        if (wantStreaming.get()) {
          pendingProfileField?.let { requestStreaming(it) }
        }
      }
      "pairing_failed" -> {
        // Wrong PIN typed on the desktop. The desktop keeps the salt+proof and
        // may verify again; our key stays installed (it was derived from the
        // correct PIN, so packets stay valid once the desktop succeeds).
        listener.onPairingResult(false, false)
        listener.onStateChange("pairing", "Mã PIN sai trên máy tính — thử nhập lại")
      }
      "ping" -> {
        sendPong(msg.optDouble("t0_us", 0.0), System.nanoTime() / 1000.0)
      }
      "stream_started" -> listener.onControl(msg)
      "stream_rejected" -> listener.onControl(msg)
      "stop_stream" -> listener.onControl(msg)
      "stats" -> Unit
      "bye" -> closeSocket()
    }
  }

  private fun handlePairingBegin(msg: JSONObject) {
    val id = msg.optString("desktop_id", "")
    val host = msg.optString("host", "Máy tính")
    desktopId = id
    desktopName = host

    val trusted = if (id.isNotEmpty()) pairing.getTrusted(id) else null
    if (trusted != null) {
      // Trusted reconnect: install the stored key and announce it PLAINTEXT —
      // the message carries no secrets, and a desktop whose own record was
      // lost can still read it and re-initiate PIN pairing (see streaming.md).
      crypto.installKey(trusted.sessionKey)
      reusedAttemptFor = id
      sendRawControl(JSONObject().apply {
        put("t", "pairing_ok")
        put("reused", true)
      }, encrypt = false)
      listener.onPairingResult(true, true)
      listener.onStateChange("paired", "Tái kết nối máy tính đáng tin cậy: ${trusted.hostName}")
      if (wantStreaming.get()) {
        pendingProfileField?.let { requestStreaming(it) }
      }
      return
    }

    // New pairing: generate PIN + salt, ask the user, prove PIN knowledge.
    // Always start plaintext: a previous failed attempt on this session must
    // not encrypt the salt (the desktop has no key for it yet).
    crypto.reset()
    val salt = PairingCrypto.randomBytes(16)
    val pin = String.format(
      "%06d",
      (PairingCrypto.randomBytes(3).let {
        ((it[0].toInt() and 0xFF) shl 16) or ((it[1].toInt() and 0xFF) shl 8) or (it[2].toInt() and 0xFF)
      } % 1_000_000).coerceIn(0, 999_999),
    )
    val key = PairingCrypto.deriveKey(pin, salt)

    listener.onStateChange("pairing_request", "Máy tính \"$host\" muốn ghép đôi — duyệt trên màn hình")
    // Wait for the user's decision on a dedicated thread: the read loop must
    // keep answering heartbeats while the user is approving/typing, otherwise
    // the desktop idle-times-out mid-pairing and the PIN can never succeed.
    kotlin.concurrent.thread(name = "qtw-pairing-wait") {
      val approved = listener.onPairingRequest(host, pin) // blocks on the user's decision
      if (!running.get()) return@thread
      if (approved) {
        sendRawControl(JSONObject().apply {
          put("t", "pairing_salt")
          put("salt_b64", PairingCrypto.b64encode(salt))
          put("proof_b64", PairingCrypto.b64encode(PairingCrypto.proof(key)))
        }, encrypt = false)
        crypto.installKey(key)
        if (id.isNotEmpty()) {
          pendingPairing = PendingPairing(id, host, salt, key)
        }
        listener.onStateChange("pairing", "Ghép đôi — nhập mã PIN trên máy tính")
      } else {
        listener.onStateChange("rejected", "Từ chối ghép đôi với $host")
        closeSocket()
      }
    }
  }
}
