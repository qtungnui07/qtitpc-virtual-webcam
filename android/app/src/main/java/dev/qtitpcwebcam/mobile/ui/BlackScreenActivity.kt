package dev.qtitpcwebcam.mobile.ui

import android.os.Bundle
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.TextView
import dev.qtitpcwebcam.mobile.R
import dev.qtitpcwebcam.mobile.service.CameraStreamingService

/**
 * Stealth Screen (aim.md §2.2): a fully black interface with minimum window
 * brightness, immersive mode, touch gestures ignored, while capture and
 * streaming keep running. Exit = long-press 3 s then tap the confirm button.
 * Power button, emergency controls, system security and Android privacy
 * indicators are untouched; no root is required.
 */
class BlackScreenActivity : android.app.Activity() {
  private lateinit var exitButton: Button
  private lateinit var hint: TextView
  private var longPressStartMs = 0L
  private val longPressDurationMs = 3000L

  override fun onCreate(savedInstanceState: Bundle?) {
    super.onCreate(savedInstanceState)
    setContentView(R.layout.activity_black)

    // Minimum brightness for THIS window only (system brightness untouched).
    window.attributes = window.attributes.apply {
      screenBrightness = WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_OFF
    }
    // Keep the CPU/camera session alive; keep screen on so capture continues.
    window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

    exitButton = findViewById(R.id.stealth_exit)
    hint = findViewById(R.id.stealth_hint)
    exitButton.setOnClickListener { finish() }
  }

  override fun onWindowFocusChanged(hasFocus: Boolean) {
    super.onWindowFocusChanged(hasFocus)
    if (hasFocus) hideSystemUi()
  }

  private fun hideSystemUi() {
    @Suppress("DEPRECATION")
    window.decorView.systemUiVisibility =
      View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or
      View.SYSTEM_UI_FLAG_FULLSCREEN or
      View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
      View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or
      View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION or
      View.SYSTEM_UI_FLAG_LAYOUT_STABLE
  }

  override fun onTouchEvent(event: MotionEvent): Boolean {
    // Ordinary gestures are ignored. A 3-second hold reveals the exit control.
    when (event.actionMasked) {
      MotionEvent.ACTION_DOWN -> {
        longPressStartMs = System.currentTimeMillis()
        hint.setTextColor(0x404040)
      }
      MotionEvent.ACTION_MOVE -> {
        if (longPressStartMs != 0L &&
          System.currentTimeMillis() - longPressStartMs >= longPressDurationMs
        ) {
          revealExit()
          longPressStartMs = 0L
        }
      }
      MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
        longPressStartMs = 0L
        if (exitButton.visibility != View.VISIBLE) {
          hint.setTextColor(0x202020)
        }
      }
    }
    return true // consume everything
  }

  private fun revealExit() {
    exitButton.visibility = View.VISIBLE
    hint.text = getString(R.string.stealth_exit_confirm)
    hint.setTextColor(0xFFAAAAAA.toInt())
    // Re-hide after 10 s if unused, restoring the black screen.
    exitButton.postDelayed({
      if (exitButton.visibility == View.VISIBLE && !isFinishing) {
        exitButton.visibility = View.GONE
        hint.text = getString(R.string.stealth_exit_hint)
        hint.setTextColor(0x202020)
      }
    }, 10_000)
  }

  override fun onStop() {
    super.onStop()
    CameraStreamingService.notifyUi()
  }
}
