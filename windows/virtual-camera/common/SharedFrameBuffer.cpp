// qtitpcwebcam — shared frame buffer IPC implementation.
#include "SharedFrameBuffer.h"

namespace qtw {

namespace {
constexpr uint32_t kSlotEmpty = 0;
constexpr uint32_t kSlotWriting = 1;
constexpr uint32_t kSlotReady = 2;
}  // namespace

namespace ipc {

bool ProducerAvailable() {
  HANDLE m = OpenFileMappingW(FILE_MAP_READ, FALSE, kShmName);
  if (!m) return false;
  void* v = MapViewOfFile(m, FILE_MAP_READ, 0, 0, sizeof(SharedHeader));
  bool ok = false;
  if (v) {
    const SharedHeader* h = static_cast<const SharedHeader*>(v);
    ok = h->magic == kShmMagic && h->version == kShmVersion;
    UnmapViewOfFile(v);
  }
  CloseHandle(m);
  return ok;
}

}  // namespace ipc

// ---------------------------------------------------------------- FrameProducer

FrameProducer::FrameProducer() = default;

FrameProducer::~FrameProducer() { Stop(); }

bool FrameProducer::Start(uint32_t width, uint32_t height) {
  if (mapping_) return true;
  width_ = width;
  height_ = height;
  const uint32_t frame_bytes = width * height * 3 / 2;

  mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                static_cast<DWORD>(ipc::TotalBytes(ipc::kMaxSlots, frame_bytes)),
                                ipc::kShmName);
  if (!mapping_) return false;

  base_ = static_cast<uint8_t*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, 0));
  if (!base_) {
    CloseHandle(mapping_);
    mapping_ = nullptr;
    return false;
  }

  auto* h = reinterpret_cast<ipc::SharedHeader*>(base_);
  ZeroMemory(h, sizeof(*h));
  h->magic = ipc::kShmMagic;
  h->version = ipc::kShmVersion;
  h->width = width;
  h->height = height;
  h->format = ipc::kPixelFormatNV12;
  h->frame_bytes = frame_bytes;
  h->slot_count = ipc::kMaxSlots;
  h->slot_stride = static_cast<uint32_t>(ipc::SlotStride(frame_bytes));
  h->producer_pid = GetCurrentProcessId();
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  ULARGE_INTEGER li;
  li.HighPart = ft.dwHighDateTime;
  li.LowPart = ft.dwLowDateTime;
  h->created_at_unix_ms = (li.QuadPart - 116444736000000000ULL) / 10000ULL;

  frame_event_ = CreateEventW(nullptr, FALSE, FALSE, ipc::kFrameEventName);
  shutdown_event_ = CreateEventW(nullptr, TRUE, FALSE, ipc::kShutdownEventName);
  if (!frame_event_ || !shutdown_event_) {
    Stop();
    return false;
  }
  return true;
}

void FrameProducer::Stop() {
  if (shutdown_event_) SetEvent(shutdown_event_);
  if (base_) { UnmapViewOfFile(base_); base_ = nullptr; }
  header_ = nullptr;
  if (mapping_) { CloseHandle(mapping_); mapping_ = nullptr; }
  if (frame_event_) { CloseHandle(frame_event_); frame_event_ = nullptr; }
  if (shutdown_event_) { CloseHandle(shutdown_event_); shutdown_event_ = nullptr; }
}

bool FrameProducer::Publish(const uint8_t* nv12, uint32_t width, uint32_t height,
                            uint64_t ts_us, uint32_t vseq, uint32_t flags) {
  if (!mapping_ || !base_ || !nv12) return false;
  auto* h = reinterpret_cast<ipc::SharedHeader*>(base_);
  if (width != h->width || height != h->height) {
    // Resolution changed: renegotiate by recreating the mapping.
    Stop();
    if (!Start(width, height)) return false;
    h = reinterpret_cast<ipc::SharedHeader*>(base_);
  }
  const uint32_t frame_bytes = width * height * 3 / 2;
  uint8_t* slot_base = base_ + sizeof(ipc::SharedHeader) +
                       static_cast<size_t>(next_slot_) * h->slot_stride;
  auto* slot = reinterpret_cast<ipc::SlotHeader*>(slot_base);

  slot->state = kSlotWriting;  // release store (volatile + interlocked below)
  memcpy(ipc::SlotData(slot), nv12, frame_bytes);
  slot->width = width;
  slot->height = height;
  slot->format = ipc::kPixelFormatNV12;
  slot->frame_bytes = frame_bytes;
  slot->ts_us = ts_us;
  slot->vseq = vseq;
  slot->flags = flags;
  slot->seq = ++seq_;          // publish: consumers read seq last
  slot->state = kSlotReady;

  next_slot_ = (next_slot_ + 1) % h->slot_count;
  SetEvent(frame_event_);
  MemoryBarrier();
  return true;
}

// ---------------------------------------------------------------- FrameConsumer

FrameConsumer::FrameConsumer() = default;

FrameConsumer::~FrameConsumer() { Detach(); }

bool FrameConsumer::Attach() {
  if (mapping_) return true;
  if (!ipc::ProducerAvailable()) return false;

  mapping_ = OpenFileMappingW(FILE_MAP_READ, FALSE, ipc::kShmName);
  if (!mapping_) return false;
  base_ = static_cast<uint8_t*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, 0));
  if (!base_) {
    CloseHandle(mapping_);
    mapping_ = nullptr;
    return false;
  }
  auto* h = reinterpret_cast<const ipc::SharedHeader*>(base_);
  width_ = h->width;
  height_ = h->height;
  frame_bytes_ = h->frame_bytes;
  frame_event_ = OpenEventW(SYNCHRONIZE, FALSE, ipc::kFrameEventName);
  shutdown_event_ = OpenEventW(SYNCHRONIZE, FALSE, ipc::kShutdownEventName);
  last_seq_ = 0;
  return true;
}

void FrameConsumer::Detach() {
  if (base_) { UnmapViewOfFile(base_); base_ = nullptr; }
  if (mapping_) { CloseHandle(mapping_); mapping_ = nullptr; }
  if (frame_event_) { CloseHandle(frame_event_); frame_event_ = nullptr; }
  if (shutdown_event_) { CloseHandle(shutdown_event_); shutdown_event_ = nullptr; }
  width_ = height_ = frame_bytes_ = 0;
}

uint32_t FrameConsumer::Width() const { return width_; }
uint32_t FrameConsumer::Height() const { return height_; }
uint32_t FrameConsumer::FrameBytes() const { return frame_bytes_; }

bool FrameConsumer::GetLatest(uint32_t timeout_ms, uint8_t* out, uint64_t* ts_us,
                              uint32_t* vseq, uint32_t* flags) {
  if (!mapping_ && !Attach()) return false;

  // Fast path: newest slot already newer than last_seq_.
  if (TrySnapshot(out, ts_us, vseq, flags)) return true;
  if (timeout_ms == 0) return false;

  // Reattach in case the producer recreated the mapping (resolution change).
  if (width_ != Width() || !ipc::ProducerAvailable()) {
    Detach();
    if (!Attach()) return false;
    if (TrySnapshot(out, ts_us, vseq, flags)) return true;
  }

  HANDLE ev = frame_event_;
  if (!ev) return false;
  const DWORD wait = WaitForSingleObject(ev, timeout_ms);
  if (wait != WAIT_OBJECT_0 && wait != WAIT_TIMEOUT) return false;
  return TrySnapshot(out, ts_us, vseq, flags);
}

bool FrameConsumer::TrySnapshot(uint8_t* out, uint64_t* ts_us, uint32_t* vseq,
                                uint32_t* flags) {
  if (!base_) return false;
  auto* h = reinterpret_cast<const ipc::SharedHeader*>(base_);
  if (h->magic != ipc::kShmMagic || h->version != ipc::kShmVersion) return false;
  if (h->frame_bytes != frame_bytes_) {  // mapping recreated with new size
    Detach();
    return false;
  }

  ipc::SlotHeader* best = nullptr;
  for (uint32_t i = 0; i < h->slot_count; ++i) {
    auto* slot = reinterpret_cast<ipc::SlotHeader*>(
        base_ + sizeof(ipc::SharedHeader) + static_cast<size_t>(i) * h->slot_stride);
    if (slot->state != kSlotReady) continue;
    if (!best || slot->seq > best->seq) best = slot;
  }
  if (!best || best->seq == 0 || best->seq <= last_seq_) return false;
  if (best->frame_bytes != frame_bytes_) return false;

  // Seqlock read: copy, then verify the slot was not overwritten meanwhile.
  const uint64_t seq_before = best->seq;
  const uint32_t state_before = best->state;
  memcpy(out, ipc::SlotData(best), frame_bytes_);
  MemoryBarrier();
  if (best->seq != seq_before || best->state != state_before) return false;

  last_seq_ = seq_before;
  if (ts_us) *ts_us = best->ts_us;
  if (vseq) *vseq = best->vseq;
  if (flags) *flags = best->flags;
  return true;
}

}  // namespace qtw
