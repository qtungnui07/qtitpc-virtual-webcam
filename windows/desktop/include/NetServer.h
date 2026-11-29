// qtitpcwebcam — TCP server, sessions, control message dispatch.
#ifndef QTITPCWEBCAM_NETSERVER_H
#define QTITPCWEBCAM_NETSERVER_H

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Json.h"
#include "Protocol.h"

namespace qtw {

// Public session state used by the UI.
enum class SessionState { Idle, Connected, Pairing, Streaming };

struct HelloInfo {
  std::string phone_id;
  std::string device_model;
  std::string android_version;
  std::string app_version;
  bool paired = false;
};

// Video packet as delivered to the application (plain, decrypted).
struct VideoPacket {
  std::vector<uint8_t> annexb;
  bool keyframe = false;
  bool codec_config = false;
  uint64_t ts_us = 0;
  uint64_t recv_time_us = 0;  // desktop clock
};

// Application callbacks — invoked on session threads; the app is responsible
// for marshalling to the UI thread.
struct NetCallbacks {
  std::function<void(const std::shared_ptr<class Session>&)> OnSessionOpened;
  std::function<void(const std::shared_ptr<class Session>&)> OnSessionClosed;
  std::function<void(const std::shared_ptr<class Session>&, const HelloInfo&)> OnHello;
  std::function<void(const std::shared_ptr<class Session>&, Json)> OnControl;
  std::function<void(const std::shared_ptr<class Session>&, const VideoPacket&)> OnVideo;
};

class NetServer;

class Session : public std::enable_shared_from_this<Session> {
 public:
  Session(SOCKET sock, const std::string& peer_ip, NetServer* server);
  ~Session();

  void Start();
  void Close();
  // Blocks until the read thread has fully finished its epilogue (or timeout).
  bool WaitFinished(unsigned timeout_ms);

  const std::string& PeerIp() const { return peer_ip_; }
  const HelloInfo& Hello() const { return hello_; }
  void SetHello(const HelloInfo& h) { hello_ = h; }

  // Sends (thread-safe). Encryption applied if a key is installed.
  bool SendControl(const Json& msg);
  bool SendHeartbeat();
  // Desktop does not send video (v1), but the framing supports it.
  bool SendVideoPacket(const uint8_t* annexb, size_t len, bool keyframe);

  // Pairing state.
  proto::SessionCrypto& Crypto() { return crypto_; }
  void ResetCrypto() { crypto_ = proto::SessionCrypto(); }
  bool Encrypted() const { return crypto_.Enabled(); }

  // Read-side clock offset (phone_clock - desktop_clock), set by ping/pong.
  void SetClockOffset(int64_t offset_us) { clock_offset_us_ = offset_us; }
  int64_t ClockOffset() const { return clock_offset_us_; }
  int64_t LastRtt() const { return last_rtt_us_; }
  void SetLastRtt(int64_t rtt) { last_rtt_us_ = rtt; }
  void SendPing();  // records t2 (desktop send time) for the pong handler

  // Statistics (guarded internally).
  struct Stats {
    uint64_t video_bytes = 0;
    uint32_t video_frames = 0;
    uint32_t dropped = 0;
    double fps = 0;
    double kbps = 0;
    std::string device;
    std::string profile;
    int width = 0, height = 0, fps_cfg = 0;
    double enc_ms = 0;
    int battery = -1;
  };
  Stats GetStats() const;
  void NoteVideoBytes(size_t n);
  void UpdateStreamInfo(const Json& stream_started);
  void UpdateStats(const Json& stats);
  bool IsStreaming() const;
  void SetStreaming(bool v);
  void UpdateRates();  // call on a ~1 s cadence to refresh fps/kbps

  std::atomic<bool> alive{false};

 private:
  void ReadLoop();
  bool ReadExact(uint8_t* buf, size_t len);
  bool WriteAll(const uint8_t* buf, size_t len);
  void DispatchControl(const std::string& payload);
  void HandlePing(const Json& msg);
  void SendPings();  // internal loop piggybacked on the read loop

  SOCKET sock_;
  std::string peer_ip_;
  NetServer* server_;
  std::thread read_thread_;
  std::atomic<bool> finished_{false};
  HelloInfo hello_;
  proto::SessionCrypto crypto_;

  mutable std::mutex stats_mutex_;
  Stats stats_;
  uint64_t rate_window_bytes_ = 0;
  uint64_t rate_window_frames_ = 0;
  uint64_t rate_window_time_ms_ = 0;
  std::atomic<int64_t> clock_offset_us_{0};
  std::atomic<int64_t> last_rtt_us_{-1};
  std::atomic<bool> streaming_{false};
  uint64_t last_ping_ms_ = 0;
  uint64_t last_ping_t2_us_ = 0;
  uint32_t send_seq_ = 0;
  std::atomic<bool> closed_{false};
};

class NetServer {
 public:
  NetServer() = default;
  explicit NetServer(NetCallbacks cb);
  ~NetServer();

  bool Start(uint16_t port);
  void Stop();

  void ForEachSession(const std::function<void(const std::shared_ptr<Session>&)>& fn);
  void RemoveSession(const std::shared_ptr<Session>& s);
  std::shared_ptr<Session> PrimarySession() const;  // most recent alive session

  NetCallbacks cb_;

 private:
  void AcceptLoop();

  SOCKET listen_sock_ = INVALID_SOCKET;
  std::thread accept_thread_;
  std::atomic<bool> running_{false};
  mutable std::mutex sessions_mutex_;
  std::vector<std::shared_ptr<Session>> sessions_;
  uint16_t port_ = 48011;
};

}  // namespace qtw

#endif  // QTITPCWEBCAM_NETSERVER_H
