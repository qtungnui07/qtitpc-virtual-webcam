# qtitpcwebcam Discovery & Pairing (v1)

Status: **implemented**.

## 1. Device discovery

Two independent mechanisms; the desktop tries both and merges results.

### 1.1 mDNS / DNS-SD (primary)

- The Android app registers a service with Android `NsdManager`:
  - service type: `_qtitpcwebcam._tcp.local.`
  - service name: device model (e.g. `HUAWEI NOVA 2i`)
  - port: the phone's TCP control port (always 48011)
  - TXT record: `v=1`, `app=<version>`, `model=<model>`
- The Windows desktop runs a minimal mDNS querier on UDP 5353 (multicast group
  `224.0.0.251`), sending a PTR query for `_qtitpcwebcam._tcp.local.` every 2 s and
  resolving SRV/A/TXT answers from unicast/multicast responses.

### 1.2 UDP broadcast (fallback)

Some APs filter multicast; a plain broadcast fallback is provided.

- Windows broadcasts a UDP datagram to port 48100 on all IPv4 interfaces every 2 s:
  `{"t":"qt-discover-v1","host":"DESKTOP-PC","tcp_port":48011}`
- The Android app listens on 48100 and replies **unicast** to the sender's source
  address only while not connected to a desktop:
  `{"t":"qt-advertise-v1","device":"HUAWEI NOVA 2i","tcp_port":48011,"app":"1.0.0","paired":false}`
- The desktop advertises itself in its device list for 15 s after the last reply.

### 1.3 Manual IP

Both apps always allow manual IP entry (desktop) / reading the phone's IP
(Android home screen shows it). No discovery is required to connect.

## 2. Security model

- A phone **never** accepts `start_stream` from an unpaired desktop, and requires
  explicit on-screen user confirmation for the first connection from any desktop.
- Desktops are identified by a stable **desktop id**: a random 16-byte value
  generated on first launch, persisted on the desktop, and sent inside
  `pairing_begin` (field `desktop_id`, base64). Phones are identified the same
  way: a random 16-byte `phone_id` sent inside `hello`.
- Trusted-device records:
  - Desktop: keyed by `phone_id` — `{phone_id, device_name, salt, session_key}`
    stored encrypted with **DPAPI** (`CryptProtectData`, user scope).
  - Phone: keyed by `desktop_id` — `{desktop_id, host_name, salt, session_key}`
    — session key wrapped with an **AndroidKeyStore** AES key (hardware-backed
    where available).
- Pairing secrets (PIN, session keys) are never logged.
- The phone's TCP listener side is the *client* here; the desktop's listener binds to
  `0.0.0.0:48011` but any session that fails pairing is closed after 3 attempts.

## 3. First-time pairing (PIN)

The desktop discovers a phone, connects, exchanges `hello`/`welcome`, and starts:

1. desktop → phone: `{"t":"pairing_begin","desktop_id":"<b64 16B>","host":"DESKTOP-PC"}`
2. The phone shows a confirmation dialog and generates a **6-digit PIN**, displays it.
3. phone → desktop: `{"t":"pairing_salt","salt_b64":"<16B b64>","proof_b64":"<32B b64>"}`
   - `key   = HKDF-SHA256(PBKDF2-HMAC-SHA256(pin_utf8, salt, 100000, 32B), salt, info="qtitpcwebcam-session-v1", 32B)`
     (salt is also the HKDF salt; no HKDF extractor needed, use salt=salt,
     ikm=PBKDF2 output, info as above)
   - `proof = HMAC-SHA256(key, "qtitpcwebcam-pair-v1")`
4. The user types the PIN on the desktop. The desktop derives `key'` and checks the
   proof. Mismatch → desktop → phone: `{"t":"pairing_failed","attempts_left":2}`;
   after 3 failures the phone ends the pairing session (new PIN required).
   Match → desktop → phone: `{"t":"pairing_ok"}`
5. Both sides store the trusted-device record (section 2) and switch the connection
   to encrypted mode (streaming.md §4) starting with the next packet.

Both sides must implement **exactly**: PBKDF2-HMAC-SHA256(100 000 iterations, 32-byte
output), HKDF-SHA256 (salt = salt, info = `"qtitpcwebcam-session-v1"`, 32-byte output)
and HMAC-SHA256 over the exact ASCII string `qtitpcwebcam-pair-v1`.

## 4. QR pairing (optional convenience, v1)

The phone home screen can render the pairing payload as a QR code:

```
qtitpcwebcam://pair?ip=<phone ip>&port=48011&id=<desktop? none on phone>
```

Scanning it on the desktop (or typing the URL) pre-fills manual connect. It does not
replace the PIN proof — encryption always requires the PIN step.

## 5. Re-pairing / trusted reconnect

- Phone `hello.paired=true` + desktop has a record for that `desktop_id`:
  both sides use the stored session key and start encrypted immediately
  (desktop → phone: `{"t":"pairing_ok","reused":true}` after `hello`/`welcome`).
- If decryption fails on the first packets (key rotated), both sides fall back to a
  fresh PIN pairing.
- Explicit unpair: the phone's home screen lists trusted desktops with a Forget
  button; the desktop settings dialog has the equivalent list.
