// qtitpcwebcam — application controller: ties networking, pairing, decoding,
// the shared frame provider and settings together. UI subscribes via HWND.
#ifndef QTITPCWEBCAM_APP_H
#define QTITPCWEBCAM_APP_H

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../../virtual-camera/common/SharedFrameBuffer.h"
#include "Decoder.h"
#include "Discovery.h"
#include "Json.h"
#include "NetServer.h"
#include "Settings.h"

namespace qtw {

// Messages posted to the UI window (wParam = 0, lParam = 0 unless noted).
constexpr UINT WM_APP_DEVICE_LIST = WM_APP + 1;
constexpr UINT WM_APP_SESSION = WM_APP + 2;       // 1 = opened, 0 = closed
constexpr UINT WM_APP_HELLO = WM_APP + 3;
constexpr UINT WM_APP_PAIRING_SALT = WM_APP + 4;  // lParam = session index
constexpr UINT WM_APP_STREAM_STATE = WM_APP + 5;  // lParam = 1 streaming
constexpr UINT WM_APP_STATS = WM_APP + 6;
constexpr UINT WM_APP_PAIRING_RESULT = WM_APP + 7;  // lParam = 1 ok
constexpr UINT WM_APP_LOG = WM_APP + 8;

struct Profile {
  const char* name;
  uint32_t width, height, fps, bitrate_kbps;
};

constexpr Profile kProfiles[] = {
    {"low", 640, 480, 30, 1500},
    {"standard", 1280, 720, 30, 3000},
    {"high", 1920, 1080, 30, 6000},
    {"experimental", 1920, 1080, 60, 8000},
};

class App {
 public:
  static App& Instance();

  bool Start(HWND ui_hwnd);
  void Stop();

  // UI actions.
  void ConnectTo(const DiscoveredDevice& device);
  void ManualConnect(const std::string& ip, uint16_t port);
  void DisconnectPhone();
  void StartStreaming(const std::string& profile);
  void StopStreaming();
  void SwitchCamera(const std::string& facing);
  void RequestKeyframe();

  // Pairing UI (invoked from the PIN dialog on the UI thread).
  bool SubmitPin(const std::string& pin);   // returns true when proof matched
  void CancelPairing();

  // Testability: --test-pin=NNNNNN lets an automated fake-phone client pair
  // without modal UI (used by tests/integration/fake_phone.py).
  void SetTestPin(const std::string& pin) { test_pin_ = pin; }

  const std::vector<DiscoveredDevice> Devices() const { return discovery_.GetDevices(); }
  std::shared_ptr<Session> CurrentSession() const { return server_.PrimarySession(); }

  // Latest decoded NV12 frame for preview (guarded).
  bool SnapshotPreview(std::vector<uint8_t>* nv12, uint32_t* w, uint32_t* h) const;

  // Public for the UI to render stats.
  Session::Stats StatsSnapshot() const;

  // The salt/proof currently awaiting a PIN (guarded by pairing_mutex_).
  crypto::Bytes pending_salt_;
  crypto::Bytes pending_proof_;
  std::mutex pairing_mutex_;
  std::string pairing_phone_id_;
  std::string pairing_device_name_;

 private:
  App() = default;

  // NetCallbacks.
  void OnSessionOpened(const std::shared_ptr<Session>& s);
  void OnSessionClosed(const std::shared_ptr<Session>& s);
  void OnHello(const std::shared_ptr<Session>& s, const HelloInfo& info);
  void OnControl(const std::shared_ptr<Session>& s, Json msg);
  void OnVideo(const std::shared_ptr<Session>& s, const VideoPacket& vp);

  void DecodeLoop();
  void TickerLoop();
  bool TryReusePairing(const std::shared_ptr<Session>& s);
  void SendStartStream(const std::string& profile);
  void NotifyUi(UINT msg, WPARAM wp = 0, LPARAM lp = 0);

  HWND ui_hwnd_ = nullptr;
  NetServer server_;
  Discovery discovery_;
  FrameProducer producer_;
  H264Decoder decoder_;

  std::thread decode_thread_;
  std::thread ticker_thread_;
  std::atomic<bool> running_{false};

  std::mutex queue_mutex_;
  std::deque<VideoPacket> video_queue_;
  static constexpr size_t kMaxQueue = 30;

  mutable std::mutex preview_mutex_;
  std::vector<uint8_t> preview_nv12_;
  uint32_t preview_w_ = 0;
  uint32_t preview_h_ = 0;

  std::string active_profile_;
  std::string test_pin_;
  std::atomic<bool> want_streaming_{false};

  // Stale-reuse detection: if a session closes right after a reused-pairing
  // attempt, the phone no longer has the matching key — forget our record.
  std::string reuse_attempt_phone_id_;
  uint64_t reuse_attempt_tick_ = 0;
};

}  // namespace qtw

#endif  // QTITPCWEBCAM_APP_H
