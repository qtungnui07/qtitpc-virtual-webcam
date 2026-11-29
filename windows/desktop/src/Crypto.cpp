// qtitpcwebcam — crypto primitives implementation (Windows CNG / bcrypt.dll).
#include "Crypto.h"

#include <wincrypt.h>

#include <cstring>
#include <string>

#pragma comment(lib, "crypt32.lib")

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

namespace qtw {
namespace crypto {

namespace {

struct BcryptAlgorithm {
  BCRYPT_ALG_HANDLE handle = nullptr;
  bool open(const wchar_t* alg, DWORD flags = 0) {
    return NT_SUCCESS(BCryptOpenAlgorithmProvider(&handle, alg, nullptr, flags));
  }
  void close() {
    if (handle) {
      BCryptCloseAlgorithmProvider(handle, 0);
      handle = nullptr;
    }
  }
  ~BcryptAlgorithm() { close(); }
};

DWORD ObjectLength(BCRYPT_ALG_HANDLE alg, const wchar_t* prop) {
  DWORD len = 0, got = 0;
  if (!NT_SUCCESS(BCryptGetProperty(alg, prop, reinterpret_cast<PUCHAR>(&len),
                                    sizeof(len), &got, 0))) {
    return 0;
  }
  return len;
}

struct KeyBlobGuard {
  BCRYPT_KEY_HANDLE key = nullptr;
  ~KeyBlobGuard() {
    if (key) BCryptDestroyKey(key);
  }
};

}  // namespace

bool RandomBytes(uint8_t* out, size_t len) {
  if (len == 0) return true;
  return NT_SUCCESS(BCryptGenRandom(nullptr, out, static_cast<ULONG>(len),
                                    BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

Bytes RandomBytes(size_t len) {
  Bytes out(len);
  if (!RandomBytes(out.data(), len)) out.clear();
  return out;
}

Bytes HmacSha256(const Bytes& key, const uint8_t* data, size_t len) {
  // HMAC via CNG: open the SHA256 provider with the HMAC flag, create a hash
  // object seeded with the secret key, then hash the message.
  BcryptAlgorithm alg;
  if (!alg.open(L"SHA256", BCRYPT_ALG_HANDLE_HMAC_FLAG)) return {};

  DWORD obj_len = 0, cb_data = 0;
  if (!NT_SUCCESS(BCryptGetProperty(alg.handle, BCRYPT_OBJECT_LENGTH,
                                    reinterpret_cast<PUCHAR>(&obj_len), sizeof(obj_len),
                                    &cb_data, 0)) ||
      obj_len == 0) {
    obj_len = 512;  // sane fallback for SHA256 HMAC objects
  }
  std::vector<uint8_t> obj(obj_len);

  BCRYPT_HASH_HANDLE h = nullptr;
  if (!NT_SUCCESS(BCryptCreateHash(
          alg.handle, &h, obj.data(), obj_len,
          key.empty() ? nullptr : const_cast<PUCHAR>(key.data()),
          static_cast<ULONG>(key.size()), 0))) {
    return {};
  }
  Bytes out(32);
  bool ok = NT_SUCCESS(BCryptHashData(h, const_cast<PUCHAR>(data),
                                      static_cast<ULONG>(len), 0)) &&
            NT_SUCCESS(BCryptFinishHash(h, out.data(), static_cast<ULONG>(out.size()), 0));
  BCryptDestroyHash(h);
  if (!ok) return {};
  return out;
}

Bytes HmacSha256(const Bytes& key, const Bytes& data) {
  return HmacSha256(key, data.data(), data.size());
}

Bytes Pbkdf2Sha256(const std::string& password, const Bytes& salt, uint32_t iterations,
                   size_t out_len) {
  BcryptAlgorithm alg;
  if (!alg.open(L"SHA256", BCRYPT_ALG_HANDLE_HMAC_FLAG)) return {};
  const size_t block = 32;
  Bytes out(out_len);
  const uint32_t blocks =
      static_cast<uint32_t>((out_len + block - 1) / block);
  const Bytes pw(password.begin(), password.end());
  for (uint32_t b = 1; b <= blocks; ++b) {
    // U1 = HMAC(p, salt || BIG_ENDIAN(block))
    Bytes input = salt;
    input.push_back(static_cast<uint8_t>(b >> 24));
    input.push_back(static_cast<uint8_t>(b >> 16));
    input.push_back(static_cast<uint8_t>(b >> 8));
    input.push_back(static_cast<uint8_t>(b));
    Bytes u = HmacSha256(pw, input);
#ifdef QTW_CRYPTO_DEBUG
    fprintf(stderr, "  [pbkdf2] block %u first u=%zu\n", b, u.size());
#endif
    if (u.size() != block) return {};  // HMAC failure
    Bytes acc = u;
    for (uint32_t it = 1; it < iterations; ++it) {
      u = HmacSha256(pw, u);
      if (u.size() != block) return {};  // HMAC failure mid-stream
      for (size_t i = 0; i < block; ++i) acc[i] ^= u[i];
    }
    const size_t off = static_cast<size_t>(b - 1) * block;
    for (size_t i = 0; i < block && off + i < out_len; ++i) out[off + i] = acc[i];
  }
  return out;
}

Bytes HkdfSha256(const Bytes& ikm, const Bytes& salt, const std::string& info,
                 size_t out_len) {
  // Extract: PRK = HMAC-SHA256(salt, ikm)
  Bytes prk = HmacSha256(salt.empty() ? Bytes(32, 0) : salt, ikm);
  // Expand: T(n) = HMAC(PRK, T(n-1) || info || n)
  Bytes okm;
  Bytes t;
  uint8_t counter = 1;
  while (okm.size() < out_len) {
    Bytes input = t;
    input.insert(input.end(), info.begin(), info.end());
    input.push_back(counter);
    t = HmacSha256(prk, input);
    okm.insert(okm.end(), t.begin(), t.end());
    ++counter;
  }
  okm.resize(out_len);
  return okm;
}

Bytes AesGcmEncrypt(const Bytes& key, const Bytes& nonce, const Bytes& plaintext,
                    const Bytes& aad) {
  BcryptAlgorithm alg;
  if (!alg.open(L"AES", 0)) return {};
  {
    const wchar_t chain_mode[] = BCRYPT_CHAIN_MODE_GCM;
    if (!NT_SUCCESS(BCryptSetProperty(
            alg.handle, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(
                const_cast<wchar_t*>(chain_mode)),
            sizeof(chain_mode), 0))) {
      return {};
    }
  }
  KeyBlobGuard g;
  if (!NT_SUCCESS(BCryptGenerateSymmetricKey(
          alg.handle, &g.key, nullptr, 0,
          const_cast<PUCHAR>(key.data()), static_cast<ULONG>(key.size()), 0))) {
    return {};
  }

  BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
  BCRYPT_INIT_AUTH_MODE_INFO(info);
  UCHAR tag[16] = {};
  info.pbTag = tag;
  info.cbTag = sizeof(tag);
  info.pbAuthData = const_cast<PUCHAR>(aad.data());
  info.cbAuthData = static_cast<ULONG>(aad.size());
  info.pbNonce = const_cast<PUCHAR>(nonce.data());
  info.cbNonce = static_cast<ULONG>(nonce.size());

  Bytes out(nonce.size() + plaintext.size() + 16);
  memcpy(out.data(), nonce.data(), nonce.size());

  ULONG done = 0;
  NTSTATUS st = BCryptEncrypt(
      g.key, const_cast<PUCHAR>(plaintext.data()),
      static_cast<ULONG>(plaintext.size()), &info, nullptr, 0,
      out.data() + nonce.size(),
      static_cast<ULONG>(plaintext.size()), &done, 0);
#ifdef QTW_CRYPTO_DEBUG
  fprintf(stderr, "  [gcm-encrypt] pt=%zu st=0x%08lX done=%lu tag=", plaintext.size(),
          static_cast<unsigned long>(st), done);
  for (int i = 0; i < 16; ++i) fprintf(stderr, "%02X", tag[i]);
  fprintf(stderr, "\n");
#endif
  if (!NT_SUCCESS(st) || done != plaintext.size()) return {};
  memcpy(out.data() + nonce.size() + plaintext.size(), tag, 16);
  return out;
}

bool AesGcmDecrypt(const Bytes& key, const Bytes& blob, const Bytes& aad, Bytes* out) {
  if (blob.size() < 12 + 16) return false;
  Bytes nonce(blob.begin(), blob.begin() + 12);
  Bytes ct(blob.begin() + 12, blob.end() - 16);
  Bytes tag(blob.end() - 16, blob.end());

  BcryptAlgorithm alg;
  if (!alg.open(L"AES", 0)) return false;
  {
    const wchar_t chain_mode[] = BCRYPT_CHAIN_MODE_GCM;
    if (!NT_SUCCESS(BCryptSetProperty(
            alg.handle, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(
                const_cast<wchar_t*>(chain_mode)),
            sizeof(chain_mode), 0))) {
      return false;
    }
  }
  KeyBlobGuard g;
  if (!NT_SUCCESS(BCryptGenerateSymmetricKey(
          alg.handle, &g.key, nullptr, 0,
          const_cast<PUCHAR>(key.data()), static_cast<ULONG>(key.size()), 0))) {
    return false;
  }

  BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
  BCRYPT_INIT_AUTH_MODE_INFO(info);
  info.pbTag = const_cast<PUCHAR>(tag.data());
  info.cbTag = 16;
  info.pbAuthData = const_cast<PUCHAR>(aad.data());
  info.cbAuthData = static_cast<ULONG>(aad.size());
  info.pbNonce = const_cast<PUCHAR>(nonce.data());
  info.cbNonce = 12;

  out->resize(ct.size());
  ULONG done = 0;
  const NTSTATUS st = BCryptDecrypt(
      g.key, ct.empty() ? nullptr : const_cast<PUCHAR>(ct.data()),
      static_cast<ULONG>(ct.size()), &info, nullptr, 0,
      out->empty() ? nullptr : out->data(), static_cast<ULONG>(out->size()), &done, 0);
#ifdef QTW_CRYPTO_DEBUG
  fprintf(stderr, "  [gcm-decrypt] ct=%zu st=0x%08lX done=%lu tag=", ct.size(),
          static_cast<unsigned long>(st), done);
  for (int i = 0; i < 16; ++i) fprintf(stderr, "%02X", tag[i]);
  fprintf(stderr, "\n");
#endif
  if (!NT_SUCCESS(st) || done != ct.size()) return false;
  return true;
}

uint32_t Crc32(const uint8_t* data, size_t len) {
  static uint32_t table[256];
  static bool init = false;
  if (!init) {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      table[i] = c;
    }
    init = true;
  }
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; ++i) {
    crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFFu;
}

std::string Base64Encode(const Bytes& data) {
  static const char* kAlphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve((data.size() + 2) / 3 * 4);
  size_t i = 0;
  while (i + 2 < data.size()) {
    const uint32_t v = (data[i] << 16) | (data[i + 1] << 8) | data[i + 2];
    out.push_back(kAlphabet[(v >> 18) & 63]);
    out.push_back(kAlphabet[(v >> 12) & 63]);
    out.push_back(kAlphabet[(v >> 6) & 63]);
    out.push_back(kAlphabet[v & 63]);
    i += 3;
  }
  const size_t rem = data.size() - i;
  if (rem == 1) {
    const uint32_t v = data[i] << 16;
    out.push_back(kAlphabet[(v >> 18) & 63]);
    out.push_back(kAlphabet[(v >> 12) & 63]);
    out += "==";
  } else if (rem == 2) {
    const uint32_t v = (data[i] << 16) | (data[i + 1] << 8);
    out.push_back(kAlphabet[(v >> 18) & 63]);
    out.push_back(kAlphabet[(v >> 12) & 63]);
    out.push_back(kAlphabet[(v >> 6) & 63]);
    out.push_back('=');
  }
  return out;
}

bool Base64Decode(const std::string& text, Bytes* out) {
  auto decode_char = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  out->clear();
  uint32_t acc = 0;
  int bits = 0;
  for (char c : text) {
    if (c == '=' || c == '\r' || c == '\n') continue;
    const int v = decode_char(c);
    if (v < 0) return false;
    acc = (acc << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out->push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
    }
  }
  return true;
}

Bytes DpapiProtect(const Bytes& data) {
  DATA_BLOB in;
  in.cbData = static_cast<DWORD>(data.size());
  in.pbData = const_cast<BYTE*>(data.data());
  DATA_BLOB out{};
  if (!CryptProtectData(&in, L"qtitpcwebcam", nullptr, nullptr, nullptr,
                        CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    return {};
  }
  Bytes result(out.pbData, out.pbData + out.cbData);
  LocalFree(out.pbData);
  return result;
}

bool DpapiUnprotect(const Bytes& blob, Bytes* out) {
  DATA_BLOB in;
  in.cbData = static_cast<DWORD>(blob.size());
  in.pbData = const_cast<BYTE*>(blob.data());
  DATA_BLOB decrypted{};
  if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &decrypted)) {
    return false;
  }
  out->assign(decrypted.pbData, decrypted.pbData + decrypted.cbData);
  LocalFree(decrypted.pbData);
  return true;
}

}  // namespace crypto
}  // namespace qtw
