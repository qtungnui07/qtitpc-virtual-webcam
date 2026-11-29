// qtitpcwebcam — wire protocol structures (see protocol/streaming.md).
// Desktop side. All integers little-endian; this code targets x86/x64 only.
#ifndef QTITPCWEBCAM_PROTOCOL_H
#define QTITPCWEBCAM_PROTOCOL_H

#include <cstdint>
#include <cstring>

#include "Crypto.h"

namespace qtw {
namespace proto {

constexpr uint32_t kMagic = 0x31515457u;  // "WQT1" bytes on wire: 57 51 54 31
constexpr uint16_t kTypeVideo = 1;
constexpr uint16_t kTypeControl = 2;
constexpr uint16_t kTypeHeartbeat = 3;

constexpr uint16_t kFlagKeyframe = 0x0001;
constexpr uint16_t kFlagCodecConfig = 0x0002;
constexpr uint16_t kFlagEncrypted = 0x0004;

constexpr uint32_t kMaxPayload = 4 * 1024 * 1024;
constexpr size_t kHeaderSize = 28;

#pragma pack(push, 1)
struct PacketHeader {
  uint32_t magic;
  uint16_t type;
  uint16_t flags;
  uint32_t seq;
  uint64_t ts_us;
  uint32_t payload_len;
  uint32_t crc32;
};
#pragma pack(pop)

static_assert(sizeof(PacketHeader) == kHeaderSize, "header must be 28 bytes");

inline void PackHeader(uint8_t* out, const PacketHeader& h) {
  memcpy(out + 0, &h.magic, 4);
  memcpy(out + 4, &h.type, 2);
  memcpy(out + 6, &h.flags, 2);
  memcpy(out + 8, &h.seq, 4);
  memcpy(out + 12, &h.ts_us, 8);
  memcpy(out + 20, &h.payload_len, 4);
  memcpy(out + 24, &h.crc32, 4);
}

inline void UnpackHeader(const uint8_t* in, PacketHeader* h) {
  memcpy(&h->magic, in + 0, 4);
  memcpy(&h->type, in + 4, 2);
  memcpy(&h->flags, in + 6, 2);
  memcpy(&h->seq, in + 8, 4);
  memcpy(&h->ts_us, in + 12, 8);
  memcpy(&h->payload_len, in + 20, 4);
  memcpy(&h->crc32, in + 24, 4);
}

// Video payload layout:
//   u32 vseq | u8 vflags | u8 reserved | u16 fps_hint | annex-b bytes...
constexpr size_t kVideoSubHeader = 8;

// Session crypto: per-direction nonce counters per packet type.
class SessionCrypto {
 public:
  void InstallKey(const crypto::Bytes& key) {
    key_ = key;
    send_counter_video_ = 0;
    send_counter_control_ = 0;
    enabled_ = !key.empty();
  }
  bool Enabled() const { return enabled_; }

  crypto::Bytes Encrypt(uint16_t type, const crypto::Bytes& plaintext,
                        const PacketHeader& header) const {
    if (!enabled_) return plaintext;
    crypto::Bytes nonce(12, 0);
    nonce[0] = static_cast<uint8_t>(type);
    nonce[1] = static_cast<uint8_t>(type >> 8);
    const uint64_t counter =
        type == kTypeVideo ? send_counter_video_++ : send_counter_control_++;
    memcpy(nonce.data() + 4, &counter, 8);
    // AAD = pre-encryption header: flags without the encrypted bit, crc zero.
    PacketHeader canonical = header;
    canonical.flags &= static_cast<uint16_t>(~kFlagEncrypted);
    canonical.crc32 = 0;
    crypto::Bytes aad(kHeaderSize);
    PackHeader(aad.data(), canonical);
    return crypto::AesGcmEncrypt(key_, nonce, plaintext, aad);
  }

  bool Decrypt(uint16_t type, crypto::Bytes* blob, const PacketHeader& header,
               crypto::Bytes* out) const {
    (void)type;
    if (!enabled_) return false;
    // AAD = the pre-encryption form of the header (flags without the
    // encrypted bit, payload_len = plaintext length), matching Encrypt().
    PacketHeader canonical = header;
    canonical.flags &= static_cast<uint16_t>(~kFlagEncrypted);
    canonical.payload_len =
        blob->size() >= 28 ? static_cast<uint32_t>(blob->size() - 28) : 0;
    canonical.crc32 = 0;
    crypto::Bytes aad(kHeaderSize);
    PackHeader(aad.data(), canonical);
    return crypto::AesGcmDecrypt(key_, *blob, aad, out);
  }

 private:
  crypto::Bytes key_;
  mutable uint64_t send_counter_video_ = 0;
  mutable uint64_t send_counter_control_ = 0;
  bool enabled_ = false;
};

}  // namespace proto
}  // namespace qtw

#endif  // QTITPCWEBCAM_PROTOCOL_H
