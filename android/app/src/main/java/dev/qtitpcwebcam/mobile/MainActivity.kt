package dev.qtitpcwebcam.mobile

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.view.View
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import dev.qtitpcwebcam.mobile.network.PROFILES
import dev.qtitpcwebcam.mobile.network.profileByName
import dev.qtitpcwebcam.mobile.service.CameraStreamingService

class MainActivity : android.app.Activity() {
  private lateinit var statusLine: TextView
  private lateinit var detailLine: TextView
  private lateinit var statsLine: TextView
  private lateinit var subtitle: TextView
  private lateinit var profileSpinner: Spinner
  private lateinit var btnToggle: Button
  private lateinit var btnSwitch: Button
  private lateinit var btnBlack: Button
  private lateinit var pairingBox: android.view.View
  private lateinit var pairingText: TextView
  private lateinit var pairingPin: TextView
  private lateinit var btnPairAllow: Button
  private lateinit var btnPairDeny: Button
  private lateinit var ipNote: TextView

  private val uiRefresh = { refreshUi() }

  private fun isStreamingState(): Boolean =
    CameraStreamingService.stateKey in setOf("streaming", "starting")

  override fun onCreate(savedInstanceState: Bundle?) {
    super.onCreate(savedInstanceState)
    setContentView(R.layout.activity_main)

    statusLine = findViewById(R.id.status_line)
    detailLine = findViewById(R.id.detail_line)
    statsLine = findViewById(R.id.stats_line)
    subtitle = findViewById(R.id.subtitle)
    profileSpinner = findViewById(R.id.profile_spinner)
    btnToggle = findViewById(R.id.btn_toggle)
    btnSwitch = findViewById(R.id.btn_switch)
    btnBlack = findViewById(R.id.btn_black)
    pairingBox = findViewById(R.id.pairing_box)
    pairingText = findViewById(R.id.pairing_text)
    pairingPin = findViewById(R.id.pairing_pin)
    btnPairAllow = findViewById(R.id.btn_pair_allow)
    btnPairDeny = findViewById(R.id.btn_pair_deny)
    ipNote = findViewById(R.id.ip_note)

    btnPairAllow.setOnClickListener {
      ServiceHolder.instance?.answerPairing(true)
      CameraStreamingService.notifyUi()
    }
    btnPairDeny.setOnClickListener {
      ServiceHolder.instance?.answerPairing(false)
      CameraStreamingService.notifyUi()
    }

    val adapter = ArrayAdapter(
      this, android.R.layout.simple_spinner_item,
      PROFILES.map { "${it.name} — ${it.width}×${it.height}@${it.fps}" },
    )
    adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item)
    profileSpinner.adapter = adapter
    profileSpinner.setSelection(PROFILES.indexOfFirst { it.name == "standard" }.coerceAtLeast(0))

    btnToggle.setOnClickListener {
      if (isStreamingState()) {
        sendToService(CameraStreamingService.ACTION_STOP, null)
      } else {
        sendToService(CameraStreamingService.ACTION_START, profileSpinner.selectedItemId.toInt())
      }
    }
    btnSwitch.setOnClickListener {
      sendToService(CameraStreamingService.ACTION_SWITCH, null)
    }
    btnBlack.setOnClickListener { openStealth() }

    requestPermissionsIfNeeded()
  }

  override fun onResume() {
    super.onResume()
    // Keep the service alive for discovery + connection management; the
    // camera only starts after an explicit user action (button or desktop
    // start_stream after approved pairing).
    if (!CameraStreamingService.instanceActive) {
      val intent = Intent(this, CameraStreamingService::class.java)
        .setAction(CameraStreamingService.ACTION_INIT)
      startService(intent)
    }
    synchronized(CameraStreamingService.listeners) {
      CameraStreamingService.listeners.add(uiRefresh)
    }
    refreshUi()
  }

  override fun onPause() {
    synchronized(CameraStreamingService.listeners) {
      CameraStreamingService.listeners.remove(uiRefresh)
    }
    super.onPause()
  }

  private fun requestPermissionsIfNeeded() {
    // Runtime permissions exist from API 23; below, permissions are granted at
    // install time and checkSelfPermission would crash.
    if (Build.VERSION.SDK_INT < 23) return
    val needed = mutableListOf<String>()
    if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
      needed.add(Manifest.permission.CAMERA)
    }
    if (Build.VERSION.SDK_INT >= 33 &&
      checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
    ) {
      needed.add(Manifest.permission.POST_NOTIFICATIONS)
    }
    if (needed.isNotEmpty()) {
      requestPermissions(needed.toTypedArray(), 1)
    }
  }

  private fun sendToService(action: String, spinnerIndex: Int?) {
    val intent = Intent(this, CameraStreamingService::class.java).setAction(action)
    if (action == CameraStreamingService.ACTION_START) {
      val idx = spinnerIndex ?: profileSpinner.selectedItemPosition
      intent.putExtra(CameraStreamingService.EXTRA_PROFILE, PROFILES[idx].name)
    }
    if (Build.VERSION.SDK_INT >= 26) {
      startForegroundService(intent)
    } else {
      startService(intent)
    }
  }

  private fun openStealth() {
    if (!isStreamingState()) {
      Toast.makeText(this, "Cần đang stream mới dùng Stealth Screen", Toast.LENGTH_SHORT).show()
      return
    }
    startActivity(Intent(this, dev.qtitpcwebcam.mobile.ui.BlackScreenActivity::class.java))
  }

  private fun refreshUi() {
    val device = "${Build.MANUFACTURER.uppercase()} ${Build.MODEL}"
    val ip = localIpv4()
    subtitle.text = "$device • IP: $ip • chờ máy tính trên cùng Wi-Fi"

    statusLine.text = when (CameraStreamingService.stateKey) {
      "streaming" -> "● Đang stream"
      "starting" -> "… Đang khởi động"
      "connected" -> "● Máy tính đã kết nối"
      "paired" -> "● Đã ghép đôi"
      "pairing" -> "⇄ Đang ghép đôi"
      "pairing_request" -> "❓ Máy tính muốn ghép đôi — chạm CHO PHÉP bên dưới"
      "connecting" -> "… Đang kết nối máy tính"
      "reconnecting" -> "⟳ Tự động kết nối lại"
      "interrupted" -> "! Camera bị gián đoạn"
      "rejected" -> "! Từ chối ghép đôi"
      "error" -> "! Lỗi"
      else -> "○ Sẵn sàng"
    }
    detailLine.text = CameraStreamingService.stateText
    statsLine.text = CameraStreamingService.statsText

    btnToggle.text = if (isStreamingState()) getString(R.string.btn_stop) else getString(R.string.btn_start)
    btnBlack.isEnabled = isStreamingState()

    val prompt = CameraStreamingService.pairingPrompt
    if (prompt != null && CameraStreamingService.pairingDecision == null) {
      pairingBox.visibility = View.VISIBLE
      pairingText.text = "Máy tính \"$prompt.host\" muốn ghép đôi.\nNhập mã PIN này trên máy tính:"
      pairingPin.text = prompt.pin
      btnToggle.isEnabled = false
      btnSwitch.isEnabled = false
    } else {
      pairingBox.visibility = View.GONE
      if (!isStreamingState()) {
        btnToggle.isEnabled = true
        btnSwitch.isEnabled = true
      }
    }

    ipNote.text = "Nhập IP: $ip trên qtitpcwebcam Desktop nếu discovery không tự tìm thấy.\n" +
      "Không cần Internet — chỉ cần cùng mạng Wi-Fi."
  }

  private fun localIpv4(): String {
    return try {
      val en = java.net.NetworkInterface.getNetworkInterfaces()
      while (en.hasMoreElements()) {
        val ni = en.nextElement()
        if (!ni.isUp || ni.isLoopback) continue
        for (addr in ni.inetAddresses) {
          if (!addr.isLoopbackAddress && addr is java.net.Inet4Address) {
            return addr.hostAddress ?: "?"
          }
        }
      }
      "?"
    } catch (_: Exception) {
      "?"
    }
  }
}
