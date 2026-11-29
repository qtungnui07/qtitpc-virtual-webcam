package dev.qtitpcwebcam.mobile.network

import android.content.Context
import android.util.Log
import org.json.JSONObject

/** A trusted desktop record (session key wrapped via AndroidKeyStore). */
data class TrustedDesktop(
  val desktopId: String,
  val hostName: String,
  val salt: ByteArray,
  val sessionKey: ByteArray,
)

/**
 * Manages trusted desktop records. The raw session key is wrapped with an
 * AndroidKeyStore AES-GCM key before being written to SharedPreferences, so it
 * is not stored in plain text (hardware-backed where available).
 */
class PairingManager(context: Context) {
  companion object {
    private const val TAG = "qtw.Pairing"
    private const val PREFS = "qtitpcwebcam_trust"
    private const val KEYSTORE_ALIAS = "qtitpcwebcam_wrap"
    private const val PHONE_ID = "phone_id"
  }

  private val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
  private var wrapKey: javax.crypto.SecretKey? = null

  /** Stable phone identity, sent in hello. */
  val phoneId: String by lazy {
    val existing = prefs.getString(PHONE_ID, null)
    if (existing != null) existing else {
      val id = PairingCrypto.b64encode(PairingCrypto.randomBytes(16))
      prefs.edit().putString(PHONE_ID, id).apply()
      id
    }
  }

  init {
    // AndroidKeyStore AES key generation (KeyGenParameterSpec) exists from API
    // 23 only; below, session keys use the obfuscated per-install pad fallback.
    wrapKey = if (android.os.Build.VERSION.SDK_INT >= 23) {
      try {
        loadOrCreateWrapKey()
      } catch (e: Exception) {
        Log.e(TAG, "AndroidKeyStore unavailable (${e.message}) — keys stored obfuscated only")
        null
      }
    } else {
      Log.w(TAG, "API < 23: AndroidKeyStore wrap unsupported — keys stored obfuscated only")
      null
    }
  }

  @android.annotation.TargetApi(23)
  private fun loadOrCreateWrapKey(): javax.crypto.SecretKey {
    val ks = java.security.KeyStore.getInstance("AndroidKeyStore")
    ks.load(null)
    if (!ks.containsAlias(KEYSTORE_ALIAS)) {
      val generator = javax.crypto.KeyGenerator.getInstance("AES", "AndroidKeyStore")
      generator.init(
        android.security.keystore.KeyGenParameterSpec.Builder(
          KEYSTORE_ALIAS,
          android.security.keystore.KeyProperties.PURPOSE_ENCRYPT or
            android.security.keystore.KeyProperties.PURPOSE_DECRYPT,
        )
          .setBlockModes(android.security.keystore.KeyProperties.BLOCK_MODE_GCM)
          .setEncryptionPaddings(android.security.keystore.KeyProperties.ENCRYPTION_PADDING_NONE)
          .setKeySize(256)
          .build(),
      )
      generator.generateKey()
    }
    val entry = ks.getEntry(KEYSTORE_ALIAS, null) as java.security.KeyStore.SecretKeyEntry
    return entry.secretKey
  }

  private fun xorPad(): ByteArray {
    val stored = prefs.getString("pad", null)
    return if (stored != null) {
      PairingCrypto.b64decode(stored)
    } else {
      val pad = PairingCrypto.randomBytes(32)
      prefs.edit().putString("pad", PairingCrypto.b64encode(pad)).apply()
      pad
    }
  }

  private fun wrap(data: ByteArray): ByteArray {
    val key = wrapKey ?: return run {
      // Fallback when AndroidKeyStore is unavailable: XOR with a per-install
      // pad (documented limitation — see docs/troubleshooting.md).
      val pad = xorPad()
      ByteArray(data.size) { i -> (data[i].toInt() xor pad[i % pad.size].toInt()).toByte() }
    }
    val c = javax.crypto.Cipher.getInstance("AES/GCM/NoPadding")
    c.init(javax.crypto.Cipher.ENCRYPT_MODE, key)
    val iv = c.iv
    val ct = c.doFinal(data)
    return byteArrayOf(iv.size.toByte()) + iv + ct
  }

  private fun unwrap(blob: ByteArray): ByteArray? {
    val key = wrapKey
    if (key == null) {
      val pad = xorPad()
      return ByteArray(blob.size) { i -> (blob[i].toInt() xor pad[i % pad.size].toInt()).toByte() }
    }
    return try {
      val ivLen = blob[0].toInt()
      val iv = blob.copyOfRange(1, 1 + ivLen)
      val ct = blob.copyOfRange(1 + ivLen, blob.size)
      val c = javax.crypto.Cipher.getInstance("AES/GCM/NoPadding")
      c.init(javax.crypto.Cipher.DECRYPT_MODE, key, javax.crypto.spec.GCMParameterSpec(128, iv))
      c.doFinal(ct)
    } catch (e: Exception) {
      Log.e(TAG, "unwrap failed: ${e.message}")
      null
    }
  }

  fun getTrusted(desktopId: String): TrustedDesktop? {
    val json = prefs.getString("td_$desktopId", null) ?: return null
    return try {
      val o = JSONObject(json)
      val salt = PairingCrypto.b64decode(o.getString("salt"))
      val wrapped = PairingCrypto.b64decode(o.getString("key"))
      val key = unwrap(wrapped) ?: return null
      TrustedDesktop(desktopId, o.getString("host"), salt, key)
    } catch (e: Exception) {
      Log.e(TAG, "bad trusted record: ${e.message}")
      null
    }
  }

  fun putTrusted(d: TrustedDesktop) {
    val o = JSONObject()
    o.put("host", d.hostName)
    o.put("salt", PairingCrypto.b64encode(d.salt))
    o.put("key", PairingCrypto.b64encode(wrap(d.sessionKey)))
    prefs.edit().putString("td_${d.desktopId}", o.toString()).apply()
  }

  fun forget(desktopId: String) {
    prefs.edit().remove("td_$desktopId").apply()
  }

  fun allDesktopIds(): List<String> {
    val out = mutableListOf<String>()
    for (k in prefs.all.keys) {
      if (k.startsWith("td_")) out.add(k.removePrefix("td_"))
    }
    return out
  }
}
