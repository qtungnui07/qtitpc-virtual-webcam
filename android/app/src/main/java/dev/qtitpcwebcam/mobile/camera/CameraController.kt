package dev.qtitpcwebcam.mobile.camera

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.ImageFormat
import android.graphics.SurfaceTexture
import android.hardware.Camera
import android.hardware.camera2.CameraCaptureSession
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraDevice
import android.hardware.camera2.CameraManager
import android.hardware.camera2.CaptureRequest
import android.media.MediaCodecList
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.util.Range
import android.view.Surface
import android.annotation.TargetApi
import dev.qtitpcwebcam.mobile.network.StreamProfile

/**
 * Capture engine with NO preview surface. Two paths:
 *  - API 21+: Camera2 renders straight into the encoder input surface.
 *  - API 19-20 (Android 4.x, no Camera2): Camera1 NV21 preview frames fed to
 *    the encoder in buffer mode via [VideoEncoder.offerNv21Frame]; a dummy
 *    SurfaceTexture keeps callbacks flowing without any GL work.
 * Handles lens switching and interruption reporting on both paths.
 */
class CameraController(private val context: Context) {
  companion object {
    private const val TAG = "qtw.Camera"
  }

  interface Listener {
    fun onCameraInterrupted(reason: String)
    fun onCameraOpened(facing: String)
  }

  private val cameraManager: CameraManager? =
    if (Build.VERSION.SDK_INT >= 21) context.getSystemService(Context.CAMERA_SERVICE) as CameraManager
    else null
  private var cameraThread: HandlerThread? = null
  private var cameraHandler: Handler? = null
  private var device: CameraDevice? = null
  private var legacyCamera: Camera? = null
  private var session: CameraCaptureSession? = null
  private var currentFacing = "back"
  private var encoderSurface: Surface? = null
  private var activeProfile: StreamProfile? = null
  @Volatile private var interrupted = false

  val isRunning: Boolean get() = device != null || legacyCamera != null

  /** Profiles this device can actually capture+encode. */
  fun supportedProfiles(): List<StreamProfile> {
    val available = dev.qtitpcwebcam.mobile.network.PROFILES.filter { p ->
      val cameraOk = if (Build.VERSION.SDK_INT >= 21) {
        cameraSupports(p.width, p.height)
      } else {
        cameraSupportsLegacy(p.width, p.height)
      }
      cameraOk && encoderSupports(p.width, p.height, p.fps)
    }
    return if (available.isEmpty()) listOf(dev.qtitpcwebcam.mobile.network.PROFILES[0]) else available
  }

  // ------------------------------------------------------------ probes

  @TargetApi(21)
  private fun cameraSupports(w: Int, h: Int): Boolean {
    val manager = cameraManager ?: return false
    return try {
      for (id in manager.cameraIdList) {
        val chars = manager.getCameraCharacteristics(id)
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

  /** Camera1 has no characteristics API — probe supported preview sizes by a quick open. */
  private fun cameraSupportsLegacy(w: Int, h: Int): Boolean {
    return try {
      var cam: Camera? = null
      try {
        cam = Camera.open(0)
        val p = cam.parameters
        p.supportedPreviewSizes?.any { it.width == w && it.height == h } ?: (w <= 1280 && h <= 720)
      } finally {
        try {
          cam?.release()
        } catch (_: Exception) {
        }
      }
    } catch (e: Exception) {
      Log.w(TAG, "cameraSupportsLegacy probe failed: ${e.message}")
      w <= 1280 && h <= 720
    }
  }

  @TargetApi(21)
  private fun encoderSupports21(w: Int, h: Int, fps: Int): Boolean {
    return try {
      val list = MediaCodecList(MediaCodecList.REGULAR_CODECS)
      for (info in list.codecInfos) {
        if (!info.isEncoder) continue
        try {
          val caps = info.getCapabilitiesForType("video/avc")
          val vc = caps.videoCapabilities ?: continue
          if (vc.isSizeSupported(w, h)) return true
        } catch (_: Exception) {
        }
      }
      w <= 1280 && h <= 720 && fps <= 30
    } catch (e: Exception) {
      w <= 1280 && h <= 720 && fps <= 30
    }
  }

  private fun encoderSupports(w: Int, h: Int, fps: Int): Boolean {
    return if (Build.VERSION.SDK_INT >= 21) {
      encoderSupports21(w, h, fps)
    } else {
      // Android 4.x: no codec-enumeration APIs — probe by trial configure.
      try {
        VideoEncoder.probeBufferEncoder(w, h) != null || (w <= 640 && h <= 480 && fps <= 30)
      } catch (_: Exception) {
        w <= 640 && h <= 480 && fps <= 30
      }
    }
  }

  // ------------------------------------------------------------ start / stop

  @SuppressLint("MissingPermission")
  fun start(profile: StreamProfile, encoder: VideoEncoder, facing: String = "back", listener: Listener) {
    stop()
    interrupted = false
    activeProfile = profile
    currentFacing = facing

    cameraThread = HandlerThread("qtw-camera").apply { start() }
    cameraHandler = Handler(cameraThread!!.looper)

    if (Build.VERSION.SDK_INT >= 21) {
      startCamera2(profile, encoder, facing, listener)
    } else {
      startLegacy(profile, encoder, facing, listener)
    }
  }

  // ------------------------------------------------------------ Camera2 path (API 21+)

  @TargetApi(21)
  @SuppressLint("MissingPermission")
  private fun startCamera2(profile: StreamProfile, encoder: VideoEncoder, facing: String, listener: Listener) {
    val manager = cameraManager ?: return
    encoderSurface = encoder.surface()

    val targetFacing = if (facing == "front") {
      CameraCharacteristics.LENS_FACING_FRONT
    } else {
      CameraCharacteristics.LENS_FACING_BACK
    }
    var cameraId: String? = null
    for (id in manager.cameraIdList) {
      val chars = manager.getCameraCharacteristics(id)
      if (chars.get(CameraCharacteristics.LENS_FACING) == targetFacing) {
        cameraId = id
        break
      }
    }
    val id = cameraId ?: throw IllegalStateException("no $facing camera found")

    manager.openCamera(id, object : CameraDevice.StateCallback() {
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

  @TargetApi(21)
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

  @TargetApi(21)
  private fun CaptureRequest.Builder.setFpsRange(fps: Int) {
    try {
      val manager = cameraManager ?: return
      val id = device?.id ?: return
      val chars = manager.getCameraCharacteristics(id)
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

  // ------------------------------------------------------------ Camera1 path (API 19-20)

  /** Opened on the camera thread so preview callbacks arrive off the main thread. */
  private fun startLegacy(profile: StreamProfile, encoder: VideoEncoder, facing: String, listener: Listener) {
    val handler = cameraHandler ?: return
    encoderSurface = null
    handler.post {
      var cam: Camera? = null
      try {
        val targetFacing = if (facing == "front") {
          Camera.CameraInfo.CAMERA_FACING_FRONT
        } else {
          Camera.CameraInfo.CAMERA_FACING_BACK
        }
        var id = -1
        val info = Camera.CameraInfo()
        for (i in 0 until Camera.getNumberOfCameras()) {
          Camera.getCameraInfo(i, info)
          if (info.facing == targetFacing) {
            id = i
            break
          }
        }
        if (id < 0) id = 0 // single-camera devices

        cam = Camera.open(id)
        legacyCamera = cam
        val p = cam.parameters

        val sizes = p.supportedPreviewSizes ?: emptyList()
        val chosen = sizes.firstOrNull { it.width == profile.width && it.height == profile.height }
          ?: sizes.filter { it.width * it.height <= profile.width * profile.height }
            .maxByOrNull { it.width * it.height }
        if (chosen != null) p.setPreviewSize(chosen.width, chosen.height)

        val fpsBest = p.supportedPreviewFpsRange
          ?.filter { it[1] >= profile.fps }
          ?.minByOrNull { kotlin.math.abs(it[1] - profile.fps) }
        if (fpsBest != null) p.setPreviewFpsRange(fpsBest[0], fpsBest[1])

        p.previewFormat = ImageFormat.NV21

        // No visible preview: a texture-less SurfaceTexture keeps the pipeline
        // delivering frames; updateTexImage is never called (no GL needed).
        try {
          cam.setPreviewTexture(SurfaceTexture(0))
        } catch (e: Exception) {
          Log.w(TAG, "setPreviewTexture failed: ${e.message}")
        }

        cam.setErrorCallback { error, _ ->
          Log.e(TAG, "camera1 error $error")
          if (!interrupted) {
            interrupted = true
            listener.onCameraInterrupted("camera_error_$error")
          }
        }

        cam.setParameters(p)
        val bufSize = (chosen?.width ?: profile.width) * (chosen?.height ?: profile.height) * 3 / 2
        repeat(3) { cam.addCallbackBuffer(ByteArray(bufSize)) }
        cam.setPreviewCallbackWithBuffer { data, _ ->
          try {
            if (!encoder.offerNv21Frame(data)) {
              Log.d(TAG, "frame dropped (encoder busy or size mismatch ${data.size})")
            }
          } catch (e: Exception) {
            Log.w(TAG, "offerFrame failed: ${e.message}")
          }
          // Recycle only after the data has been consumed: the camera HAL may
          // overwrite the buffer as soon as it is queued again.
          cam.addCallbackBuffer(data)
        }
        cam.startPreview()
        Log.i(TAG, "camera1 preview started ${p.previewSize.width}x${p.previewSize.height} facing=$facing")
        listener.onCameraOpened(facing)
      } catch (e: Exception) {
        Log.e(TAG, "camera1 open failed: ${e.message}")
        try {
          cam?.release()
        } catch (_: Exception) {
        }
        legacyCamera = null
        if (!interrupted) {
          interrupted = true
          listener.onCameraInterrupted("error")
        }
      }
    }
  }

  fun stop() {
    if (Build.VERSION.SDK_INT >= 21) {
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
    } else {
      try {
        legacyCamera?.setPreviewCallbackWithBuffer(null)
      } catch (_: Exception) {
      }
      try {
        legacyCamera?.stopPreview()
      } catch (_: Exception) {
      }
      try {
        legacyCamera?.release()
      } catch (_: Exception) {
      }
      legacyCamera = null
    }
    cameraThread?.quitSafely()
    cameraThread = null
    cameraHandler = null
  }
}
