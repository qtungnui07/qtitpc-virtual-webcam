# qtitpcwebcam Control Messages (v1)

Control packets (packet type 2, see streaming.md) carry exactly one UTF-8 JSON object
per packet. Every object has a `"t"` field naming the message. Unknown message types
are ignored. Unknown fields inside known types are ignored (forward compatibility).

All strings are UTF-8; numbers are JSON numbers; booleans are JSON booleans.

## Handshake

Sent by each side immediately after TCP connect, before anything else.

```json
// phone -> desktop
{"t":"hello","v":1,"proto":1,"app":"1.0.0","phone_id":"<b64 16B random, stable per phone>","device":"HUAWEI NOVA 2i","android":"8.0.0","paired":false}
```

```json
// desktop -> phone
{"t":"welcome","v":1,"proto":1,"app":"1.0.0","host":"DESKTOP-NAME"}
```

`paired` is `true` when the phone has a remembered trusted key for this desktop
(keyed by desktop id, see pairing.md). If both sides report an existing pairing they
may skip pairing and go straight to `start_stream`; otherwise one of the pairing
flows in pairing.md must complete first.

## Streaming control

```json
// desktop -> phone: start (only after pairing established)
{"t":"start_stream","profile":"standard","width":1280,"height":720,"fps":30,"bitrate_kbps":3000,"keyframe_interval_s":2}
```

```json
// phone -> desktop: accepted, encoder configured
{"t":"stream_started","profile":"standard","width":1280,"height":720,"fps":30,"bitrate_kbps":3000,"encoder":"OMX.h264.video.encoder"}
```

```json
// phone -> desktop: rejected (profile unsupported etc.)
{"t":"stream_rejected","code":402,"msg":"1080p60 unsupported by encoder"}
```

```json
// desktop -> phone
{"t":"stop_stream"}
// phone -> desktop
{"t":"stream_stopped"}
```

```json
// desktop -> phone: switch camera
{"t":"switch_camera","facing":"front"}
```

```json
// desktop -> phone: after packet loss
{"t":"request_keyframe"}
```

```json
// phone -> desktop: camera became unavailable (interrupt, permissions, screen-off policy)
{"t":"camera_interrupted","reason":"camera_in_use"}
```

Reasons: `camera_in_use`, `camera_disconnected`, `service_stopped`, `screen_policy`, `error`.

## Status

```json
// phone -> desktop, every 2 s while streaming
{"t":"stats","fps":29.8,"kbps":2950,"dropped":2,"enc_ms":6.4,"battery":87}
```

```json
// both directions, every 2 s (see streaming.md §5)
{"t":"ping","t0_us":12345678}
{"t":"pong","t0_us":12345678,"t1_us":12346001}
```

## Errors

```json
{"t":"error","code":400,"msg":"unpaired session cannot start stream"}
```

Codes: 400 bad request, 401 not paired, 402 unsupported profile, 429 busy,
500 internal error.

## Disconnect

```json
// either side, optional courtesy message before closing the socket
{"t":"bye","reason":"user_requested"}
```
