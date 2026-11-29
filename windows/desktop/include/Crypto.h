// qtitpcwebcam — crypto primitives on Windows CNG (bcrypt.dll).
// PBKDF2-HMAC-SHA256, HKDF-SHA256, HMAC-SHA256, AES-256-GCM, random bytes.
#ifndef QTITPCWEBCAM_CRYPTO_H
#define QTITPCWEBCAM_CRYPTO_H

#include <windows.h>
#include <bcrypt.h>
#include <cstdint>
#include <string>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace qtw {

namespace crypto {

using Bytes = std::vector<uint8_t>;

bool RandomBytes(uint8_t* out, size_t len);
Bytes RandomBytes(size_t len);

Bytes HmacSha256(const Bytes& key, const uint8_t* data, size_t len);
Bytes HmacSha256(const Bytes& key, const Bytes& data);

Bytes Pbkdf2Sha256(const std::string& password, const Bytes& salt, uint32_t iterations,
                   size_t out_len);

Bytes HkdfSha256(const Bytes& ikm, const Bytes& salt, const std::string& info,
                 size_t out_len);

// AES-256-GCM. Encrypt returns nonce || ciphertext || tag (16).
Bytes AesGcmEncrypt(const Bytes& key, const Bytes& nonce, const Bytes& plaintext,
                    const Bytes& aad);
// Decrypt expects nonce || ciphertext || tag(16); returns false on auth failure.
bool AesGcmDecrypt(const Bytes& key, const Bytes& blob, const Bytes& aad, Bytes* out);

// CRC-32 (IEEE 802.3), matches java.util.zip.CRC32.
uint32_t Crc32(const uint8_t* data, size_t len);

std::string Base64Encode(const Bytes& data);
bool Base64Decode(const std::string& text, Bytes* out);

// DPAPI (user scope) for protecting stored secrets at rest.
Bytes DpapiProtect(const Bytes& data);
bool DpapiUnprotect(const Bytes& blob, Bytes* out);

}  // namespace crypto

}  // namespace qtw

#endif  // QTITPCWEBCAM_CRYPTO_H
