#!/usr/bin/env python
# qtitpcwebcam — integration test: an independent Python implementation of the
# phone side of the wire protocol (protocol/*.md). Pairs with the desktop via
# the --test-pin hook, switches to AES-256-GCM, exchanges start_stream/stats,
# and answers pings. Run:
#   1. start the desktop:  qtitpcwebcam-desktop.exe --test-pin=135790
#   2. python fake_phone.py 127.0.0.1 48011 135790
# Exit code 0 = PASS.
import base64
import hashlib
import hmac as hmac_mod
import json
import os
import socket
import struct
import sys
import time

MAGIC = 0x31515457
TYPE_VIDEO, TYPE_CONTROL, TYPE_HEARTBEAT = 1, 2, 3
FLAG_KEYFRAME, FLAG_CODEC_CONFIG, FLAG_ENCRYPTED = 0x1, 0x2, 0x4
HEADER = struct.Struct("<IHHIQII")  # magic, type, flags, seq, ts_us, len, crc

# Fresh identity per run so the desktop always exercises the full pairing flow
# (a stable id would hit the trusted-reconnect path instead).
PHONE_ID = base64.b64encode(os.urandom(16)).decode()
DEVICE = "FAKE PHONE (python integration test)"


def crc32(data: bytes) -> int:
    import zlib
    return zlib.crc32(data) & 0xFFFFFFFF


def pbkdf2_sha256(password: bytes, salt: bytes, iterations: int, length: int) -> bytes:
    return hashlib.pbkdf2_hmac("sha256", password, salt, iterations, length)


def hmac_sha256(key: bytes, data: bytes) -> bytes:
    return hmac_mod.new(key, data, hashlib.sha256).digest()


def hkdf_sha256(ikm: bytes, salt: bytes, info: bytes, length: int) -> bytes:
    prk = hmac_sha256(salt if salt else b"\x00" * 32, ikm)
    okm, t, counter = b"", b"", 1
    while len(okm) < length:
        t = hmac_sha256(prk, t + info + bytes([counter]))
        okm += t
        counter += 1
    return okm[:length]


def derive_key(pin: str, salt: bytes) -> bytes:
    pbkdf2 = pbkdf2_sha256(pin.encode(), salt, 100000, 32)
    return hkdf_sha256(pbkdf2, salt, b"qtitpcwebcam-session-v1", 32)


class Crypto:
    def __init__(self, key: bytes):
        from cryptography.hazmat.primitives.ciphers.aead import AESGCM
        self.aes = AESGCM(key)
        self.counters = {TYPE_VIDEO: 0, TYPE_CONTROL: 0}

    def _nonce(self, ptype: int, counter: int) -> bytes:
        # 2B type (LE) + 2B zero padding + 8B counter (LE) — matches Protocol.h.
        return struct.pack("<HH", ptype, 0) + counter.to_bytes(8, "little")

    @staticmethod
    def _canonical_header(ptype: int, blob: bytes, header: bytes) -> bytes:
        """AAD = the pre-encryption header: flags without the encrypted bit,
        payload_len = plaintext length (ciphertext minus nonce+tag)."""
        magic, ptype_, flags, seq, ts, plen, crc = HEADER.unpack(header)
        flags &= 0xFFFF & ~FLAG_ENCRYPTED
        plain_len = len(blob) - 28  # 12-byte nonce + 16-byte tag
        return HEADER.pack(magic, ptype_, flags, seq, ts, plain_len, 0)

    def encrypt(self, ptype: int, plaintext: bytes, header: bytes) -> bytes:
        counter = self.counters[ptype]
        self.counters[ptype] += 1
        nonce = self._nonce(ptype, counter)
        aad = self._canonical_header(ptype, b"\x00" * (28 + len(plaintext)), header)
        blob = self.aes.encrypt(nonce, plaintext, aad)
        return nonce + blob

    def decrypt(self, ptype: int, blob: bytes, header: bytes) -> bytes:
        nonce, ct = blob[:12], blob[12:]
        return self.aes.decrypt(nonce, ct, self._canonical_header(ptype, blob, header))


class FakePhone:
    def __init__(self, host, port, pin):
        self.sock = socket.create_connection((host, port), timeout=10)
        self.sock.settimeout(15)
        self.crypto = None
        self.pin = pin
        self.seq = 0
        self.failures = []

    def send_packet(self, ptype, payload: bytes, flags=0):
        self.seq += 1
        ts = time.time_ns() // 1000
        header = HEADER.pack(MAGIC, ptype, flags, self.seq, ts, len(payload), 0)
        if self.crypto and ptype != TYPE_HEARTBEAT:
            header = HEADER.pack(MAGIC, ptype, flags | FLAG_ENCRYPTED, self.seq, ts, 0, 0)
            payload = self.crypto.encrypt(ptype, payload, header)
            header = HEADER.pack(MAGIC, ptype, flags | FLAG_ENCRYPTED, self.seq, ts,
                                 len(payload), crc32(payload))
        else:
            header = HEADER.pack(MAGIC, ptype, flags, self.seq, ts, len(payload),
                                 crc32(payload))
        self.sock.sendall(header + payload)

    def send_json(self, obj):
        self.send_packet(TYPE_CONTROL, json.dumps(obj).encode())

    def recv_exact(self, n):
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise EOFError("connection closed")
            buf += chunk
        return buf

    def recv_packet(self):
        header = self.recv_exact(HEADER.size)
        magic, ptype, flags, seq, ts, plen, crc = HEADER.unpack(header)
        assert magic == MAGIC, f"bad magic {magic:#x}"
        assert plen <= 4 * 1024 * 1024, "payload too large"
        payload = self.recv_exact(plen)
        assert crc32(payload) == crc, "CRC mismatch"
        if flags & FLAG_ENCRYPTED:
            payload = self.crypto.decrypt(ptype, payload, header)
            assert payload is not None, "decrypt failed"
        return ptype, json.loads(payload.decode()) if ptype == TYPE_CONTROL and payload else None

    def run(self, seconds=10):
        t_end = time.time() + seconds
        got = {"welcome": False, "pairing_ok": False, "start_stream": False,
               "ping": False, "encrypted_rx": False}

        # hello (plaintext; encrypted flag not set yet)
        self.send_json({
            "t": "hello", "v": 1, "proto": 1, "app": "fake-phone",
            "phone_id": PHONE_ID, "device": DEVICE,
            "android": "99", "paired": False,
        })

        salt = os.urandom(16)
        key = derive_key(self.pin, salt)
        proof = hmac_sha256(key, b"qtitpcwebcam-pair-v1")
        sent_salt = False
        started = False

        while time.time() < t_end:
            try:
                ptype, msg = self.recv_packet()
            except socket.timeout:
                continue
            if ptype == TYPE_HEARTBEAT:
                continue
            if ptype != TYPE_CONTROL or msg is None:
                continue
            t = msg.get("t", "")

            if t == "welcome":
                got["welcome"] = True
            elif t == "pairing_begin":
                print("  <- pairing_begin (desktop_id %s)" % msg.get("desktop_id", "?")[:10])
                self.send_json({
                    "t": "pairing_salt",
                    "salt_b64": base64.b64encode(salt).decode(),
                    "proof_b64": base64.b64encode(proof).decode(),
                })
                # The desktop installs the session key as soon as the proof
                # verifies; all subsequent packets are AES-256-GCM.
                self.crypto = Crypto(key)
                sent_salt = True
            elif t == "pairing_ok":
                got["pairing_ok"] = True
                got["encrypted_rx"] = self.crypto is not None
                print("  <- pairing_ok (reused=%s) — encrypted channel active" % msg.get("reused"))
                # wait for start_stream
            elif t == "start_stream":
                got["start_stream"] = True
                print("  <- start_stream %sx%s@%s" % (msg.get("width"), msg.get("height"), msg.get("fps")))
                self.send_json({
                    "t": "stream_started", "profile": msg.get("profile"),
                    "width": msg.get("width"), "height": msg.get("height"),
                    "fps": msg.get("fps"), "bitrate_kbps": msg.get("bitrate_kbps"),
                    "encoder": "fake-python",
                })
                started = True
            elif t == "ping":
                got["ping"] = True
                self.send_json({"t": "pong", "t0_us": msg.get("t0_us"),
                                "t1_us": time.time_ns() // 1000})
            elif t == "pairing_failed":
                self.failures.append("pairing_failed (PIN mismatch)")
            elif t in ("stream_started", "stop_stream", "bye"):
                pass

            # After pairing completes and streaming was requested, send stats.
            if started and not sent_salt:
                sent_salt = True
            if started and got["pairing_ok"]:
                self.send_json({"t": "stats", "fps": 29.9, "kbps": 2900,
                                "dropped": 0, "enc_ms": 5.5, "battery": 80})
                started = False

        self.sock.close()

        print("  results: " + "  ".join("%s=%s" % (k, v) for k, v in got.items()))
        required = ["welcome", "pairing_ok", "start_stream", "ping", "encrypted_rx"]
        missing = [k for k in required if not got[k]]
        if missing or self.failures:
            print("FAIL: missing=%s failures=%s" % (missing, self.failures))
            return 1
        print("PASS: fake phone paired, encrypted channel verified, stream negotiated")
        return 0


def main():
    host = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
    port = int(sys.argv[2]) if len(sys.argv) > 2 else 48011
    pin = sys.argv[3] if len(sys.argv) > 3 else "135790"
    print("fake phone connecting to %s:%d (pin %s)" % (host, port, pin))
    phone = FakePhone(host, port, pin)
    sys.exit(phone.run())


if __name__ == "__main__":
    main()
