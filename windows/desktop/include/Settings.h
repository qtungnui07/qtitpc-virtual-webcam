// qtitpcwebcam — persistent settings & trusted devices (JSON in %APPDATA%).
#ifndef QTITPCWEBCAM_SETTINGS_H
#define QTITPCWEBCAM_SETTINGS_H

#include <windows.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "Crypto.h"

namespace qtw {

struct TrustedPhone {
  std::string phone_id;      // random 16-byte id sent by the phone in hello
  std::string device_name;   // friendly name (model)
  crypto::Bytes salt;
  crypto::Bytes session_key;  // DPAPI-protected on disk
};

struct Settings {
  uint16_t tcp_port = 48011;
  std::string profile = "standard";  // low | standard | high | experimental
  uint32_t bitrate_kbps = 3000;
  uint32_t keyframe_interval_s = 2;
  bool autostart_stream = false;
  bool start_with_windows = false;
  std::string desktop_id;  // random 16-byte identity, persisted

  std::map<std::string, TrustedPhone> trusted_phones;  // key = phone_id

  static Settings& Instance();

  bool Load();
  bool Save();

  bool GetTrusted(const std::string& phone_id, TrustedPhone* out) const;
  void PutTrusted(const TrustedPhone& phone);
  void Forget(const std::string& phone_id);

  static std::wstring AppDataDir();  // %APPDATA%\qtitpcwebcam
};

}  // namespace qtw

#endif  // QTITPCWEBCAM_SETTINGS_H
