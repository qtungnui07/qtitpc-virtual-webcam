package dev.qtitpcwebcam.mobile.camera

import android.annotation.SuppressLint
import android.content.Context
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.util.Range
import android.view.Surface
import dev.qtitpcwebcam.mobile.network.StreamProfile

/**
 * Camera2 capture engine with NO preview surface: frames go straight into the
 * encoder input surface. Handles lens switching and interruption reporting.
 */
class CameraController(private val context: Context) {
  companion object {
    private const val TAG = "qtw.Camera"
  }

  interface Listener {
    fun onCameraInterrupted(reason: String)
    fun onCameraOpened(facing: String)
  }

  private val cameraManager = context.getSystemService(Context.CAMERA_SERVICE) as CameraManager
  private var cameraThread: HandlerThread? = null
  private var cameraHandler: Handler? = null
  private var device: CameraDevice? = null
  private var session: CameraCaptureSession? = null
  private var currentFacing = "back"
  private var encoderSurface: Surface? = null
  private var activeProfile: StreamProfile? = null
  @Volatile private var interrupted = false

  val isRunning: Boolean get() = device != null

  /** Profiles this device can actually capture+encode. */
  fun supportedProfiles(): List<StreamProfile> {
    val available = dev.qtitpcwebcam.mobile.network.PROFILES.filter { p ->
      cameraSupports(p.width, p.height) && encoderSupports(p.width, p.height, p.fps)
    }
    return if (available.isEmpty()) listOf(dev.qtitpcwebcam.mobile.network.PROFILES[0]) else available
  }

  private fun cameraSupports(w: Int, h: Int): Boolean {
    return try {
      for (id in cameraManager.cameraIdList) {
        val chars = cameraManager.getCameraCharacteristics(id)
        if (chars.get(CameraCharacteristics.LENS_FACING) != CameraCharacteristics.LENS_FACING_BACK) continue
        val configs = chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP) ?: continue
        for (cfg in configs.outputFormats) {
          for (sz in configs.getOutputSizes(cfg)) {
            if (sz.width == w && sz.height == h) return true
          }
        }
      }
      false
    } catch (e: Exception) {
      Log.w(TAG, "cameraSupports probe failed: ${e.message}")
      w <= 1280 && h <= 720
    }
  }

  private fun encoderSupports(w: Int, h: Int, fps: Int): Boolean {
    return try {
      val list = MediaCodecList(MediaCodecList.REGULAR_CODECS)
      for (info in list.codecInfos) {
        if (!info.isEncoder) continue
        val caps = info.getCapabilitiesForType("video/avc")
        val vc = caps.videoCapabilities ?: continue
        if (vc.isSizeSupported(w, h)) return true
      }
      w <= 1280 && h <= 720 && fps <= 30
    } catch (e: Exception) {
      w <= 1280 && h <= 720 && fps <= 30
    }
  }

  @SuppressLint("MissingPermission")
  fun start(profile: StreamProfile, surface: Surface, facing: String = "back", listener: Listener) {
    stop()
    interrupted = false
    encoderSurface = surface
    activeProfile = profile
    currentFacing = facing

    cameraThread = HandlerThread("qtw-camera").apply { start() }
    cameraHandler = Handler(cameraThread!!.looper)

    val targetFacing = if (facing == "front") {
      CameraCharacteristics.LENS_FACING_FRONT
    } else {
      CameraCharacteristics.LENS_FACING_BACK
    }
    var cameraId: String? = null
    for (id in cameraManager.cameraIdList) {
      val chars = cameraManager.getCameraCharacteristics(id)
      if (chars.get(CameraCharacteristics.LENS_FACING) == targetFacing) {
        cameraId = id
        break
      }
    }
    val id = cameraId ?: throw IllegalStateException("no $facing camera found")

    cameraManager.openCamera(id, object : CameraDevice.StateCallback() {
      override fun onOpened(camera: CameraDevice) {
        device = camera
        createSession(camera, listener)
        listener.onCameraOpened(facing)
      }

      override fun onDisconnected(camera: CameraDevice) {
        Log.w(TAG, "camera disconnected")
        if (!interrupted) {
          interrupted = true
          listener.onCameraInterrupted("camera_disconnected")
        }
        try {
          camera.close()
        } catch (_: Exception) {
        }
        device = null
      }

      override fun onError(camera: CameraDevice, error: Int) {
        Log.e(TAG, "camera error $error")
        if (!interrupted) {
          interrupted = true
          listener.onCameraInterrupted("error")
        }
        try {
          camera.close()
        } catch (_: Exception) {
        }
        device = null
      }
    }, cameraHandler)
  }

  @SuppressLint("MissingPermission")
  private fun createSession(camera: CameraDevice, listener: Listener) {
    val surface = encoderSurface ?: return
    val profile = activeProfile ?: return
    try {
      camera.createCaptureSession(listOf(surface), object : CameraCaptureSession.StateCallback() {
        override fun onConfigured(s: CameraCaptureSession) {
          if (device !== camera) return
          session = s
          try {
            val request = camera.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply {
              addTarget(surface)
              set(CaptureRequest.CONTROL_MODE, CameraCharacteristics.CONTROL_MODE_AUTO)
              set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
              setFpsRange(profile.fps)
            }
            s.setRepeatingRequest(request.build(), null, cameraHandler)
            Log.i(TAG, "repeating capture started ${profile.width}x${profile.height}@${profile.fps}")
          } catch (e: Exception) {
            Log.e(TAG, "setRepeatingRequest failed: ${e.message}")
            if (!interrupted) {
              interrupted = true
              listener.onCameraInterrupted("error")
            }
          }
        }

        override fun onConfigureFailed(s: CameraCaptureSession) {
          Log.e(TAG, "session configure failed")
          if (!interrupted) {
            interrupted = true
            listener.onCameraInterrupted("error")
          }
        }
      }, cameraHandler)
    } catch (e: Exception) {
      Log.e(TAG, "createCaptureSession failed: ${e.message}")
      listener.onCameraInterrupted("error")
    }
  }

  private fun CaptureRequest.Builder.setFpsRange(fps: Int) {
    try {
      val id = device?.id ?: return
      val chars = cameraManager.getCameraCharacteristics(id)
      val ranges = chars.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES)
      if (ranges != null) {
        val best = ranges.filter { it.upper >= fps }.minByOrNull { kotlin.math.abs(it.upper - fps) }
        if (best != null) {
          set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, Range(best.lower, best.upper))
          return
        }
      }
      set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, Range(fps, fps))
    } catch (_: Exception) {
    }
  }

  fun stop() {
    try {
      session?.close()
    } catch (_: Exception) {
    }
    session = null
    try {
      device?.close()
    } catch (_: Exception) {
    }
    device = null
    cameraThread?.quitSafely()
    cameraThread = null
    cameraHandler = null
  }
}
