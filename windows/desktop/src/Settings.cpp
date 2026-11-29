// qtitpcwebcam — settings persistence implementation.
#include "Settings.h"

#include <shlobj.h>

#include <fstream>
#include <sstream>

#include "Crypto.h"
#include "Json.h"
#include "Log.h"

namespace qtw {

Settings& Settings::Instance() {
  static Settings s;
  return s;
}

std::wstring Settings::AppDataDir() {
  wchar_t* appdata = nullptr;
  std::wstring dir;
  if (_wdupenv_s(&appdata, nullptr, L"APPDATA") == 0 && appdata) {
    dir = appdata;
    free(appdata);
  } else {
    dir = L"C:\\ProgramData";
  }
  dir += L"\\qtitpcwebcam";
  CreateDirectoryW(dir.c_str(), nullptr);
  return dir;
}

bool Settings::Load() {
  const std::wstring path = AppDataDir() + L"\\settings.json";
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    // First run: generate identity.
    if (desktop_id.empty()) {
      desktop_id = crypto::Base64Encode(crypto::RandomBytes(16));
      Save();
    }
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  bool ok = false;
  Json j = Json::Parse(ss.str(), &ok);
  if (!ok || !j.IsObject()) return false;

  tcp_port = static_cast<uint16_t>(j.GetNumber("tcp_port", 48011));
  profile = j.GetString("profile", "standard");
  bitrate_kbps = static_cast<uint32_t>(j.GetNumber("bitrate_kbps", 3000));
  keyframe_interval_s = static_cast<uint32_t>(j.GetNumber("keyframe_interval_s", 2));
  autostart_stream = j.GetBool("autostart_stream", false);
  start_with_windows = j.GetBool("start_with_windows", false);
  desktop_id = j.GetString("desktop_id", "");
  if (desktop_id.empty()) {
    desktop_id = crypto::Base64Encode(crypto::RandomBytes(16));
  }

  trusted_phones.clear();
  const Json* phones = j.Find("trusted_phones");
  if (phones && phones->IsObject()) {
    for (const auto& kv : phones->object) {
      TrustedPhone tp;
      tp.phone_id = kv.first;
      tp.device_name = kv.second.GetString("device_name", "");
      crypto::Bytes key_protected;
      crypto::Bytes salt;
      crypto::Base64Decode(kv.second.GetString("key_b64", ""), &key_protected);
      crypto::Base64Decode(kv.second.GetString("salt_b64", ""), &salt);
      crypto::DpapiUnprotect(key_protected, &tp.session_key);
      tp.salt = salt;
      if (!tp.phone_id.empty() && !tp.session_key.empty()) {
        trusted_phones[tp.phone_id] = tp;
      }
    }
  }
  Log::Line("Settings loaded: %d trusted device(s)", static_cast<int>(trusted_phones.size()));
  return true;
}

bool Settings::Save() {
  Json j = Json::Object();
  j.Set("tcp_port", Json::Number(tcp_port));
  j.Set("profile", Json::String(profile));
  j.Set("bitrate_kbps", Json::Number(bitrate_kbps));
  j.Set("keyframe_interval_s", Json::Number(keyframe_interval_s));
  j.Set("autostart_stream", Json::Bool(autostart_stream));
  j.Set("start_with_windows", Json::Bool(start_with_windows));
  j.Set("desktop_id", Json::String(desktop_id));

  Json phones = Json::Object();
  for (const auto& kv : trusted_phones) {
    Json p = Json::Object();
    p.Set("device_name", Json::String(kv.second.device_name));
    p.Set("salt_b64", Json::String(crypto::Base64Encode(kv.second.salt)));
    p.Set("key_b64", Json::String(crypto::Base64Encode(crypto::DpapiProtect(kv.second.session_key))));
    phones.Set(kv.first.c_str(), std::move(p));
  }
  j.Set("trusted_phones", std::move(phones));

  const std::wstring path = AppDataDir() + L"\\settings.json";
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) return false;
  f << j.Dump();
  return true;
}

bool Settings::GetTrusted(const std::string& phone_id, TrustedPhone* out) const {
  auto it = trusted_phones.find(phone_id);
  if (it == trusted_phones.end()) return false;
  if (out) *out = it->second;
  return true;
}

void Settings::PutTrusted(const TrustedPhone& phone) {
  trusted_phones[phone.phone_id] = phone;
  Save();
}

void Settings::Forget(const std::string& phone_id) {
  trusted_phones.erase(phone_id);
  Save();
}

}  // namespace qtw
