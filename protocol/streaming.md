# qtitpcwebcam Streaming Protocol (v1)

Status: **implemented** (both Android and Windows sides follow this document).

## 1. Overview

qtitpcwebcam streams H.264 video from an Android device to a Windows machine over the
local Wi-Fi network. A **single TCP connection** carries both video and control traffic,
multiplexed by a typed packet header. Control traffic is never embedded inside video
packets; it travels in its own packet type with its own parser.

```
Android (client)                              Windows (server)
+-------------------------+                   +-------------------------+
| Camera2 -> MediaCodec   |                   | TCP listener :48011     |
| H.264 Annex-B           |   TCP 48011       | Control dispatcher      |
| Framer -> Socket  ----->| ----------------->| H.264 decoder (MF MFT)  |
|                         |                   | Preview + FrameProvider |
| UDP 48100 responder     |   UDP broadcast   | Discovery prober        |
| NSD: _qtitpcwebcam._tcp |   mDNS 5353       | mDNS querier            |
+-------------------------+                   +-------------------------+
```

The Android device is the **TCP client**: it initiates the connection to the Windows
receiver. This keeps inbound firewall rules on the phone unnecessary; the Windows side
shows one firewall prompt when the listener starts.

## 2. Packet framing (TCP payload)

Every packet on the wire starts with a fixed 28-byte header (all integers
**little-endian**):

| Offset | Size | Field        | Notes                                        |
|--------|------|--------------|----------------------------------------------|
| 0      | 4    | magic        | `0x31515457` (bytes `57 51 54 31`, "WQT1")   |
| 4      | 2    | type         | see below                                    |
| 6      | 2    | flags        | see below                                    |
| 8      | 4    | seq          | per-type monotonic counter, wraps at 2^32    |
| 12     | 8    | ts_us        | sender timestamp, microseconds               |
| 20     | 4    | payload_len  | must be <= 4 194 304 (4 MiB)                 |
| 24     | 4    | crc32        | CRC-32 (IEEE) of the raw payload bytes       |

### 2.1 Packet types

| Value | Name     | Direction      | Payload                                  |
|-------|----------|----------------|------------------------------------------|
| 1     | video    | phone → desktop| video sub-header + H.264 Annex-B bytes   |
| 2     | control  | both           | UTF-8 JSON object (see messages.md)      |
| 3     | heartbeat| both           | empty (header `ts_us` only)              |

### 2.2 Flags

| Bit | Mask  | Meaning                                            |
|-----|-------|----------------------------------------------------|
| 0   | 0x0001| video: access unit is an IDR keyframe              |
| 1   | 0x0002| video: payload is codec config (SPS/PPS record)    |
| 2   | 0x0004| payload is encrypted (section 4)                   |
| 3   | 0x0008| reserved (must be 0)                               |

### 2.3 Receiver requirements

- The receiver must buffer until at least the 28-byte header is available, then
  validate magic, type, `payload_len` and CRC before delivering the payload.
- On any validation failure the connection is closed (no resync): the framing is
  only ever paired with a properly ordered TCP stream.
- `payload_len` above the limit is a protocol error.

## 3. Video payload

Video payload (unencrypted view):

| Offset | Size | Field     | Notes                                        |
|--------|------|-----------|----------------------------------------------|
| 0      | 4    | vseq      | frame sequence number                        |
| 4      | 1    | vflags    | bit0 keyframe, bit1 codec-config             |
| 5      | 1    | reserved  | 0                                            |
| 6      | 2    | fps_hint  | encoder fps setting, informational           |
| 8      | ...  | data      | H.264 **Annex-B** (00 00 00 01 start codes)  |

- One packet carries **one access unit** (one frame) or one codec-config record.
- SPS/PPS: the phone sends a codec-config packet (`flags` bit1) whenever the encoder
  emits `BUFFER_FLAG_CODEC_CONFIG`. Encoders that inline SPS/PPS before IDR simply
  produce keyframe packets that already contain them; receivers must accept both.
- Timestamps: `ts_us` in the header is captured when the encoder output buffer is
  dequeued; it is the presentation origin used for latency estimation.
- Frame dropping: the phone may drop *non-keyframe* packets when its send queue is
  full (bounded queue). Dropped counts are reported via the `stats` control message.
  The receiver tolerates arbitrary loss of non-keyframe packets (decode errors are
  recovered at the next IDR); receivers request a keyframe after a loss with the
  `request_keyframe` control message.

## 4. Encryption (session)

When a session key has been established through pairing (see pairing.md), all video
and control packets are sent with flag bit2 set. Encrypted payload layout:

| Offset | Size   | Field                    |
|--------|--------|--------------------------|
| 0      | 12     | nonce                    |
| 12     | len-28 | ciphertext || 16-byte GCM tag |

- Cipher: **AES-256-GCM** (96-bit nonces, 128-bit tags).
- Nonce = 2-byte packet type (LE) || 2 zero bytes || 8-byte LE counter,
  starting at 0 per session, incremented once per encrypted packet of that type.
- AAD = the 28-byte packet header in its **pre-encryption form**: `flags`
  without the encrypted bit set and `payload_len` equal to the plaintext
  length (ciphertext length minus 28). Receivers reconstruct this canonical
  header before verifying.
- Key = 32-byte session key from pairing (PBKDF2-HMAC-SHA256, 100 000 iterations,
  16-byte random salt, PIN as UTF-8 password, via HKDF-SHA256 with info
  `"qtitpcwebcam-session-v1"`; see pairing.md).
- Both sides reset their send counters when a new session key is installed.
- Heartbeats are never encrypted (they carry no information and help detect stale
  connections before decryption state is needed).

## 5. Latency estimation

- `ping`/`pong` control messages (messages.md) run every 2 s on the established
  connection. From three round-trip timestamps the desktop estimates clock offset
  (NTP-style) and RTT; displayed latency = (receive_ts − capture_ts) − offset − rtt/2.
- The displayed number is **measured**, never a constant.

## 6. Reconnection

- Both sides send a heartbeat every 2 s; a side that has received nothing (including
  heartbeats) for 10 s closes the TCP connection.
- The phone reconnects with exponential backoff (1 s, 2 s, 4 s, … capped at 10 s)
  as long as the user has not stopped streaming. After each reconnect the desktop
  automatically resumes the previously negotiated profile.
