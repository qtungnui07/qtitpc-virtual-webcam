// qtitpcwebcam — Windows unit tests: JSON, CRC32, crypto, packet framing,
// shared frame buffer producer/consumer roundtrip.
#include <windows.h>

#include <crtdbg.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../windows/desktop/include/Crypto.h"
#include "../../windows/desktop/include/Json.h"
#include "../../windows/desktop/include/Protocol.h"
#include "../../windows/virtual-camera/common/SharedFrameBuffer.h"

using namespace qtw;

static int g_failures = 0;

#define CHECK(cond)                                                       \
  do {                                                                    \
    if (!(cond)) {                                                        \
      printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);              \
      ++g_failures;                                                       \
    }                                                                     \
  } while (0)

static void TestJson() {
  bool ok = false;
  Json j = Json::Parse(R"({"t":"hello","v":1,"paired":false,"device":"HUAWEI"})", &ok);
  CHECK(ok);
  CHECK(j.IsObject());
  CHECK(j.GetString("t") == "hello");
  CHECK(j.GetNumber("v") == 1);
  CHECK(j.GetBool("paired") == false);
  CHECK(j.GetString("device") == "HUAWEI");
  CHECK(j.GetString("missing", "def") == "def");

  Json out = Json::Object();
  out.Set("t", Json::String("start_stream"));
  out.Set("width", Json::Number(1280));
  out.Set("encrypted", Json::Bool(true));
  const std::string dumped = out.Dump();
  Json back = Json::Parse(dumped, &ok);
  CHECK(ok);
  CHECK(back.GetString("t") == "start_stream");
  CHECK(back.GetNumber("width") == 1280);
  CHECK(back.GetBool("encrypted") == true);

  // Unicode escape + nesting.
  Json u = Json::Parse("{\"a\":{\"b\":[1,2,3],\"s\":\"\\u00e9x\"}}", &ok);
  CHECK(ok);
  CHECK(u.Find("a")->Find("b")->array.size() == 3);
  CHECK(u.Find("a")->Find("s")->string_value == "\xC3\xA9x");
}

static void TestCrc() {
  // CRC-32 IEEE check vector: "123456789" → 0xCBF43926.
  const uint8_t data[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  CHECK(crypto::Crc32(data, sizeof(data)) == 0xCBF43926u);
  CHECK(crypto::Crc32(nullptr, 0) == 0);
}

static void TestCrypto() {
  crypto::Bytes key = crypto::RandomBytes(32);
  crypto::Bytes nonce = crypto::RandomBytes(12);
  crypto::Bytes aad = {0x01, 0x02, 0x03};
  crypto::Bytes plaintext = {'h', 'e', 'l', 'l', 'o'};
  printf("  random: key=%zu nonce=%zu\n", key.size(), nonce.size());
  fflush(stdout);

  crypto::Bytes blob = crypto::AesGcmEncrypt(key, nonce, plaintext, aad);
  printf("  gcm blob=%zu\n", blob.size());
  fflush(stdout);
  CHECK(blob.size() == 12 + 5 + 16);
  crypto::Bytes decrypted;
  CHECK(crypto::AesGcmDecrypt(key, blob, aad, &decrypted));
  CHECK(decrypted == plaintext);

  // Tampering with the ciphertext must fail authentication.
  if (blob.size() > 20) blob[20] ^= 1;
  CHECK(!crypto::AesGcmDecrypt(key, blob, aad, &decrypted));

  // Tampering with the AAD must fail too.
  if (blob.size() > 20) blob[20] ^= 1;
  crypto::Bytes aad2 = aad;
  aad2[0] ^= 1;
  CHECK(!crypto::AesGcmDecrypt(key, blob, aad2, &decrypted));

  // PBKDF2-HMAC-SHA256 vectors (verified against Python hashlib.pbkdf2_hmac):
  // P="password", S="salt", c=1   → 120fb6cffcf8b32c43e7225256c4f837…
  // P="password", S="salt", c=4096 → c5e478d59288c841aa530db6845c4c8d…
  printf("  pbkdf2...\n");
  fflush(stdout);
  crypto::Bytes k1 = crypto::Pbkdf2Sha256("password", crypto::Bytes{'s', 'a', 'l', 't'},
                                          1, 32);
  crypto::Bytes k = crypto::Pbkdf2Sha256("password", crypto::Bytes{'s', 'a', 'l', 't'},
                                         4096, 32);
  printf("  pbkdf2 out=%zu\n", k.size());
  fflush(stdout);
  const uint8_t expected_c1[] = {0x12, 0x0f, 0xb6, 0xcf, 0xfc, 0xf8, 0xb3, 0x2c};
  const uint8_t expected_4096[] = {0xc5, 0xe4, 0x78, 0xd5, 0x92, 0x88, 0xc8, 0x41};
  CHECK(k1.size() == 32);
  CHECK(memcmp(k1.data(), expected_c1, 8) == 0);
  CHECK(k.size() == 32);
  CHECK(memcmp(k.data(), expected_4096, 8) == 0);

  // HMAC-SHA256 RFC 4231 test case 2: key "Jefe", data "what do ya want...".
  const char* key_text = "Jefe";
  const char* msg_text =
      "what do ya want for nothing?";
  crypto::Bytes mac = crypto::HmacSha256(
      crypto::Bytes(key_text, key_text + 4),
      reinterpret_cast<const uint8_t*>(msg_text), strlen(msg_text));
  const uint8_t expected_mac[] = {0x5b, 0xdc, 0xc1, 0x46, 0xbf, 0x60, 0x75, 0x4e,
                                  0x6a, 0x04, 0x24, 0x26, 0x08, 0x95, 0x75, 0xc7,
                                  0x5a, 0x00, 0x3f, 0x08, 0x9d, 0x27, 0x39, 0x83,
                                  0x9d, 0xec, 0x58, 0xb9, 0x64, 0xec, 0x38, 0x43};
  CHECK(mac.size() == 32 && memcmp(mac.data(), expected_mac, 32) == 0);

  // Base64 roundtrip.
  const std::string b64 = crypto::Base64Encode(plaintext);
  crypto::Bytes round;
  CHECK(crypto::Base64Decode(b64, &round));
  CHECK(round == plaintext);

  // DPAPI roundtrip.
  crypto::Bytes secret = crypto::RandomBytes(48);
  crypto::Bytes protected_blob = crypto::DpapiProtect(secret);
  CHECK(!protected_blob.empty());
  crypto::Bytes unprotected;
  CHECK(crypto::DpapiUnprotect(protected_blob, &unprotected));
  CHECK(unprotected == secret);
}

static void TestFraming() {
  proto::PacketHeader h{};
  h.magic = proto::kMagic;
  h.type = proto::kTypeVideo;
  h.flags = proto::kFlagKeyframe | proto::kFlagEncrypted;
  h.seq = 123456;
  h.ts_us = 1720123456789123ULL;
  h.payload_len = 321;
  h.crc32 = 0xdeadbeef;

  uint8_t wire[proto::kHeaderSize];
  proto::PackHeader(wire, h);
  proto::PacketHeader back{};
  proto::UnpackHeader(wire, &back);
  CHECK(back.magic == h.magic);
  CHECK(back.type == h.type);
  CHECK(back.flags == h.flags);
  CHECK(back.seq == h.seq);
  CHECK(back.ts_us == h.ts_us);
  CHECK(back.payload_len == h.payload_len);
  CHECK(back.crc32 == h.crc32);
  CHECK(sizeof(proto::PacketHeader) == 28);
}

static void TestSharedFrameBuffer() {
  FrameProducer producer;
  CHECK(producer.Start(320, 240));

  std::vector<uint8_t> frame(320 * 240 * 3 / 2, 0x40);
  for (int i = 0; i < 7; ++i) {
    memset(frame.data(), i, frame.size());
    CHECK(producer.Publish(frame.data(), 320, 240, 1000 + i, i, ipc::kLiveFlag));
  }

  FrameConsumer consumer;
  CHECK(consumer.Attach());
  CHECK(consumer.Width() == 320 && consumer.Height() == 240);

  std::vector<uint8_t> out(320 * 240 * 3 / 2);
  uint64_t ts = 0;
  uint32_t vseq = 0, flags = 0;
  CHECK(consumer.GetLatest(100, out.data(), &ts, &vseq, &flags));
  CHECK(out[0] == 6);  // newest slot wins
  CHECK(ts == 1006);
  CHECK(vseq == 6);
  CHECK((flags & ipc::kLiveFlag) != 0);

  // Publish another frame; consumer should observe the new sequence only.
  memset(frame.data(), 7, frame.size());
  CHECK(producer.Publish(frame.data(), 320, 240, 1007, 7, ipc::kLiveFlag));
  CHECK(consumer.GetLatest(100, out.data(), &ts, &vseq, &flags));
  CHECK(out[0] == 7);

  producer.Stop();
}

int main() {
  // Route CRT asserts to stderr so CI runs fail fast without a modal dialog.
  _set_error_mode(_OUT_TO_STDERR);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_WARN, _CRTDBG_FILE_STDERR);

  printf("Test: JSON... "); fflush(stdout);
  TestJson();
  printf("ok\nTest: CRC32... "); fflush(stdout);
  TestCrc();
  printf("ok\nTest: Crypto... "); fflush(stdout);
  TestCrypto();
  printf("ok\nTest: Framing... "); fflush(stdout);
  TestFraming();
  printf("ok\nTest: SharedFrameBuffer... "); fflush(stdout);
  TestSharedFrameBuffer();
  printf("ok\n");
  if (g_failures == 0) {
    printf("ALL TESTS PASSED\n");
    return 0;
  }
  printf("%d TEST(S) FAILED\n", g_failures);
  return 1;
}
