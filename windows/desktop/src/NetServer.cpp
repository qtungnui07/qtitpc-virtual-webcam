// qtitpcwebcam — TCP server & session implementation.
#include "NetServer.h"

#include <mswsock.h>

#include "Crypto.h"
#include "Log.h"

#pragma comment(lib, "ws2_32.lib")

namespace qtw {

namespace {
constexpr uint64_t kHeartbeatIntervalMs = 2000;
constexpr uint64_t kIdleTimeoutMs = 10000;

uint64_t NowUs() {
  FILETIME ft;
  GetSystemTimeAsFileTime(&ft);
  ULARGE_INTEGER li;
  li.HighPart = ft.dwHighDateTime;
  li.LowPart = ft.dwLowDateTime;
  return (li.QuadPart - 116444736000000000ULL) * 10;  // 100ns → us
}
}  // namespace

// ---------------------------------------------------------------- Session

Session::Session(SOCKET sock, const std::string& peer_ip, NetServer* server)
    : sock_(sock), peer_ip_(peer_ip), server_(server) {
  alive = true;
}

Session::~Session() { Close(); }

void Session::Start() { read_thread_ = std::thread([this] { ReadLoop(); }); }

void Session::Close() {
  // Only close the socket. Never join here: Close() may run on the read
  // thread itself (via ~Session when ReadLoop drops the last reference) or
  // concurrently from the UI thread — joining caused self-join/double-join
  // aborts. The read thread detaches its own thread in its epilogue instead.
  bool expected = false;
  if (closed_.compare_exchange_strong(expected, true)) {
    alive = false;
    shutdown(sock_, SD_BOTH);
    closesocket(sock_);
    sock_ = INVALID_SOCKET;
  }
}

bool Session::WaitFinished(unsigned timeout_ms) {
  const uint64_t deadline = GetTickCount64() + timeout_ms;
  while (!finished_.load()) {
    if (GetTickCount64() >= deadline) return false;
    Sleep(2);
  }
  return true;
}

bool Session::ReadExact(uint8_t* buf, size_t len) {
  size_t got = 0;
  while (got < len) {
    if (!alive) return false;
    const int r = recv(sock_, reinterpret_cast<char*>(buf + got),
                       static_cast<int>(len - got), 0);
    if (r <= 0) return false;
    got += static_cast<size_t>(r);
  }
  return true;
}

bool Session::WriteAll(const uint8_t* buf, size_t len) {
  size_t sent = 0;
  while (sent < len) {
    if (!alive) return false;
    const int r = send(sock_, reinterpret_cast<const char*>(buf + sent),
                       static_cast<int>(len - sent), 0);
    if (r <= 0) return false;
    sent += static_cast<size_t>(r);
  }
  return true;
}

bool Session::SendControl(const Json& msg) {
  if (!alive) return false;
  const std::string payload = msg.Dump();
  proto::PacketHeader h{};
  h.magic = proto::kMagic;
  h.type = proto::kTypeControl;
  h.seq = ++send_seq_;
  h.ts_us = NowUs();
  h.payload_len = static_cast<uint32_t>(payload.size());

  crypto::Bytes plain(payload.begin(), payload.end());
  crypto::Bytes wire_payload = crypto_.Encrypt(proto::kTypeControl, plain, h);
  h.flags |= crypto_.Enabled() ? proto::kFlagEncrypted : 0;
  h.payload_len = static_cast<uint32_t>(wire_payload.size());
  h.crc32 = crypto::Crc32(wire_payload.data(), wire_payload.size());

  // Size the wire buffer by the (possibly encrypted) payload length.
  std::vector<uint8_t> packet(proto::kHeaderSize + wire_payload.size());
  proto::PackHeader(packet.data(), h);
  memcpy(packet.data() + proto::kHeaderSize, wire_payload.data(), wire_payload.size());
  return WriteAll(packet.data(), packet.size());
}

bool Session::SendHeartbeat() {
  if (!alive) return false;
  proto::PacketHeader h{};
  h.magic = proto::kMagic;
  h.type = proto::kTypeHeartbeat;
  h.seq = ++send_seq_;
  h.ts_us = NowUs();
  h.payload_len = 0;
  h.crc32 = 0;
  uint8_t packet[proto::kHeaderSize];
  proto::PackHeader(packet, h);
  return WriteAll(packet, sizeof(packet));
}

bool Session::SendVideoPacket(const uint8_t* annexb, size_t len, bool keyframe) {
  if (!alive) return false;
  std::vector<uint8_t> payload(proto::kVideoSubHeader + len);
  const uint32_t vseq = ++send_seq_;  // desktop never streams in v1
  {
    std::lock_guard<std::mutex> lock(stats_mutex_);
    uint16_t fps_hint = static_cast<uint16_t>(stats_.fps_cfg ? stats_.fps_cfg : 30);
    uint8_t sub[proto::kVideoSubHeader];
    memcpy(sub, &vseq, 4);
    sub[4] = keyframe ? 1 : 0;
    sub[5] = 0;
    memcpy(sub + 6, &fps_hint, 2);
    memcpy(payload.data(), sub, proto::kVideoSubHeader);
  }
  memcpy(payload.data() + proto::kVideoSubHeader, annexb, len);

  proto::PacketHeader h{};
  h.magic = proto::kMagic;
  h.type = proto::kTypeVideo;
  h.flags = keyframe ? proto::kFlagKeyframe : 0;
  h.seq = ++send_seq_;
  h.ts_us = NowUs();
  crypto::Bytes plain(payload.begin(), payload.end());
  crypto::Bytes wire_payload = crypto_.Encrypt(proto::kTypeVideo, plain, h);
  h.flags |= crypto_.Enabled() ? proto::kFlagEncrypted : 0;
  h.payload_len = static_cast<uint32_t>(wire_payload.size());
  h.crc32 = crypto::Crc32(wire_payload.data(), wire_payload.size());

  std::vector<uint8_t> packet(proto::kHeaderSize + wire_payload.size());
  proto::PackHeader(packet.data(), h);
  memcpy(packet.data() + proto::kHeaderSize, wire_payload.data(), wire_payload.size());
  return WriteAll(packet.data(), packet.size());
}

void Session::ReadLoop() {
  Log::Line("Session opened from %s", peer_ip_.c_str());
  if (server_->cb_.OnSessionOpened) {
    auto self = shared_from_this();
    server_->cb_.OnSessionOpened(self);
  }

  std::vector<uint8_t> header(proto::kHeaderSize);
  uint64_t last_rx_ms = GetTickCount64();

  while (alive) {
    // 10 s idle timeout via socket timeout.
    DWORD so_ms = 10000;
    setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&so_ms),
               sizeof(so_ms));

    if (!ReadExact(header.data(), header.size())) break;
    last_rx_ms = GetTickCount64();

    proto::PacketHeader h{};
    proto::UnpackHeader(header.data(), &h);
    if (h.magic != proto::kMagic || h.payload_len > proto::kMaxPayload) {
      Log::Line("Protocol error from %s (magic/payload)", peer_ip_.c_str());
      break;
    }

    crypto::Bytes wire_payload(h.payload_len);
    if (h.payload_len > 0 && !ReadExact(wire_payload.data(), wire_payload.size())) break;

    if (h.payload_len > 0 &&
        crypto::Crc32(wire_payload.data(), wire_payload.size()) != h.crc32) {
      Log::Line("CRC mismatch from %s — closing", peer_ip_.c_str());
      break;
    }

    crypto::Bytes payload;
    if (h.flags & proto::kFlagEncrypted) {
      if (!crypto_.Decrypt(h.type, &wire_payload, h, &payload)) {
        Log::Line("Decrypt failed from %s — closing", peer_ip_.c_str());
        break;
      }
    } else {
      payload = std::move(wire_payload);
    }

    // Heartbeats: send our own on a 2 s cadence while receiving traffic.
    const uint64_t now_ms = GetTickCount64();
    if (now_ms - last_ping_ms_ >= kHeartbeatIntervalMs) {
      last_ping_ms_ = now_ms;
      SendHeartbeat();
    }
    if (now_ms - last_rx_ms > kIdleTimeoutMs) {
      Log::Line("Idle timeout from %s", peer_ip_.c_str());
      break;
    }

    switch (h.type) {
      case proto::kTypeVideo: {
        if (payload.size() < proto::kVideoSubHeader) break;
        uint32_t vseq;
        memcpy(&vseq, payload.data(), 4);
        (void)vseq;
        VideoPacket vp;
        vp.keyframe = (payload[4] & 1) != 0;
        vp.codec_config = (payload[4] & 2) != 0;
        vp.ts_us = h.ts_us;
        vp.recv_time_us = NowUs();
        vp.annexb.assign(payload.begin() + proto::kVideoSubHeader, payload.end());
        NoteVideoBytes(vp.annexb.size());
        if (server_->cb_.OnVideo) {
          auto self = shared_from_this();
          server_->cb_.OnVideo(self, vp);
        }
        break;
      }
      case proto::kTypeControl:
        DispatchControl(std::string(payload.begin(), payload.end()));
        break;
      case proto::kTypeHeartbeat:
        break;
      default:
        break;
    }
  }

  Log::Line("Session closed from %s", peer_ip_.c_str());
  alive = false;
  Close();  // release the socket even when recv broke without an explicit Close
  if (server_->cb_.OnSessionClosed) {
    auto self = shared_from_this();
    server_->cb_.OnSessionClosed(self);
  }
  if (server_) server_->RemoveSession(shared_from_this());
  // This thread may hold the last shared_ptr: detach so the destructor that
  // follows (still on this thread) never sees a joinable std::thread.
  if (read_thread_.joinable()) read_thread_.detach();
  finished_ = true;
}

void Session::DispatchControl(const std::string& payload) {
  bool ok = false;
  Json msg = Json::Parse(payload, &ok);
  if (!ok || !msg.IsObject()) return;
  const std::string type = msg.GetString("t", "");

  if (type == "hello") {
    HelloInfo info;
    info.phone_id = msg.GetString("phone_id", "");
    info.device_model = msg.GetString("device", "");
    info.android_version = msg.GetString("android", "");
    info.app_version = msg.GetString("app", "");
    info.paired = msg.GetBool("paired", false);
    hello_ = info;
    if (server_->cb_.OnHello) {
      auto self = shared_from_this();
      server_->cb_.OnHello(self, info);
    }
    return;
  }
  if (type == "ping") {
    HandlePing(msg);
    return;
  }
  if (type == "pong") {
    // Phone answering our ping: t0/t1 are phone clock; t2 was recorded when we
    // sent the ping, t3 is now (desktop clock).
    const double t0 = msg.GetNumber("t0_us", 0);
    const double t1 = msg.GetNumber("t1_us", 0);
    const double t2 = static_cast<double>(last_ping_t2_us_);
    const double t3 = static_cast<double>(NowUs());
    const int64_t offset = static_cast<int64_t>(((t0 + t1) - (t2 + t3)) / 2.0);
    const int64_t rtt = static_cast<int64_t>((t3 - t2) - (t1 - t0));
    SetClockOffset(offset);
    SetLastRtt(rtt);
    return;
  }
  if (type == "stream_started") {
    UpdateStreamInfo(msg);
  }
  if (type == "stats") {
    UpdateStats(msg);
  }
  if (type == "stop_stream") {
    SetStreaming(false);
  }
  if (type == "stream_stopped") {
    SetStreaming(false);
  }

  if (server_->cb_.OnControl) {
    auto self = shared_from_this();
    server_->cb_.OnControl(self, std::move(msg));
  }
}

void Session::HandlePing(const Json& msg) {
  Json pong = Json::Object();
  pong.Set("t", Json::String("pong"));
  pong.Set("t0_us", Json::Number(msg.GetNumber("t0_us", 0)));
  pong.Set("t1_us", Json::Number(NowUs()));
  SendControl(pong);
}

void Session::SendPing() {
  last_ping_t2_us_ = NowUs();
  Json ping = Json::Object();
  ping.Set("t", Json::String("ping"));
  ping.Set("t0_us", Json::Number(static_cast<double>(last_ping_t2_us_)));
  SendControl(ping);
}

Session::Stats Session::GetStats() const {
  std::lock_guard<std::mutex> lock(stats_mutex_);
  return stats_;
}

void Session::NoteVideoBytes(size_t n) {
  std::lock_guard<std::mutex> lock(stats_mutex_);
  stats_.video_bytes += n;
  ++stats_.video_frames;
  ++rate_window_bytes_;
  ++rate_window_frames_;
}

void Session::UpdateStreamInfo(const Json& msg) {
  std::lock_guard<std::mutex> lock(stats_mutex_);
  stats_.width = static_cast<int>(msg.GetNumber("width", 0));
  stats_.height = static_cast<int>(msg.GetNumber("height", 0));
  stats_.fps_cfg = static_cast<int>(msg.GetNumber("fps", 0));
  stats_.profile = msg.GetString("profile", "");
  SetStreaming(true);
}

void Session::UpdateStats(const Json& msg) {
  std::lock_guard<std::mutex> lock(stats_mutex_);
  stats_.dropped = static_cast<uint32_t>(msg.GetNumber("dropped", 0));
  stats_.enc_ms = msg.GetNumber("enc_ms", 0);
  stats_.battery = static_cast<int>(msg.GetNumber("battery", -1));
}

void Session::UpdateRates() {
  // Called externally (1 s cadence) to compute fps/kbps.
  std::lock_guard<std::mutex> lock(stats_mutex_);
  const uint64_t now = GetTickCount64();
  const uint64_t dt = now - rate_window_time_ms_;
  if (dt >= 500) {
    if (rate_window_time_ms_ != 0) {
      stats_.fps = rate_window_frames_ * 1000.0 / dt;
      stats_.kbps = rate_window_bytes_ * 8.0 / dt;
    }
    rate_window_bytes_ = 0;
    rate_window_frames_ = 0;
    rate_window_time_ms_ = now;
  }
}

bool Session::IsStreaming() const { return streaming_; }
void Session::SetStreaming(bool v) { streaming_ = v; }

// ---------------------------------------------------------------- NetServer

NetServer::NetServer(NetCallbacks cb) : cb_(std::move(cb)) {}

NetServer::~NetServer() { Stop(); }

bool NetServer::Start(uint16_t port) {
  port_ = port;
  listen_sock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (listen_sock_ == INVALID_SOCKET) return false;

  BOOL reuse = TRUE;
  setsockopt(listen_sock_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse),
             sizeof(reuse));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = INADDR_ANY;
  addr.sin_port = htons(port);
  if (bind(listen_sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    Log::Line("bind(%u) failed: %d", port, WSAGetLastError());
    closesocket(listen_sock_);
    listen_sock_ = INVALID_SOCKET;
    return false;
  }
  if (listen(listen_sock_, 4) != 0) {
    closesocket(listen_sock_);
    listen_sock_ = INVALID_SOCKET;
    return false;
  }
  running_ = true;
  accept_thread_ = std::thread([this] { AcceptLoop(); });
  Log::Line("Listening on TCP %u", port);
  return true;
}

void NetServer::Stop() {
  if (!running_.exchange(false)) return;
  if (listen_sock_ != INVALID_SOCKET) {
    closesocket(listen_sock_);
    listen_sock_ = INVALID_SOCKET;
  }
  if (accept_thread_.joinable()) accept_thread_.join();
  std::vector<std::shared_ptr<Session>> snapshot;
  {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    snapshot = sessions_;
  }
  for (auto& s : snapshot) s->Close();
  for (auto& s : snapshot) s->WaitFinished(3000);
  {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    sessions_.clear();
  }
}

void NetServer::AcceptLoop() {
  while (running_) {
    sockaddr_in peer{};
    int peer_len = sizeof(peer);
    const SOCKET s = accept(listen_sock_, reinterpret_cast<sockaddr*>(&peer),
                            &peer_len);
    if (s == INVALID_SOCKET) break;

    char ip[64] = {};
    inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof(ip));
    DWORD nodelay = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay),
               sizeof(nodelay));

    auto session = std::make_shared<Session>(s, ip, this);
    {
      std::lock_guard<std::mutex> lock(sessions_mutex_);
      sessions_.push_back(session);
    }
    session->Start();
  }
}

void NetServer::ForEachSession(
    const std::function<void(const std::shared_ptr<Session>&)>& fn) {
  std::lock_guard<std::mutex> lock(sessions_mutex_);
  for (auto& s : sessions_) fn(s);
}

void NetServer::RemoveSession(const std::shared_ptr<Session>& s) {
  std::lock_guard<std::mutex> lock(sessions_mutex_);
  for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
    if (it->get() == s.get()) {
      sessions_.erase(it);
      break;
    }
  }
}

std::shared_ptr<Session> NetServer::PrimarySession() const {
  std::lock_guard<std::mutex> lock(sessions_mutex_);
  if (!sessions_.empty()) return sessions_.back();
  return nullptr;
}

}  // namespace qtw
