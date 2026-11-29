// qtitpcwebcam — device discovery: minimal mDNS/DNS-SD querier + UDP broadcast.
// See protocol/pairing.md §1.
#ifndef QTITPCWEBCAM_DISCOVERY_H
#define QTITPCWEBCAM_DISCOVERY_H

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace qtw {

struct DiscoveredDevice {
  std::string name;       // phone service name (model)
  std::string ip;
  uint16_t tcp_port = 48011;
  std::string app_version;
  bool paired = false;
  uint64_t last_seen_ms = 0;
};

class Discovery {
 public:
  Discovery();
  ~Discovery();

  bool Start();
  void Stop();

  // Thread-safe snapshot of currently visible devices.
  std::vector<DiscoveredDevice> GetDevices() const;

  std::function<void()> OnDeviceListChanged;  // called on discovery threads

 private:
  // mDNS querier (UDP 5353, multicast 224.0.0.251).
  void MdnsLoop();
  void MdnsSendQuery();
  void MdnsHandlePacket(const uint8_t* data, size_t len, const sockaddr_in& from);

  // UDP broadcast prober (port 48100).
  void BroadcastLoop();
  void BroadcastSendAll();
  void BroadcastHandlePacket(const uint8_t* data, size_t len, const sockaddr_in& from);

  void NoteDevice(const DiscoveredDevice& d, const char* source);
  void PruneExpired();

  SOCKET mdns_sock_ = INVALID_SOCKET;
  SOCKET bcast_sock_ = INVALID_SOCKET;
  std::thread mdns_thread_;
  std::thread bcast_thread_;
  std::atomic<bool> running_{false};

  // SRV/A/TXT scratch state for currently resolving service instance names.
  struct MdnsRecord {
    std::string target;      // from SRV
    uint16_t port = 48011;   // from SRV
    std::string ip;          // from A
    std::string model;       // from TXT
    std::string appver;      // from TXT
    bool paired = false;
    uint64_t last_seen_ms = 0;
  };
  mutable std::mutex records_mutex_;
  std::map<std::string, MdnsRecord> mdns_records_;  // key = full instance name
  std::map<std::string, DiscoveredDevice> devices_;  // key = ip
};

// Returns the machine's primary IPv4 address (best effort).
std::string GetPrimaryIPv4();

}  // namespace qtw

#endif  // QTITPCWEBCAM_DISCOVERY_H
