// qtitpcwebcam — discovery implementation (mDNS + UDP broadcast).
#include "Discovery.h"

#include "Json.h"
#include "Log.h"

#pragma comment(lib, "ws2_32.lib")

namespace qtw {

namespace {

constexpr uint16_t kMdnsPort = 5353;
constexpr uint16_t kBcastPort = 48100;
constexpr const char* kMdnsServiceName = "_qtitpcwebcam._tcp.local";
constexpr uint32_t kMdnsGroup = 0xFB0000E0;  // 224.0.0.251 network order
constexpr uint64_t kDeviceTtlMs = 15000;

uint64_t NowMs() { return GetTickCount64(); }

std::string IpFromAddr(const sockaddr_in& from) {
  char buf[64] = {};
  inet_ntop(AF_INET, &from.sin_addr, buf, sizeof(buf));
  return buf;
}

// ---- minimal DNS name encoding/decoding for mDNS -------------------

std::string EncodeName(const std::string& dotted) {
  std::string out;
  std::string part;
  for (size_t i = 0; i <= dotted.size(); ++i) {
    if (i == dotted.size() || dotted[i] == '.') {
      if (!part.empty()) {
        out.push_back(static_cast<char>(part.size()));
        out += part;
        part.clear();
      }
    } else {
      part.push_back(dotted[i]);
    }
  }
  out.push_back('\0');
  return out;
}

// Decode a possibly-compressed DNS name. Returns bytes consumed (0 on error).
size_t DecodeName(const uint8_t* msg, size_t msg_len, size_t offset, std::string* out) {
  size_t consumed = 0;
  bool jumped = false;
  size_t cursor = offset;
  size_t jump_pos = 0;
  std::string name;
  int guard = 0;
  for (;;) {
    if (cursor >= msg_len || ++guard > 64) return 0;
    const uint8_t len = msg[cursor];
    if (len == 0) {
      if (!jumped) consumed = cursor + 1 - offset;
      break;
    }
    if ((len & 0xC0) == 0xC0) {
      if (cursor + 1 >= msg_len) return 0;
      const uint16_t ptr = static_cast<uint16_t>(((len & 0x3F) << 8) | msg[cursor + 1]);
      if (!jumped) {
        consumed = cursor + 2 - offset;
        jumped = true;
        jump_pos = cursor;
      }
      cursor = ptr;
      continue;
    }
    if (cursor + 1 + len > msg_len) return 0;
    if (!name.empty()) name.push_back('.');
    name.append(reinterpret_cast<const char*>(msg + cursor + 1), len);
    cursor += 1 + len;
  }
  (void)jump_pos;
  if (out) *out = name;
  return consumed;
}

}  // namespace

// ---------------------------------------------------------------- lifecycle

Discovery::Discovery() = default;

Discovery::~Discovery() { Stop(); }

bool Discovery::Start() {
  if (running_) return true;
  running_ = true;

  // mDNS socket.
  mdns_sock_ = socket(AF_INET, SOCK_DGRAM, 0);
  if (mdns_sock_ != INVALID_SOCKET) {
    BOOL reuse = TRUE;
    setsockopt(mdns_sock_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse),
               sizeof(reuse));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(kMdnsPort);
    if (bind(mdns_sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
      ip_mreq mreq{};
      mreq.imr_multiaddr.s_addr = kMdnsGroup;
      mreq.imr_interface.s_addr = INADDR_ANY;
      setsockopt(mdns_sock_, IPPROTO_IP, IP_ADD_MEMBERSHIP,
                 reinterpret_cast<const char*>(&mreq), sizeof(mreq));
    } else {
      Log::Line("mDNS bind failed (port %u busy?) — falling back to broadcast only",
                kMdnsPort);
      closesocket(mdns_sock_);
      mdns_sock_ = INVALID_SOCKET;
    }
  }

  // Broadcast socket.
  bcast_sock_ = socket(AF_INET, SOCK_DGRAM, 0);
  if (bcast_sock_ != INVALID_SOCKET) {
    BOOL bcast = TRUE;
    setsockopt(bcast_sock_, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast),
               sizeof(bcast));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = 0;
    bind(bcast_sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  }

  mdns_thread_ = std::thread([this] { MdnsLoop(); });
  bcast_thread_ = std::thread([this] { BroadcastLoop(); });
  return true;
}

void Discovery::Stop() {
  if (!running_.exchange(false)) return;
  if (mdns_sock_ != INVALID_SOCKET) closesocket(mdns_sock_);
  if (bcast_sock_ != INVALID_SOCKET) closesocket(bcast_sock_);
  if (mdns_thread_.joinable()) mdns_thread_.join();
  if (bcast_thread_.joinable()) bcast_thread_.join();
  mdns_sock_ = bcast_sock_ = INVALID_SOCKET;
}

// ---------------------------------------------------------------- mDNS

void Discovery::MdnsLoop() {
  while (running_) {
    if (mdns_sock_ != INVALID_SOCKET) MdnsSendQuery();

    const uint64_t deadline = NowMs() + 2000;
    while (running_ && NowMs() < deadline) {
      uint8_t buf[2048];
      sockaddr_in from{};
      int from_len = sizeof(from);
      fd_set fds;
      FD_ZERO(&fds);
      if (mdns_sock_ == INVALID_SOCKET) break;
      FD_SET(mdns_sock_, &fds);
      timeval tv{0, 200 * 1000};
      const int sel = select(0, &fds, nullptr, nullptr, &tv);
      if (sel <= 0) continue;
      const int n = recvfrom(mdns_sock_, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                             reinterpret_cast<sockaddr*>(&from), &from_len);
      if (n > 0) MdnsHandlePacket(buf, static_cast<size_t>(n), from);
    }
  }
}

void Discovery::MdnsSendQuery() {
  // PTR query for _qtitpcwebcam._tcp.local
  std::vector<uint8_t> pkt;
  pkt.push_back(0);
  pkt.push_back(0);          // id = 0 (mDNS)
  pkt.push_back(0x00);
  pkt.push_back(0x00);       // flags = standard query
  pkt.push_back(0);
  pkt.push_back(1);          // qdcount = 1
  for (int i = 0; i < 6; ++i) pkt.push_back(0);  // an/ns/arcount = 0

  const std::string qname = EncodeName(kMdnsServiceName);
  pkt.insert(pkt.end(), qname.begin(), qname.end());
  pkt.push_back(0x00);
  pkt.push_back(0x0C);       // qtype = PTR
  pkt.push_back(0x00);
  pkt.push_back(0x01);       // qclass = IN

  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_addr.s_addr = kMdnsGroup;
  dst.sin_port = htons(kMdnsPort);
  sendto(mdns_sock_, reinterpret_cast<const char*>(pkt.data()), static_cast<int>(pkt.size()),
         0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
}

void Discovery::MdnsHandlePacket(const uint8_t* data, size_t len, const sockaddr_in& from) {
  if (len < 12) return;
  const uint16_t flags = (data[2] << 8) | data[3];
  const bool response = (flags & 0x8000) != 0;
  if (!response) return;
  const uint16_t ancount = (data[6] << 8) | data[7];
  if (ancount == 0) return;

  size_t off = 12;
  std::string src_ip = IpFromAddr(from);

  for (uint16_t i = 0; i < ancount && off < len; ++i) {
    std::string name;
    const size_t used = DecodeName(data, len, off, &name);
    if (used == 0) return;
    off += used;
    if (off + 10 > len) return;
    const uint16_t rtype = (data[off] << 8) | data[off + 1];
    const uint16_t rdata_len = (data[off + 8] << 8) | data[off + 9];
    off += 10;
    if (off + rdata_len > len) return;
    const uint8_t* rdata = data + off;

    // Only records under our service name matter.
    const std::string svc = kMdnsServiceName;
    if (rtype == 12) {  // PTR: instance name → remember this instance exists
      std::string instance;
      const size_t iu = DecodeName(data, len, off, &instance);
      if (iu > 0 && instance.size() > svc.size() + 1 &&
          instance.compare(instance.size() - svc.size(), svc.size(), svc) == 0) {
        std::lock_guard<std::mutex> lock(records_mutex_);
        MdnsRecord& r = mdns_records_[instance];
        r.ip = src_ip;
        r.last_seen_ms = NowMs();
      }
    } else if (rtype == 33) {  // SRV: priority(2) weight(2) port(2) target
      if (rdata_len >= 6) {
        std::string target;
        DecodeName(data, len, off + 6, &target);
        std::lock_guard<std::mutex> lock(records_mutex_);
        for (auto& kv : mdns_records_) {
          if (name == kv.first || name.find(kv.first) == 0) {
            kv.second.port = static_cast<uint16_t>((rdata[4] << 8) | rdata[5]);
            kv.second.target = target;
            kv.second.last_seen_ms = NowMs();
          }
        }
      }
    } else if (rtype == 1) {  // A: IPv4
      if (rdata_len == 4) {
        std::lock_guard<std::mutex> lock(records_mutex_);
        for (auto& kv : mdns_records_) {
          if (kv.second.target == name || kv.second.target.empty()) {
            char buf[64] = {};
            snprintf(buf, sizeof(buf), "%u.%u.%u.%u", rdata[0], rdata[1], rdata[2],
                     rdata[3]);
            kv.second.ip = buf;
            kv.second.last_seen_ms = NowMs();
          }
        }
      }
    } else if (rtype == 16) {  // TXT
      std::string model, appver;
      bool paired = false;
      size_t p = 0;
      while (p < rdata_len) {
        const uint8_t tl = rdata[p];
        if (p + 1 + tl > rdata_len) break;
        const std::string kv(reinterpret_cast<const char*>(rdata + p + 1), tl);
        if (kv.compare(0, 6, "model=") == 0) model = kv.substr(6);
        if (kv.compare(0, 5, "appv=") == 0) appver = kv.substr(5);
        if (kv == "paired=true") paired = true;
        p += 1 + tl;
      }
      std::lock_guard<std::mutex> lock(records_mutex_);
      for (auto& rec : mdns_records_) {
        if (rec.first == name || name.find(rec.first) == 0) {
          rec.second.model = model;
          rec.second.appver = appver;
          rec.second.paired = paired;
          rec.second.last_seen_ms = NowMs();
        }
      }
    }
    off += rdata_len;
  }

  // Promote complete records to the device list.
  std::lock_guard<std::mutex> lock(records_mutex_);
  bool changed = false;
  for (const auto& kv : mdns_records_) {
    const MdnsRecord& r = kv.second;
    if (!r.ip.empty() && NowMs() - r.last_seen_ms < kDeviceTtlMs) {
      DiscoveredDevice d;
      d.name = r.model.empty() ? kv.first : r.model;
      d.ip = r.ip;
      d.tcp_port = r.port;
      d.app_version = r.appver;
      d.paired = r.paired;
      d.last_seen_ms = r.last_seen_ms;
      const std::string key = r.ip;
      auto it = devices_.find(key);
      if (it == devices_.end() || it->second.name != d.name ||
          it->second.last_seen_ms != d.last_seen_ms) {
        devices_[key] = d;
        changed = true;
      }
    }
  }
  if (changed) {
    if (OnDeviceListChanged) OnDeviceListChanged();
  }
}

// ---------------------------------------------------------------- UDP broadcast

void Discovery::BroadcastLoop() {
  while (running_) {
    BroadcastSendAll();
    const uint64_t deadline = NowMs() + 2000;
    while (running_ && NowMs() < deadline) {
      uint8_t buf[2048];
      sockaddr_in from{};
      int from_len = sizeof(from);
      fd_set fds;
      FD_ZERO(&fds);
      if (bcast_sock_ == INVALID_SOCKET) break;
      FD_SET(bcast_sock_, &fds);
      timeval tv{0, 200 * 1000};
      const int sel = select(0, &fds, nullptr, nullptr, &tv);
      if (sel <= 0) continue;
      const int n = recvfrom(bcast_sock_, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                             reinterpret_cast<sockaddr*>(&from), &from_len);
      if (n > 0) BroadcastHandlePacket(buf, static_cast<size_t>(n), from);
    }
    PruneExpired();
  }
}

void Discovery::BroadcastSendAll() {
  Json req = Json::Object();
  req.Set("t", Json::String("qt-discover-v1"));
  req.Set("host", Json::String("qtitpcwebcam-desktop"));
  req.Set("tcp_port", Json::Number(48011));
  const std::string payload = req.Dump();

  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_addr.s_addr = INADDR_BROADCAST;
  dst.sin_port = htons(kBcastPort);
  if (bcast_sock_ != INVALID_SOCKET) {
    sendto(bcast_sock_, payload.c_str(), static_cast<int>(payload.size()), 0,
           reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
  }
}

void Discovery::BroadcastHandlePacket(const uint8_t* data, size_t len,
                                      const sockaddr_in& from) {
  std::string text(reinterpret_cast<const char*>(data), len);
  bool ok = false;
  Json msg = Json::Parse(text, &ok);
  if (!ok || !msg.IsObject()) return;
  if (msg.GetString("t", "") != "qt-advertise-v1") return;

  DiscoveredDevice d;
  d.name = msg.GetString("device", "Android device");
  d.ip = IpFromAddr(from);
  d.tcp_port = static_cast<uint16_t>(msg.GetNumber("tcp_port", 48011));
  d.app_version = msg.GetString("app", "");
  d.paired = msg.GetBool("paired", false);
  d.last_seen_ms = NowMs();

  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(records_mutex_);
    auto it = devices_.find(d.ip);
    if (it == devices_.end() || it->second.name != d.name) {
      devices_[d.ip] = d;
      changed = true;
    } else {
      it->second.last_seen_ms = d.last_seen_ms;
      it->second.paired = d.paired;
    }
  }
  if (changed && OnDeviceListChanged) OnDeviceListChanged();
}

void Discovery::PruneExpired() {
  const uint64_t now = NowMs();
  bool changed = false;
  std::lock_guard<std::mutex> lock(records_mutex_);
  for (auto it = devices_.begin(); it != devices_.end();) {
    if (now - it->second.last_seen_ms > kDeviceTtlMs) {
      it = devices_.erase(it);
      changed = true;
    } else {
      ++it;
    }
  }
  if (changed && OnDeviceListChanged) OnDeviceListChanged();
}

std::vector<DiscoveredDevice> Discovery::GetDevices() const {
  std::lock_guard<std::mutex> lock(records_mutex_);
  std::vector<DiscoveredDevice> out;
  out.reserve(devices_.size());
  for (const auto& kv : devices_) out.push_back(kv.second);
  return out;
}

std::string GetPrimaryIPv4() {
  char host[256] = {};
  if (gethostname(host, sizeof(host)) != 0) return "127.0.0.1";
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* result = nullptr;
  if (getaddrinfo(host, nullptr, &hints, &result) != 0 || !result) return "127.0.0.1";
  char buf[64] = {};
  sockaddr_in* sa = reinterpret_cast<sockaddr_in*>(result->ai_addr);
  inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf));
  freeaddrinfo(result);
  return buf;
}

}  // namespace qtw
