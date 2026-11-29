package dev.qtitpcwebcam.mobile.camera

import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import android.util.Log
import android.view.Surface

/**
 * Hardware H.264 encoder fed from a Camera2 capture Surface (no preview).
 * Output: Annex-B access units; codec config (SPS/PPS) flagged separately.
 */
class VideoEncoder(private val sink: (annexb: ByteArray, keyframe: Boolean, codecConfig: Boolean, fpsHint: Int) -> Unit) {
  companion object {
    private const val TAG = "qtw.Encoder"
  }

  private var codec: MediaCodec? = null
  private var inputSurface: Surface? = null
  private var drainThread: Thread? = null
  private val running = java.util.concurrent.atomic.AtomicBoolean(false)

  @Volatile var fpsHint: Int = 30
    private set

  /** Throws when the encoder cannot be created with the requested profile. */
  fun start(profile: dev.qtitpcwebcam.mobile.network.StreamProfile, bitrateKbps: Int, keyframeIntervalS: Int) {
    val format = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, profile.width, profile.height).apply {
      setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
      setInteger(MediaFormat.KEY_BIT_RATE, bitrateKbps * 1000)
      setInteger(MediaFormat.KEY_FRAME_RATE, profile.fps)
      setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, keyframeIntervalS)
      setInteger(MediaFormat.KEY_BITRATE_MODE, MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_VBR)
    }

    val encoderName = MediaCodecList(MediaCodecList.REGULAR_CODECS).findEncoderForFormat(format)
      ?: throw IllegalStateException("no AVC encoder for ${profile.width}x${profile.height}")
    val c = MediaCodec.createByCodecName(encoderName)
    c.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
    val surface = c.createInputSurface()
    c.start()

    codec = c
    inputSurface = surface
    fpsHint = profile.fps
    running.set(true)
    drainThread = Thread { drainLoop(c) }.apply { name = "qtw-encoder-drain"; start() }
    Log.i(TAG, "encoder $encoderName started ${profile.width}x${profile.height}@${profile.fps} ${bitrateKbps}kbps")
  }

  /** The surface the camera must render into. */
  fun surface(): Surface = inputSurface ?: throw IllegalStateException("encoder not started")

  fun stop() {
    running.set(false)
    try {
      codec?.signalEndOfInputStream()
    } catch (_: Exception) {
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
            val buffer = c.getOutputBuffer(index) ?: continue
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
