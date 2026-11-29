// qtitpcwebcam — H.264 decoder via the Media Foundation decoder MFT.
// Uses the built-in Microsoft H.264 decoder (CMSH264DecoderMFT); no external
// codec libraries required.
#ifndef QTITPCWEBCAM_DECODER_H
#define QTITPCWEBCAM_DECODER_H

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <cstdint>
#include <vector>

namespace qtw {

class H264Decoder {
 public:
  H264Decoder();
  ~H264Decoder();

  bool Start();
  void Stop();

  // Feed one H.264 access unit in Annex-B form (with or without SPS/PPS).
  bool Feed(const uint8_t* annexb, size_t len, uint64_t ts_us);

  // Pull one decoded NV12 frame if available. Returns false when none ready.
  bool GetFrame(std::vector<uint8_t>* nv12, uint32_t* width, uint32_t* height,
                uint64_t* ts_us);

  bool Started() const { return transform_ != nullptr; }

 private:
  bool Configure();

  IMFTransform* transform_ = nullptr;
  uint64_t last_ts_us_ = 0;
  bool started_ = false;
};

}  // namespace qtw

#endif  // QTITPCWEBCAM_DECODER_H
