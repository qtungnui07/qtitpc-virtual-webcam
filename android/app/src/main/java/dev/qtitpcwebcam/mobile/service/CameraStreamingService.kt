package dev.qtitpcwebcam.mobile.service

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.IBinder
import android.util.Log
import dev.qtitpcwebcam.mobile.MainActivity
import dev.qtitpcwebcam.mobile.R
import dev.qtitpcwebcam.mobile.ServiceHolder
import dev.qtitpcwebcam.mobile.camera.CameraController
import dev.qtitpcwebcam.mobile.camera.VideoEncoder
import dev.qtitpcwebcam.mobile.network.DiscoveryResponder
import dev.qtitpcwebcam.mobile.network.PairingManager
import dev.qtitpcwebcam.mobile.network.StreamProfile
import dev.qtitpcwebcam.mobile.network.StreamTransport
import dev.qtitpcwebcam.mobile.network.TransportListener
import dev.qtitpcwebcam.mobile.network.profileByName
import org.json.JSONObject
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Foreground service owning the camera + encoder + transport. Streaming
 * starts only after an explicit user action (see aim.md §2.3).
 */
class CameraStreamingService : Service(), TransportListener {
  companion object {
    private const val TAG = "qtw.Service"
    const val CHANNEL_ID = "qtitpcwebcam_streaming"
    const val NOTIFICATION_ID = 1

    const val ACTION_START = "dev.qtitpcwebcam.action.START_STREAM"
    const val ACTION_STOP = "dev.qtitpcwebcam.action.STOP_STREAM"
    const val ACTION_SWITCH = "dev.qtitpcwebcam.action.SWITCH_CAMERA"
    const val ACTION_INIT = "dev.qtitpcwebcam.action.INIT"  // discovery+connection only
    const val EXTRA_PROFILE = "profile"
    const val EXTRA_FACING = "facing"

    /** Live state, read by the UI. */
    @Volatile var stateText: String = "Sẵn sàng"
    @Volatile var stateKey: String = "idle"
      private set
    @Volatile var statsText: String = ""
      private set
    @Volatile var pairingPrompt: PairingPrompt? = null
      private set
    /** null = undecided, true = approve, false = deny (set by the UI). */
    @Volatile var pairingDecision: Boolean? = null
    @Volatile var instanceActive = false
      private set

    val listeners = mutableListOf<() -> Unit>()

    // Transport callbacks arrive on the qtw-connect background thread; view
    // access is only legal on the main thread, so dispatch there.
    private val uiHandler = android.os.Handler(android.os.Looper.getMainLooper())

    fun notifyUi() {
      val snapshot = synchronized(listeners) { listeners.toList() }
      uiHandler.post { snapshot.forEach { it() } }
    }
  }

  data class PairingPrompt(val host: String, val pin: String)

  private lateinit var pairing: PairingManager
  private lateinit var transport: StreamTransport
  private lateinit var discovery: DiscoveryResponder
  private lateinit var camera: CameraController
  private lateinit var encoder: VideoEncoder

  private val starting = AtomicBoolean(false)
  @Volatile private var activeProfile: StreamProfile? = null
  @Volatile private var currentFacing = "back"
  private val statsLock = Any()
  private var sentBytesWindow = 0L
  private var sentFramesWindow = 0L
  private var lastWindowMs = 0L

  override fun onBind(intent: Intent?): IBinder? = null

  override fun onCreate() {
    super.onCreate()
    instanceActive = true
    ServiceHolder.instance = this
    pairing = PairingManager(this)
    transport = StreamTransport(pairing, this)
    discovery = DiscoveryResponder(this, pairing) { ip, port, host ->
      Log.i(TAG, "desktop discovered: $host $ip:$port")
      transport.setDesktop(ip, port, host)
    }
    encoder = VideoEncoder { annexb, keyframe, config, fps ->
      noteSent(annexb.size)
      transport.sendVideo(annexb, keyframe, config, fps)
    }
    camera = CameraController(this)
    transport.setStatsProvider { fps, kbps, dropped, encMs, battery ->
      synchronized(statsLock) {
        statsText = "FPS %.1f • %.0f kbps • enc %.1f ms • drop %d%s".format(
          fps, kbps, encMs, dropped, if (battery >= 0) " • pin %d%%".format(battery) else "",
        )
      }
      notifyUi()
    }
    transport.start()
    discovery.start()
    Log.i(TAG, "service created")
  }

  override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
    when (intent?.action) {
      ACTION_START -> {
        val profile = profileByName(intent.getStringExtra(EXTRA_PROFILE) ?: "standard")
        startForegroundIfNeeded()
        startStreaming(profile)
      }
      ACTION_STOP -> stopStreaming()
      ACTION_SWITCH -> switchCamera(intent.getStringExtra(EXTRA_FACING) ?: if (currentFacing == "back") "front" else "back")
      ACTION_INIT -> startForegroundIfNeeded()
      null -> Unit
    }
    return START_STICKY
  }

  override fun onDestroy() {
    stopStreamingInternal()
    transport.stop()
    discovery.stop()
    instanceActive = false
    ServiceHolder.instance = null
    super.onDestroy()
  }

  // ------------------------------------------------------------ streaming

  fun startStreaming(profile: StreamProfile) {
    if (starting.getAndSet(true)) return
    try {
      stopStreamingInternal()  // safe when idle; releases any previous session
      updateState("starting", "Khởi động encoder ${profile.width}x${profile.height}…")
      encoder.start(profile, profile.bitrateKbps, 2)
      camera.start(profile, encoder, currentFacing, object : CameraController.Listener {
        override fun onCameraInterrupted(reason: String) {
          Log.w(TAG, "camera interrupted: $reason")
          transport.reportCameraInterrupted(reason)
          updateState("interrupted", "Camera bị gián đoạn ($reason)")
          stopStreamingInternal()
        }

        override fun onCameraOpened(facing: String) {
          updateState("streaming", "Đang stream ${profile.width}x${profile.height}@${profile.fps} (camera ${if (facing == "front") "trước" else "sau"})")
          activeProfile = profile
          transport.requestStreaming(profile)
        }
      })
    } catch (e: Exception) {
      Log.e(TAG, "startStreaming failed: ${e.message}")
      updateState("error", "Lỗi: ${e.message}")
      stopStreamingInternal()
    } finally {
      starting.set(false)
    }
  }

  fun stopStreaming() {
    transport.requestStopStreaming()
    stopStreamingInternal()
    updateState("idle", "Đã dừng stream")
    if (Build.VERSION.SDK_INT >= 24) {
      stopForeground(STOP_FOREGROUND_REMOVE)
    } else {
      @Suppress("DEPRECATION")
      stopForeground(true)
    }
    stopSelf()
  }

  private fun stopStreamingInternal() {
    try {
      camera.stop()
    } catch (_: Exception) {
    }
    try {
      encoder.stop()
    } catch (_: Exception) {
    }
    activeProfile = null
  }

  private fun switchCamera(facing: String) {
    val profile = activeProfile ?: return
    currentFacing = facing
    try {
      encoder.stop()
      camera.stop()
      encoder.start(profile, profile.bitrateKbps, 2)
      camera.start(profile, encoder, facing, object : CameraController.Listener {
        override fun onCameraInterrupted(reason: String) {
          updateState("interrupted", "Camera bị gián đoạn ($reason)")
        }

        override fun onCameraOpened(facing: String) {
          updateState("streaming", "Đang stream (camera ${if (facing == "front") "trước" else "sau"})")
        }
      })
    } catch (e: Exception) {
      Log.e(TAG, "switchCamera failed: ${e.message}")
      updateState("error", "Lỗi đổi camera: ${e.message}")
    }
  }

  private fun noteSent(bytes: Int) {
    synchronized(statsLock) {
      sentBytesWindow += bytes
      sentFramesWindow++
      val now = System.currentTimeMillis()
      if (lastWindowMs == 0L) lastWindowMs = now
      if (now - lastWindowMs >= 2000) {
        val fps = sentFramesWindow * 1000.0 / (now - lastWindowMs)
        val kbps = sentBytesWindow * 8.0 / (now - lastWindowMs)
        transport.reportStats(kotlin.math.round(fps * 10) / 10, kotlin.math.round(kbps), 0, 0.0, batteryPercent())
        sentBytesWindow = 0
        sentFramesWindow = 0
        lastWindowMs = now
      }
    }
  }

  private fun batteryPercent(): Int {
    // BATTERY_PROPERTY_CAPACITY exists from API 21 only.
    if (Build.VERSION.SDK_INT < 21) return -1
    return try {
      val bm = getSystemService(Context.BATTERY_SERVICE) as android.os.BatteryManager
      bm.getIntProperty(android.os.BatteryManager.BATTERY_PROPERTY_CAPACITY)
    } catch (_: Exception) {
      -1
    }
  }

  // ------------------------------------------------------------ notification

  private fun startForegroundIfNeeded() {
    val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
    if (Build.VERSION.SDK_INT >= 26) {
      val channel = NotificationChannel(CHANNEL_ID, getString(R.string.notif_channel_name),
                                        NotificationManager.IMPORTANCE_LOW)
      nm.createNotificationChannel(channel)
    }
    // FLAG_IMMUTABLE exists from API 23; older platforms use update-current only.
    val piFlags = if (Build.VERSION.SDK_INT >= 23) {
      PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
    } else {
      PendingIntent.FLAG_UPDATE_CURRENT
    }
    val contentIntent = PendingIntent.getActivity(
      this, 0, Intent(this, MainActivity::class.java),
      piFlags,
    )
    val stopIntent = PendingIntent.getService(
      this, 1, Intent(this, CameraStreamingService::class.java).setAction(ACTION_STOP),
      piFlags,
    )
    val text = getString(R.string.notif_waiting)
    val n: Notification = if (Build.VERSION.SDK_INT >= 26) {
      Notification.Builder(this, CHANNEL_ID)
        .setSmallIcon(android.R.drawable.ic_menu_camera)
        .setContentTitle(getString(R.string.app_name))
        .setContentText(text)
        .setContentIntent(contentIntent)
        .addAction(android.R.drawable.ic_media_pause, getString(R.string.btn_stop), stopIntent)
        .setOngoing(true)
        .build()
    } else {
      @Suppress("DEPRECATION")
      Notification.Builder(this)
        .setSmallIcon(android.R.drawable.ic_menu_camera)
        .setContentTitle(getString(R.string.app_name))
        .setContentText(text)
        .setContentIntent(contentIntent)
        .setOngoing(true)
        .build()
    }
    if (Build.VERSION.SDK_INT >= 29) {
      startForeground(NOTIFICATION_ID, n, android.content.pm.ServiceInfo.FOREGROUND_SERVICE_TYPE_CAMERA)
    } else {
      startForeground(NOTIFICATION_ID, n)
    }
  }

  fun updateNotification(text: String) {
    val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
    val n: Notification = if (Build.VERSION.SDK_INT >= 26) {
      Notification.Builder(this, CHANNEL_ID)
        .setSmallIcon(android.R.drawable.ic_menu_camera)
        .setContentTitle(getString(R.string.app_name))
        .setContentText(text)
        .setOngoing(true)
        .build()
    } else {
      @Suppress("DEPRECATION")
      Notification.Builder(this)
        .setSmallIcon(android.R.drawable.ic_menu_camera)
        .setContentTitle(getString(R.string.app_name))
        .setContentText(text)
        .setOngoing(true)
        .build()
    }
    try {
      nm.notify(NOTIFICATION_ID, n)
    } catch (_: Exception) {
    }
  }

  // ------------------------------------------------------------ TransportListener

  private fun updateState(key: String, text: String) {
    stateKey = key
    stateText = text
    if (key == "streaming" || key == "connected" || key == "paired" || key == "starting") {
      startForegroundIfNeeded()
      updateNotification(text)
    }
    notifyUi()
  }

  override fun onStateChange(state: String, detail: String) {
    updateState(state, detail)
  }

  override fun onPairingRequest(hostName: String, pin: String): Boolean {
    // A stale decision must never auto-approve a later pairing: consume the
    // decision exactly once, then reset it to null.
    pairingDecision = null
    pairingPrompt = PairingPrompt(hostName, pin)
    notifyUi()
    startForegroundIfNeeded()
    updateNotification("Ghép đôi với $hostName — PIN: $pin")
    // The user decides on the main screen (or the black screen exit overlay);
    // wait up to 60 s for a decision.
    val deadline = System.currentTimeMillis() + 60_000
    return try {
      while (System.currentTimeMillis() < deadline) {
        val decision = pairingDecision
        if (decision != null) {
          pairingDecision = null // consumed — do not leak into the next pairing
          pairingPrompt = null
          notifyUi()
          return decision
        }
        Thread.sleep(250)
      }
      pairingPrompt = null
      pairingDecision = null // late tap must not approve a future pairing
      notifyUi()
      false
    } catch (_: InterruptedException) {
      pairingPrompt = null
      pairingDecision = null
      false
    }
  }

  fun answerPairing(approve: Boolean) {
    CameraStreamingService.pairingDecision = approve
  }

  override fun onPairingResult(ok: Boolean, reused: Boolean) {
    Log.i(TAG, "pairing result ok=$ok reused=$reused")
    notifyUi()
  }

  override fun onControl(msg: JSONObject) {
    when (msg.optString("t")) {
      // The desktop explicitly requested streaming (after the user pressed
      // Connect and pairing succeeded) — that counts as the user action.
      "start_stream" -> {
        val profile = profileByName(msg.optString("profile", "standard"))
        val requested = StreamProfile(
          profile.name,
          msg.optInt("width", profile.width),
          msg.optInt("height", profile.height),
          msg.optInt("fps", profile.fps),
          msg.optInt("bitrate_kbps", profile.bitrateKbps),
        )
        startForegroundIfNeeded()
        startStreaming(requested)
      }
      "stream_started" -> updateState("streaming", "Stream đang chạy: ${msg.optInt("width")}x${msg.optInt("height")}@${msg.optInt("fps")}")
      "stream_rejected" -> updateState("rejected", "Máy tính từ chối: ${msg.optString("msg")}")
      "stop_stream" -> stopStreamingInternal()
      "stream_stopped" -> Unit
    }
    notifyUi()
  }

  override fun onDesktopAddress(ip: String, port: Int, host: String) {}
}
