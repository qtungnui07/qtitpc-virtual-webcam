// qtitpcwebcam — application controller implementation.
#include "App.h"

#include <mfapi.h>

#include "Crypto.h"
#include "Log.h"

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")

namespace qtw {

App& App::Instance() {
  static App app;
  return app;
}

bool App::Start(HWND ui_hwnd) {
  ui_hwnd_ = ui_hwnd;

  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
  MFStartup(MF_VERSION);

  Settings::Instance().Load();
  if (!test_pin_.empty()) {
    Settings::Instance().autostart_stream = true;  // in-memory only (test hook)
  }

  if (!producer_.Start(1280, 720)) {
    Log::Line("FrameProducer start failed (err %lu)", GetLastError());
  }
  if (!decoder_.Start()) {
    Log::Line("H.264 decoder unavailable — streaming disabled");
  }

  NetCallbacks cb;
  cb.OnSessionOpened = [this](const std::shared_ptr<Session>& s) { OnSessionOpened(s); };
  cb.OnSessionClosed = [this](const std::shared_ptr<Session>& s) { OnSessionClosed(s); };
  cb.OnHello = [this](const std::shared_ptr<Session>& s, const HelloInfo& info) {
    OnHello(s, info);
  };
  cb.OnControl = [this](const std::shared_ptr<Session>& s, Json msg) { OnControl(s, msg); };
  cb.OnVideo = [this](const std::shared_ptr<Session>& s, const VideoPacket& vp) {
    OnVideo(s, vp);
  };
  server_.cb_ = std::move(cb);  // the session callbacks (default-constructed member)
  if (!server_.Start(Settings::Instance().tcp_port)) {
    Log::Line("TCP listener failed — check port %u", Settings::Instance().tcp_port);
  }

  discovery_.OnDeviceListChanged = [this] { NotifyUi(WM_APP_DEVICE_LIST); };
  discovery_.Start();

  running_ = true;
  decode_thread_ = std::thread([this] { DecodeLoop(); });
  ticker_thread_ = std::thread([this] { TickerLoop(); });

  Log::Line("qtitpcwebcam Desktop started (desktop_id %s)",
            Settings::Instance().desktop_id.substr(0, 8).c_str());
  return true;
}

void App::Stop() {
  if (!running_.exchange(false)) return;
  StopStreaming();
  discovery_.Stop();
  server_.Stop();
  if (decode_thread_.joinable()) decode_thread_.join();
  if (ticker_thread_.joinable()) ticker_thread_.join();
  decoder_.Stop();
  producer_.Stop();
  MFShutdown();
  WSACleanup();
}

void App::NotifyUi(UINT msg, WPARAM wp, LPARAM lp) {
  if (ui_hwnd_) PostMessageW(ui_hwnd_, msg, wp, lp);
}

// ---------------------------------------------------------------- session flow

void App::OnSessionOpened(const std::shared_ptr<Session>&) {
  NotifyUi(WM_APP_SESSION, 0, 1);
}

void App::OnSessionClosed(const std::shared_ptr<Session>& s) {
  if (s->IsStreaming()) s->SetStreaming(false);
  // A session that dies within seconds of a reused-pairing attempt means the
  // phone no longer holds the matching key: forget our stale record so the
  // next hello falls through to fresh PIN pairing instead of looping.
  const uint64_t now = GetTickCount64();
  if (!reuse_attempt_phone_id_.empty() &&
      s->Hello().phone_id == reuse_attempt_phone_id_ &&
      now - reuse_attempt_tick_ < 5000) {
    Log::Line("Reused pairing for %s failed immediately — forgetting stale key",
              s->Hello().device_model.c_str());
    Settings::Instance().Forget(reuse_attempt_phone_id_);
    reuse_attempt_phone_id_.clear();
  }
  NotifyUi(WM_APP_SESSION, 0, 0);
  NotifyUi(WM_APP_STREAM_STATE, 0, 0);
}

void App::OnHello(const std::shared_ptr<Session>& s, const HelloInfo& info) {
  Log::Line("Hello from %s (android %s, app %s)", info.device_model.c_str(),
            info.android_version.c_str(), info.app_version.c_str());

  Json welcome = Json::Object();
  welcome.Set("t", Json::String("welcome"));
  welcome.Set("v", Json::Number(1));
  welcome.Set("proto", Json::Number(1));
  welcome.Set("app", Json::String("1.0.0"));
  welcome.Set("host", Json::String("qtitpcwebcam-desktop"));
  s->SendControl(welcome);

  if (TryReusePairing(s)) return;

  // Start PIN pairing.
  Json begin = Json::Object();
  begin.Set("t", Json::String("pairing_begin"));
  begin.Set("desktop_id", Json::String(Settings::Instance().desktop_id));
  begin.Set("host", Json::String("qtitpcwebcam-desktop"));
  s->SendControl(begin);
  NotifyUi(WM_APP_HELLO);
}

bool App::TryReusePairing(const std::shared_ptr<Session>& s) {
  const HelloInfo& info = s->Hello();
  if (info.phone_id.empty()) return false;
  TrustedPhone tp;
  if (!Settings::Instance().GetTrusted(info.phone_id, &tp)) return false;
  if (tp.session_key.empty() || tp.salt.empty()) return false;

  s->Crypto().InstallKey(tp.session_key);
  Json ok = Json::Object();
  ok.Set("t", Json::String("pairing_ok"));
  ok.Set("reused", Json::Bool(true));
  s->SendControl(ok);
  Log::Line("Reused pairing for %s", info.device_model.c_str());
  reuse_attempt_phone_id_ = info.phone_id;
  reuse_attempt_tick_ = GetTickCount64();

  if (want_streaming_ || Settings::Instance().autostart_stream) {
    SendStartStream(active_profile_.empty() ? Settings::Instance().profile : active_profile_);
  }
  return true;
}

void App::OnControl(const std::shared_ptr<Session>& s, Json msg) {
  const std::string type = msg.GetString("t", "");

  if (type == "pairing_salt") {
    crypto::Bytes salt, proof;
    crypto::Base64Decode(msg.GetString("salt_b64", ""), &salt);
    crypto::Base64Decode(msg.GetString("proof_b64", ""), &proof);
    {
      std::lock_guard<std::mutex> lock(pairing_mutex_);
      pending_salt_ = salt;
      pending_proof_ = proof;
      pairing_phone_id_ = s->Hello().phone_id;
      pairing_device_name_ = s->Hello().device_model;
    }
    if (!test_pin_.empty()) {
      SubmitPin(test_pin_);  // automated pairing for integration tests
    } else {
      NotifyUi(WM_APP_PAIRING_SALT);
    }
    return;
  }
  if (type == "pairing_failed") {
    Log::Line("Pairing rejected by phone: %s", msg.GetString("msg", "").c_str());
    NotifyUi(WM_APP_PAIRING_RESULT, 0, 0);
    return;
  }
  if (type == "pairing_ok") {
    // Phone answered a reused-pairing announcement in plaintext. When we have
    // no key for this phone, its trusted record is stale (our side lost it):
    // re-initiate PIN pairing so both sides re-derive the key.
    if (!s->Encrypted()) {
      Log::Line("Phone claims reused pairing but we lack the key — re-pairing");
      Json begin = Json::Object();
      begin.Set("t", Json::String("pairing_begin"));
      begin.Set("desktop_id", Json::String(Settings::Instance().desktop_id));
      begin.Set("host", Json::String("qtitpcwebcam-desktop"));
      s->SendControl(begin);
    }
    return;
  }
  if (type == "stream_started") {
    Log::Line("Stream started: %ux%u@%u (%s)", static_cast<unsigned>(msg.GetNumber("width", 0)),
              static_cast<unsigned>(msg.GetNumber("height", 0)),
              static_cast<unsigned>(msg.GetNumber("fps", 0)),
              msg.GetString("profile", "").c_str());
    NotifyUi(WM_APP_STREAM_STATE, 0, 1);
    return;
  }
  if (type == "stream_rejected") {
    Log::Line("Stream rejected: %s", msg.GetString("msg", "").c_str());
    NotifyUi(WM_APP_STREAM_STATE, 0, 0);
    return;
  }
  if (type == "camera_interrupted") {
    Log::Line("Camera interrupted: %s", msg.GetString("reason", "").c_str());
    NotifyUi(WM_APP_STREAM_STATE, 0, 0);
    return;
  }
  if (type == "stream_stopped") {
    NotifyUi(WM_APP_STREAM_STATE, 0, 0);
    return;
  }
  if (type == "bye") {
    s->Close();
  }
}

void App::OnVideo(const std::shared_ptr<Session>&, const VideoPacket& vp) {
  std::lock_guard<std::mutex> lock(queue_mutex_);
  if (video_queue_.size() >= kMaxQueue) {
    // Drop the oldest non-keyframe to bound latency.
    bool dropped = false;
    for (auto it = video_queue_.begin(); it != video_queue_.end(); ++it) {
      if (!it->keyframe && !it->codec_config) {
        video_queue_.erase(it);
        dropped = true;
        break;
      }
    }
    if (!dropped) video_queue_.pop_front();
  }
  video_queue_.push_back(vp);
}

// ---------------------------------------------------------------- decoding

void App::DecodeLoop() {
  while (running_) {
    VideoPacket vp;
    {
      std::lock_guard<std::mutex> lock(queue_mutex_);
      if (video_queue_.empty()) {
        Sleep(10);
        continue;
      }
      vp = std::move(video_queue_.front());
      video_queue_.pop_front();
    }

    if (!decoder_.Started()) {
      Sleep(20);
      continue;
    }
    decoder_.Feed(vp.annexb.data(), vp.annexb.size(), vp.recv_time_us);

    std::vector<uint8_t> nv12;
    uint32_t w = 0, h = 0;
    uint64_t ts = 0;
    while (decoder_.GetFrame(&nv12, &w, &h, &ts)) {
      // Publish to the virtual camera shared buffer.
      producer_.Publish(nv12.data(), w, h, ts, 0, ipc::kLiveFlag);

      std::lock_guard<std::mutex> lock(preview_mutex_);
      preview_nv12_ = nv12;
      preview_w_ = w;
      preview_h_ = h;
      NotifyUi(WM_APP_STATS);  // triggers preview + stats repaint
    }
  }
}

void App::TickerLoop() {
  while (running_) {
    // 1 s cadence: rate computation, pings, stats notification.
    const auto s = server_.PrimarySession();
    if (s) {
      s->UpdateRates();
      s->SendPing();
    }
    NotifyUi(WM_APP_STATS);
    Sleep(1000);
  }
}

// ---------------------------------------------------------------- UI actions

void App::ConnectTo(const DiscoveredDevice& device) {
  ManualConnect(device.ip, device.tcp_port);
}

void App::ManualConnect(const std::string& ip, uint16_t port) {
  // v1: the phone is always the TCP client; a manual connect means "prefer"
  // this device when the phone next contacts us. We log the intent and show it
  // in the UI as the selected device.
  Log::Line("Manual target set: %s:%u (phone will connect; discovery may auto-match)",
            ip.c_str(), port);
}

void App::DisconnectPhone() {
  const auto s = server_.PrimarySession();
  if (s) {
    Json bye = Json::Object();
    bye.Set("t", Json::String("bye"));
    bye.Set("reason", Json::String("user_requested"));
    s->SendControl(bye);
    s->Close();
  }
  StopStreaming();
}

void App::SendStartStream(const std::string& profile) {
  const auto s = server_.PrimarySession();
  if (!s || !s->Encrypted()) {
    Log::Line("Cannot start stream: no paired session");
    return;
  }
  const Profile* chosen = nullptr;
  for (const auto& p : kProfiles) {
    if (profile == p.name) chosen = &p;
  }
  if (!chosen) chosen = &kProfiles[1];
  active_profile_ = chosen->name;

  Json start = Json::Object();
  start.Set("t", Json::String("start_stream"));
  start.Set("profile", Json::String(chosen->name));
  start.Set("width", Json::Number(chosen->width));
  start.Set("height", Json::Number(chosen->height));
  start.Set("fps", Json::Number(chosen->fps));
  start.Set("bitrate_kbps", Json::Number(Settings::Instance().bitrate_kbps
                                             ? Settings::Instance().bitrate_kbps
                                             : chosen->bitrate_kbps));
  start.Set("keyframe_interval_s", Json::Number(Settings::Instance().keyframe_interval_s));
  if (s->SendControl(start)) {
    s->SetStreaming(true);
    NotifyUi(WM_APP_STREAM_STATE, 0, 1);
    Log::Line("start_stream sent (%s)", chosen->name);
  }
}

void App::StartStreaming(const std::string& profile) {
  want_streaming_ = true;
  SendStartStream(profile);
}

void App::StopStreaming() {
  want_streaming_ = false;
  const auto s = server_.PrimarySession();
  if (s) {
    Json stop = Json::Object();
    stop.Set("t", Json::String("stop_stream"));
    s->SendControl(stop);
    s->SetStreaming(false);
  }
  NotifyUi(WM_APP_STREAM_STATE, 0, 0);
}

void App::SwitchCamera(const std::string& facing) {
  const auto s = server_.PrimarySession();
  if (!s) return;
  Json msg = Json::Object();
  msg.Set("t", Json::String("switch_camera"));
  msg.Set("facing", Json::String(facing));
  s->SendControl(msg);
}

void App::RequestKeyframe() {
  const auto s = server_.PrimarySession();
  if (!s) return;
  Json msg = Json::Object();
  msg.Set("t", Json::String("request_keyframe"));
  s->SendControl(msg);
}

// ---------------------------------------------------------------- pairing PIN

bool App::SubmitPin(const std::string& pin) {
  crypto::Bytes salt, proof;
  std::string phone_id, device_name;
  {
    std::lock_guard<std::mutex> lock(pairing_mutex_);
    salt = pending_salt_;
    proof = pending_proof_;
    phone_id = pairing_phone_id_;
    device_name = pairing_device_name_;
  }
  if (salt.empty() || proof.empty()) return false;

  const crypto::Bytes pbkdf2 =
      crypto::Pbkdf2Sha256(pin, salt, 100000, 32);
  const crypto::Bytes key =
      crypto::HkdfSha256(pbkdf2, salt, "qtitpcwebcam-session-v1", 32);
  const char* pair_proof_string = "qtitpcwebcam-pair-v1";
  const crypto::Bytes expected = crypto::HmacSha256(
      key, reinterpret_cast<const uint8_t*>(pair_proof_string), 20);

  const auto s = server_.PrimarySession();
  if (!s) {
    Log::Line("PIN submitted but the session is gone — phone will re-pair");
    return false;
  }

  if (expected.size() != proof.size()) return false;
  volatile uint8_t diff = 0;
  for (size_t i = 0; i < expected.size(); ++i) diff |= expected[i] ^ proof[i];
  if (diff != 0) {
    Json failed = Json::Object();
    failed.Set("t", Json::String("pairing_failed"));
    s->SendControl(failed);
    // Make good on "the phone will show a new PIN": re-begin pairing so the
    // phone generates a fresh salt/PIN on this session (plaintext again).
    Json begin = Json::Object();
    begin.Set("t", Json::String("pairing_begin"));
    begin.Set("desktop_id", Json::String(Settings::Instance().desktop_id));
    begin.Set("host", Json::String("qtitpcwebcam-desktop"));
    s->SendControl(begin);
    return false;
  }

  TrustedPhone tp;
  tp.phone_id = phone_id.empty() ? crypto::Base64Encode(crypto::RandomBytes(16))
                                 : phone_id;
  tp.device_name = device_name;
  tp.salt = salt;
  tp.session_key = key;
  Settings::Instance().PutTrusted(tp);

  s->Crypto().InstallKey(key);
  Json ok = Json::Object();
  ok.Set("t", Json::String("pairing_ok"));
  s->SendControl(ok);
  Log::Line("Paired with %s", device_name.c_str());
  NotifyUi(WM_APP_PAIRING_RESULT, 0, 1);

  if (want_streaming_ || Settings::Instance().autostart_stream) {
    SendStartStream(active_profile_.empty() ? Settings::Instance().profile : active_profile_);
  }
  return true;
}

void App::CancelPairing() {
  {
    std::lock_guard<std::mutex> lock(pairing_mutex_);
    pending_salt_.clear();
    pending_proof_.clear();
    pairing_phone_id_.clear();
    pairing_device_name_.clear();
  }
  // End the session: both sides then restart pairing from a clean plaintext
  // state instead of continuing with a half-installed key.
  const auto s = server_.PrimarySession();
  if (s) s->Close();
}

// ---------------------------------------------------------------- preview/stats

bool App::SnapshotPreview(std::vector<uint8_t>* nv12, uint32_t* w, uint32_t* h) const {
  std::lock_guard<std::mutex> lock(preview_mutex_);
  if (preview_nv12_.empty() || preview_w_ == 0) return false;
  *nv12 = preview_nv12_;
  *w = preview_w_;
  *h = preview_h_;
  return true;
}

Session::Stats App::StatsSnapshot() const {
  const auto s = server_.PrimarySession();
  if (!s) return Session::Stats{};
  return s->GetStats();
}

}  // namespace qtw
