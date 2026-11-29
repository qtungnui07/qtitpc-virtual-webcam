// qtitpcwebcam — shared frame buffer IPC between qtitpcwebcam Desktop
// (producer) and the virtual camera processes (DirectShow filter /
// Media Foundation camera, consumers).
//
// Layout: one file mapping holding a SharedHeader followed by N frame slots.
// Each slot = SlotHeader + NV12 frame bytes. The producer publishes frames
// round-robin; consumers snapshot the newest fully-written slot using a
// per-slot sequence number (seqlock), so no global mutex is needed.
#ifndef QTITPCWEBCAM_SHARED_FRAME_BUFFER_H
#define QTITPCWEBCAM_SHARED_FRAME_BUFFER_H

#include <windows.h>
#include <cstdint>
#include <string>

namespace qtw {

namespace ipc {
constexpr uint32_t kShmMagic = 0x53575451u;  // "QTWS" (little-endian)
constexpr uint32_t kShmVersion = 1;
constexpr uint32_t kPixelFormatNV12 = 1;
constexpr uint32_t kMaxSlots = 4;
constexpr uint32_t kPlaceholderFlag = 1;  // SlotHeader::flags
constexpr uint32_t kLiveFlag = 2;

// Named kernel objects (default local namespace: same session).
constexpr wchar_t kShmName[] = L"qtitpcwebcam_vc_shm";
constexpr wchar_t kFrameEventName[] = L"qtitpcwebcam_vc_frame_event";
constexpr wchar_t kShutdownEventName[] = L"qtitpcwebcam_vc_shutdown_event";

#pragma pack(push, 8)
struct SharedHeader {
  uint32_t magic;        // kShmMagic
  uint32_t version;      // kShmVersion
  uint32_t width;        // current negotiated width
  uint32_t height;       // current negotiated height
  uint32_t format;       // kPixelFormatNV12
  uint32_t frame_bytes;  // width*height*3/2
  uint32_t slot_count;   // <= kMaxSlots
  uint32_t slot_stride;  // sizeof(SlotHeader) + frame_bytes
  uint64_t producer_pid;
  uint64_t created_at_unix_ms;
  uint32_t reserved[4];
};

struct SlotHeader {
  volatile uint64_t seq;       // producer sequence; 0 = unused
  volatile uint32_t state;     // 0 = empty, 1 = writing, 2 = ready
  uint32_t width;
  uint32_t height;
  uint32_t format;
  uint32_t frame_bytes;
  uint64_t ts_us;              // decode timestamp, microseconds
  uint32_t vseq;               // streaming frame sequence
  uint32_t flags;              // kLiveFlag / kPlaceholderFlag
};
#pragma pack(pop)

inline uint8_t* SlotData(SlotHeader* s) { return reinterpret_cast<uint8_t*>(s) + sizeof(SlotHeader); }
inline size_t SlotStride(uint32_t frame_bytes) { return sizeof(SlotHeader) + frame_bytes; }
inline size_t TotalBytes(uint32_t slot_count, uint32_t frame_bytes) {
  return sizeof(SharedHeader) + static_cast<size_t>(slot_count) * SlotStride(frame_bytes);
}

// True when a producer has created the mapping with a compatible version.
bool ProducerAvailable();

}  // namespace ipc

// Producer: created by the desktop app; owns the mapping and events.
class FrameProducer {
 public:
  FrameProducer();
  ~FrameProducer();

  // Creates/opens the shared memory for frames of the given size.
  // Returns false with GetLastError() semantics on failure.
  bool Start(uint32_t width, uint32_t height);
  void Stop();  // sets the shutdown event and releases the mapping

  // Publishes one NV12 frame (data must be frame_bytes long). Thread-safe.
  bool Publish(const uint8_t* nv12, uint32_t width, uint32_t height,
               uint64_t ts_us, uint32_t vseq, uint32_t flags);

  bool Running() const { return mapping_ != nullptr; }
  uint32_t Width() const { return width_; }
  uint32_t Height() const { return height_; }

 private:
  HANDLE mapping_ = nullptr;
  HANDLE frame_event_ = nullptr;
  HANDLE shutdown_event_ = nullptr;
  ipc::SharedHeader* header_ = nullptr;
  uint8_t* base_ = nullptr;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  uint64_t seq_ = 0;
  uint32_t next_slot_ = 0;
};

// Consumer: used inside the virtual camera DLLs. Copies out the newest frame.
class FrameConsumer {
 public:
  FrameConsumer();
  ~FrameConsumer();

  // Attempts to attach to a running producer. Returns false if not present.
  bool Attach();
  void Detach();

  // Waits up to timeout_ms for a new frame (seq > last_seq) and copies it into
  // out (which must hold FrameBytes() bytes). Returns true if a frame was
  // copied. On success sets *ts_us, *vseq, *flags when non-null.
  bool GetLatest(uint32_t timeout_ms, uint8_t* out, uint64_t* ts_us,
                 uint32_t* vseq, uint32_t* flags);

  HANDLE ShutdownEvent() const { return shutdown_event_; }
  bool Attached() const { return mapping_ != nullptr; }
  uint32_t Width() const;
  uint32_t Height() const;
  uint32_t FrameBytes() const;

 private:
  bool TrySnapshot(uint8_t* out, uint64_t* ts_us, uint32_t* vseq, uint32_t* flags);

  HANDLE mapping_ = nullptr;
  HANDLE frame_event_ = nullptr;
  HANDLE shutdown_event_ = nullptr;
  uint8_t* base_ = nullptr;
  uint64_t last_seq_ = 0;
  uint32_t width_ = 0, height_ = 0, frame_bytes_ = 0;
};

}  // namespace qtw

#endif  // QTITPCWEBCAM_SHARED_FRAME_BUFFER_H
