package dev.qtitpcwebcam.mobile.network

import android.util.Base64
import android.util.Log
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.SecureRandom
import java.util.zip.CRC32
import javax.crypto.Cipher
import javax.crypto.Mac
import javax.crypto.SecretKeyFactory
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.PBEKeySpec
import javax.crypto.spec.SecretKeySpec

/**
 * Wire protocol implementation — must stay byte-compatible with
 * protocol/streaming.md and windows/desktop/include/Protocol.h.
 */
object Proto {
  const val MAGIC: Int = 0x31515457 // bytes on wire: 57 51 54 31
  const val TYPE_VIDEO: Short = 1
  const val TYPE_CONTROL: Short = 2
  const val TYPE_HEARTBEAT: Short = 3

  const val FLAG_KEYFRAME: Short = 0x0001
  const val FLAG_CODEC_CONFIG: Short = 0x0002
  const val FLAG_ENCRYPTED: Short = 0x0004

  const val MAX_PAYLOAD: Int = 4 * 1024 * 1024
  const val HEADER_SIZE: Int = 28
  const val VIDEO_SUBHEADER: Int = 8
  private const val TAG = "qtw.Proto"

  class Header(
    var type: Short,
    var flags: Short,
    var seq: Int,
    var tsUs: Long,
    var payloadLen: Int,
    var crc: Int,
  )

  fun packHeader(type: Short, flags: Short, seq: Int, tsUs: Long, payloadLen: Int, crc: Int): ByteArray {
    val b = ByteBuffer.allocate(HEADER_SIZE).order(ByteOrder.LITTLE_ENDIAN)
    b.putInt(MAGIC)
    b.putShort(type)
    b.putShort(flags)
    b.putInt(seq)
    b.putLong(tsUs)
    b.putInt(payloadLen)
    b.putInt(crc)
    return b.array()
  }

  fun unpackHeader(buf: ByteArray): Header? {
    if (buf.size < HEADER_SIZE) return null
    val b = ByteBuffer.wrap(buf).order(ByteOrder.LITTLE_ENDIAN)
    val magic = b.int
    if (magic != MAGIC) return null
    val type = b.short
    val flags = b.short
    val seq = b.int
    val tsUs = b.long
    val payloadLen = b.int
    val crc = b.int
    if (payloadLen < 0 || payloadLen > MAX_PAYLOAD) return null
    return Header(type, flags, seq, tsUs, payloadLen, crc)
  }

  fun crc32(data: ByteArray, offset: Int = 0, len: Int = data.size): Int {
    val c = CRC32()
    c.update(data, offset, len)
    return c.value.toInt()
  }

  fun videoPayload(vseq: Int, keyframe: Boolean, codecConfig: Boolean, fpsHint: Int, annexb: ByteArray): ByteArray {
    val out = ByteArray(VIDEO_SUBHEADER + annexb.size)
    ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN).putInt(vseq)
    var vf: Byte = 0
    if (keyframe) vf = (vf.toInt() or 1).toByte()
    if (codecConfig) vf = (vf.toInt() or 2).toByte()
    out[4] = vf
    out[5] = 0
    ByteBuffer.wrap(out, 6, 2).order(ByteOrder.LITTLE_ENDIAN).putShort(fpsHint.toShort())
    System.arraycopy(annexb, 0, out, VIDEO_SUBHEADER, annexb.size)
    return out
  }

  fun parseVideoPayload(payload: ByteArray): Triple<Int, Int, ByteArray>? {
    if (payload.size < VIDEO_SUBHEADER) return null
    val b = ByteBuffer.wrap(payload).order(ByteOrder.LITTLE_ENDIAN)
    val vseq = b.int
    val vflags = payload[4].toInt()
    val data = payload.copyOfRange(VIDEO_SUBHEADER, payload.size)
    return Triple(vseq, vflags, data)
  }
}

/** Session crypto: AES-256-GCM with per-type nonce counters (see streaming.md §4). */
class SessionCrypto {
  // installKey() runs on the pairing waiter thread while the read loop may
  // decrypt concurrently — make the key visible across threads.
  @Volatile private var key: ByteArray? = null
  private var sendCounterVideo = 0L
  private var sendCounterControl = 0L

  val enabled: Boolean get() = key != null

  fun installKey(k: ByteArray) {
    key = k
    sendCounterVideo = 0
    sendCounterControl = 0
  }

  fun reset() {
    key = null
    sendCounterVideo = 0
    sendCounterControl = 0
  }

  private fun nonce(type: Short, counter: Long): ByteArray {
    val n = ByteArray(12)
    n[0] = (type.toInt() and 0xFF).toByte()
    n[1] = ((type.toInt() shr 8) and 0xFF).toByte()
    for (i in 0 until 8) n[4 + i] = ((counter ushr (8 * i)) and 0xFF).toByte()
    return n
  }

  /** AAD = pre-encryption header: flags without the encrypted bit,
   *  payload_len = plaintext length, crc = 0 (matches Protocol.h). */
  private fun canonicalHeader(headerBytes: ByteArray, plainLen: Int): ByteArray {
    val h = Proto.unpackHeader(headerBytes) ?: return headerBytes.copyOf()
    val flags = (h.flags.toInt() and Proto.FLAG_ENCRYPTED.toInt().inv()).toShort()
    return Proto.packHeader(h.type, flags, h.seq, h.tsUs, plainLen, 0)
  }

  private fun aad(header: ByteArray, plainLen: Int): ByteArray =
    canonicalHeader(header, plainLen)

  fun encrypt(type: Short, plaintext: ByteArray, headerBytes: ByteArray): ByteArray {
    val k = key ?: return plaintext
    val counter = if (type == Proto.TYPE_VIDEO) sendCounterVideo++ else sendCounterControl++
    val c = Cipher.getInstance("AES/GCM/NoPadding")
    c.init(Cipher.ENCRYPT_MODE, SecretKeySpec(k, "AES"), GCMParameterSpec(128, nonce(type, counter)))
    c.updateAAD(aad(headerBytes, plaintext.size))
    val ct = c.doFinal(plaintext) // ciphertext || 16-byte tag
    val out = ByteArray(12 + ct.size)
    System.arraycopy(nonce(type, counter), 0, out, 0, 12)
    System.arraycopy(ct, 0, out, 12, ct.size)
    return out
  }

  fun decrypt(type: Short, blob: ByteArray, headerBytes: ByteArray): ByteArray? {
    val k = key ?: return null
    if (blob.size < 12 + 16) return null
    val n = blob.copyOfRange(0, 12)
    val ct = blob.copyOfRange(12, blob.size)
    return try {
      val c = Cipher.getInstance("AES/GCM/NoPadding")
      c.init(Cipher.DECRYPT_MODE, SecretKeySpec(k, "AES"), GCMParameterSpec(128, n))
      c.updateAAD(aad(headerBytes, blob.size - 28))
      c.doFinal(ct)
    } catch (e: Exception) {
      Log.w("qtw.Crypto", "decrypt failed: ${e.message}")
      null
    }
  }
}

/**
 * Pairing crypto — must match protocol/pairing.md exactly:
 *   pbkdf2 = PBKDF2-HMAC-SHA256(pin, salt, 100000, 32)
 *   key    = HKDF-SHA256(ikm=pbkdf2, salt=salt, info="qtitpcwebcam-session-v1", 32)
 *   proof  = HMAC-SHA256(key, "qtitpcwebcam-pair-v1")
 */
object PairingCrypto {
  const val KDF_INFO = "qtitpcwebcam-session-v1"
  const val PROOF_STRING = "qtitpcwebcam-pair-v1"
  const val ITERATIONS = 100_000

  fun randomBytes(n: Int): ByteArray = ByteArray(n).also { SecureRandom().nextBytes(it) }

  fun pbkdf2Sha256(password: String, salt: ByteArray, iterations: Int, outLen: Int): ByteArray {
    val spec = PBEKeySpec(password.toCharArray(), salt, iterations, outLen * 8)
    val f = SecretKeyFactory.getInstance("PBKDF2WithHmacSHA256")
    return f.generateSecret(spec).encoded
  }

  fun hmacSha256(key: ByteArray, data: ByteArray): ByteArray {
    val mac = Mac.getInstance("HmacSHA256")
    mac.init(SecretKeySpec(key, "HmacSHA256"))
    return mac.doFinal(data)
  }

  fun hkdfSha256(ikm: ByteArray, salt: ByteArray, info: String, outLen: Int): ByteArray {
    val prk = hmacSha256(if (salt.isEmpty()) ByteArray(32) else salt, ikm)
    val infoBytes = info.toByteArray(Charsets.UTF_8)
    val okm = ByteArray(outLen)
    var t = ByteArray(0)
    var counter = 1
    var filled = 0
    while (filled < outLen) {
      val input = t + infoBytes + byteArrayOf(counter.toByte())
      t = hmacSha256(prk, input)
      val n = minOf(t.size, outLen - filled)
      System.arraycopy(t, 0, okm, filled, n)
      filled += n
      counter++
    }
    return okm
  }

  fun deriveKey(pin: String, salt: ByteArray): ByteArray {
    val pbkdf2 = pbkdf2Sha256(pin, salt, ITERATIONS, 32)
    return hkdfSha256(pbkdf2, salt, KDF_INFO, 32)
  }

  fun proof(key: ByteArray): ByteArray = hmacSha256(key, PROOF_STRING.toByteArray(Charsets.US_ASCII))

  fun b64encode(data: ByteArray): String = Base64.encodeToString(data, Base64.NO_WRAP)
  fun b64decode(text: String): ByteArray = Base64.decode(text, Base64.NO_WRAP)
}
