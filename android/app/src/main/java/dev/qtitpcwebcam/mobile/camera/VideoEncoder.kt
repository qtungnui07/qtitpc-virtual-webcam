package dev.qtitpcwebcam.mobile.camera

import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import android.os.Build
import android.util.Log
import android.view.Surface
import java.nio.ByteBuffer

/**
 * Hardware H.264 encoder with two feed modes:
 *  - API 21+: encoder input Surface — the camera renders straight into it
 *    (zero copies, see CameraController).
 *  - API 19-20 (Android 4.x, no Camera2): buffer mode — Camera1 NV21 preview
 *    frames are converted to the encoder's YUV color format and queued by
 *    buffer index via [offerNv21Frame].
 * Output: Annex-B access units; codec config (SPS/PPS) flagged separately.
 */
class VideoEncoder(private val sink: (annexb: ByteArray, keyframe: Boolean, codecConfig: Boolean, fpsHint: Int) -> Unit) {
  companion object {
    private const val TAG = "qtw.Encoder"

    /**
     * Probe an AVC encoder usable in buffer mode and pick a YUV color format.
     * API 19-20 has no MediaCodecList/capability APIs, so the only way is to
     * create the default encoder and try both standard YUV layouts (configure
     * throws when the size/format is unsupported).
     */
    fun probeBufferEncoder(w: Int, h: Int): Pair<String, Int>? {
      val formats = intArrayOf(
        MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420SemiPlanar,
        MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Planar,
      )
      for (fmt in formats) {
        var c: MediaCodec? = null
        try {
          val format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h).apply {
            setInteger(MediaFormat.KEY_COLOR_FORMAT, fmt)
            setInteger(MediaFormat.KEY_BIT_RATE, 2_000_000)
            setInteger(MediaFormat.KEY_FRAME_RATE, 30)
            setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 2)
          }
          c = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC)
          c.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
          return Pair(c.name, fmt)
        } catch (_: Exception) {
        } finally {
          try {
            c?.release()
          } catch (_: Exception) {
          }
        }
      }
      return null
    }
  }

  private var codec: MediaCodec? = null
  private var inputSurface: Surface? = null
  private var drainThread: Thread? = null
  private val running = java.util.concurrent.atomic.AtomicBoolean(false)

  /** true when frames are queued by buffer (API < 21) instead of a surface. */
  @Volatile var bufferMode = false
    private set
  private var colorFormat = MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420SemiPlanar
  private var width = 0
  private var height = 0
  private var frameIndex = 0L
  private val inputLock = Any()
  private var convertBuf: ByteArray? = null

  @Volatile var fpsHint: Int = 30
    private set

  /** Throws when the encoder cannot be created with the requested profile. */
  fun start(profile: dev.qtitpcwebcam.mobile.network.StreamProfile, bitrateKbps: Int, keyframeIntervalS: Int) {
    width = profile.width
    height = profile.height

    val format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, profile.width, profile.height).apply {
      setInteger(MediaFormat.KEY_BIT_RATE, bitrateKbps * 1000)
      setInteger(MediaFormat.KEY_FRAME_RATE, profile.fps)
      setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, keyframeIntervalS)
      setInteger(MediaFormat.KEY_BITRATE_MODE, MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_VBR)
    }

    if (Build.VERSION.SDK_INT >= 21) {
      // Surface mode: camera renders straight into the encoder input surface.
      format.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
      val encoderName = MediaCodecList(MediaCodecList.REGULAR_CODECS).findEncoderForFormat(format)
        ?: throw IllegalStateException("no AVC encoder for ${profile.width}x${profile.height}")
      val c = MediaCodec.createByCodecName(encoderName)
      c.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
      val surface = c.createInputSurface()
      c.start()
      codec = c
      inputSurface = surface
      bufferMode = false
      Log.i(TAG, "encoder $encoderName started ${profile.width}x${profile.height}@${profile.fps} ${bitrateKbps}kbps surface")
    } else {
      // Buffer mode (Android 4.x): YUV frames queued by index.
      val picked = probeBufferEncoder(profile.width, profile.height)
        ?: throw IllegalStateException("no AVC YUV encoder for ${profile.width}x${profile.height}")
      colorFormat = picked.second
      format.setInteger(MediaFormat.KEY_COLOR_FORMAT, colorFormat)
      val c = MediaCodec.createByCodecName(picked.first)
      c.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
      c.start()
      codec = c
      inputSurface = null
      bufferMode = true
      val mode = when (colorFormat) {
        MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420SemiPlanar -> "NV12"
        MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Planar -> "I420"
        else -> "fmt$colorFormat"
      }
      Log.i(TAG, "encoder ${picked.first} started ${profile.width}x${profile.height}@${profile.fps} ${bitrateKbps}kbps buffer/$mode")
    }

    frameIndex = 0
    convertBuf = null
    fpsHint = profile.fps
    running.set(true)
    drainThread = Thread { drainLoop(codec!!) }.apply { name = "qtw-encoder-drain"; start() }
  }

  /** The surface the camera must render into (surface mode only). */
  fun surface(): Surface = inputSurface ?: throw IllegalStateException("encoder not started")

  /**
   * Feed one Camera1 NV21 frame (buffer mode only). Returns false when the
   * frame was dropped (encoder busy or size mismatch — never blocks capture).
   */
  fun offerNv21Frame(nv21: ByteArray): Boolean {
    if (!bufferMode) return false
    val c = codec ?: return false
    synchronized(inputLock) {
      if (nv21.size != width * height * 3 / 2) return false // padded/unexpected buffer
      val idx = try {
        c.dequeueInputBuffer(10_000) // 10 ms — drop instead of blocking the camera thread
      } catch (_: Exception) {
        return false
      }
      if (idx < 0) return false
      val converted = convertNv21(nv21)
      val buf = inputBuffer(c, idx) ?: return false
      if (converted.size > buf.capacity()) return false
      buf.clear()
      buf.put(converted)
      val ptsUs = frameIndex++ * 1_000_000L / fpsHint
      try {
        c.queueInputBuffer(idx, 0, converted.size, ptsUs, 0)
      } catch (_: Exception) {
        return false
      }
      return true
    }
  }

  fun stop() {
    running.set(false)
    if (!bufferMode) {
      try {
        codec?.signalEndOfInputStream() // surface mode only
      } catch (_: Exception) {
      }
    }
    drainThread?.join(2000)
    drainThread = null
    try {
      codec?.stop()
    } catch (_: Exception) {
    }
    try {
      codec?.release()
    } catch (_: Exception) {
    }
    codec = null
    inputSurface?.release()
    inputSurface = null
    Log.i(TAG, "encoder stopped")
  }

  /** NV21 (Y + interleaved VU) → NV12 / I420 into a reused buffer. */
  private fun convertNv21(src: ByteArray): ByteArray {
    val out = convertBuf?.takeIf { it.size == src.size } ?: ByteArray(src.size).also { convertBuf = it }
    val ySize = width * height
    System.arraycopy(src, 0, out, 0, ySize)
    val chroma = (src.size - ySize) / 2
    if (colorFormat == MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420SemiPlanar) {
      var i = 0
      while (i < chroma) {
        out[ySize + 2 * i] = src[ySize + 2 * i + 1] // U first (NV12)
        out[ySize + 2 * i + 1] = src[ySize + 2 * i] // V second
        i++
      }
    } else {
      var u = ySize
      var v = ySize + chroma
      var i = 0
      while (i < chroma) {
        out[u + i] = src[ySize + 2 * i + 1] // U plane
        out[v + i] = src[ySize + 2 * i] // V plane
        i++
      }
    }
    return out
  }

  // ------------------------------------------------------------ drain

  private fun drainLoop(c: MediaCodec) {
    val info = MediaCodec.BufferInfo()
    var sawEos = false
    while (running.get() && !sawEos) {
      try {
        val index = c.dequeueOutputBuffer(info, 20_000)
        when {
          index == MediaCodec.INFO_TRY_AGAIN_LATER -> Unit
          index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> Unit // config arrives as a flagged buffer
          index >= 0 -> {
            val buffer = outputBuffer(c, index) ?: continue
            val size = info.size
            if (size > 0 && info.offset >= 0) {
              buffer.position(info.offset)
              buffer.limit(info.offset + size)
              val data = ByteArray(size)
              buffer.get(data)
              val annexb = AnnexB.normalize(data)
              val isConfig = info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG != 0
              val isKey = info.flags and MediaCodec.BUFFER_FLAG_SYNC_FRAME != 0
              if (annexb.isNotEmpty()) {
                sink(annexb, isKey && !isConfig, isConfig, fpsHint)
              }
            }
            c.releaseOutputBuffer(index, false)
            if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) sawEos = true
          }
        }
      } catch (e: Exception) {
        if (running.get()) Log.w(TAG, "drain error: ${e.message}")
        break
      }
    }
  }

  // Per-call accessors: below API 21 the buffer arrays must be re-fetched
  // after format changes (getOutputBuffer(int) does not exist there).
  private fun inputBuffer(c: MediaCodec, index: Int): ByteBuffer? =
    if (Build.VERSION.SDK_INT >= 21) c.getInputBuffer(index)
    else @Suppress("DEPRECATION") c.inputBuffers?.getOrNull(index)

  private fun outputBuffer(c: MediaCodec, index: Int): ByteBuffer? =
    if (Build.VERSION.SDK_INT >= 21) c.getOutputBuffer(index)
    else @Suppress("DEPRECATION") c.outputBuffers?.getOrNull(index)
}

/** NAL delivery normalization: some encoders emit AVCC-style length prefixes. */
object AnnexB {
  /** Ensures the buffer uses 00 00 00 01 start codes (Annex-B). */
  fun normalize(data: ByteArray): ByteArray {
    if (data.size < 4) return data
    // Already Annex-B?
    if (data[0] == 0.toByte() && data[1] == 0.toByte() &&
      (data[2] == 1.toByte() || (data[2] == 0.toByte() && data[3] == 1.toByte()))
    ) {
      return data
    }
    // AVCC: sequence of [4-byte BE length][nal]. Convert to Annex-B.
    val out = java.io.ByteArrayOutputStream(data.size + 16)
    var i = 0
    try {
      while (i + 4 <= data.size) {
        val len = ((data[i].toInt() and 0xFF) shl 24) or
          ((data[i + 1].toInt() and 0xFF) shl 16) or
          ((data[i + 2].toInt() and 0xFF) shl 8) or
          (data[i + 3].toInt() and 0xFF)
        if (len <= 0 || i + 4 + len > data.size) return data // not AVCC either; pass as-is
        out.write(START_CODE)
        out.write(data, i + 4, len)
        i += 4 + len
      }
    } catch (_: Exception) {
      return data
    }
    return out.toByteArray()
  }

  private val START_CODE = byteArrayOf(0, 0, 0, 1)
}
