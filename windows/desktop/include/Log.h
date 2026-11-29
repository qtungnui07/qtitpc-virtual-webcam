// qtitpcwebcam — in-memory log ring buffer (header-only).
#ifndef QTITPCWEBCAM_LOG_H
#define QTITPCWEBCAM_LOG_H

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <mutex>

namespace qtw {

class Log {
 public:
  static void Line(const char* fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    SYSTEMTIME st;
    GetLocalTime(&st);
    char stamped[1100];
    snprintf(stamped, sizeof(stamped), "[%02u:%02u:%02u.%03u] %s", st.wHour, st.wMinute,
             st.wSecond, st.wMilliseconds, buf);

    std::lock_guard<std::mutex> lock(Mutex());
    Buffer().push_back(stamped);
    while (Buffer().size() > kMaxLines) Buffer().pop_front();
    if (ToFile()) {
      FILE* f = nullptr;
      if (_wfopen_s(&f, FilePath().c_str(), L"a") == 0 && f) {
        fprintf(f, "%s\n", stamped);
        fclose(f);
      }
    }
  }

  static const std::deque<std::string>& Lines() {
    std::lock_guard<std::mutex> lock(Mutex());
    return Buffer();
  }

  static void EnableFile(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(Mutex());
    file_path_ = path;
    to_file_ = true;
  }

  static bool ToFile() {
    return to_file_;
  }
  static const std::wstring& FilePath() { return file_path_; }

 private:
  static constexpr size_t kMaxLines = 600;
  static std::deque<std::string>& Buffer() {
    static std::deque<std::string> b;
    return b;
  }
  static std::mutex& Mutex() {
    static std::mutex m;
    return m;
  }
  static inline bool to_file_ = false;
  static inline std::wstring file_path_;
};

}  // namespace qtw

#endif  // QTITPCWEBCAM_LOG_H
