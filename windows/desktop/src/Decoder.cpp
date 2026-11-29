// qtitpcwebcam — MF H.264 decoder MFT wrapper implementation.
#include "Decoder.h"

#include <codecapi.h>
#include <icodecapi.h>
#include <mferror.h>

#include "Log.h"

namespace {
// kSubtypeH264 is not exported by this SDK's headers; define the standard
// H.264 media subtype GUID directly.
const GUID kSubtypeH264 = {
    0x34363248, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
}  // namespace

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")

namespace qtw {

H264Decoder::H264Decoder() = default;

H264Decoder::~H264Decoder() { Stop(); }

bool H264Decoder::Start() {
  if (transform_) return true;
  if (!Configure()) {
    Log::Line("H264 decoder MFT configuration failed");
    Stop();
    return false;
  }
  started_ = true;
  return true;
}

void H264Decoder::Stop() {
  if (transform_) {
    transform_->Release();
    transform_ = nullptr;
  }
  started_ = false;
}

bool H264Decoder::Configure() {
  // Enumerate the built-in software H.264 decoder (synchronous MFT).
  MFT_REGISTER_TYPE_INFO input{};
  input.guidMajorType = MFMediaType_Video;
  input.guidSubtype = kSubtypeH264;

  IMFActivate** activates = nullptr;
  UINT32 count = 0;
  HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER,
                         MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &input,
                         nullptr, &activates, &count);
  if (FAILED(hr) || count == 0) {
    Log::Line("decoder MFTEnumEx hr=0x%08lX count=%u", hr, count);
    if (activates) {
      for (UINT32 i = 0; i < count; ++i) activates[i]->Release();
      CoTaskMemFree(activates);
    }
    return false;
  }

  hr = activates[0]->ActivateObject(IID_IMFTransform,
                                    reinterpret_cast<void**>(&transform_));
  for (UINT32 i = 0; i < count; ++i) activates[i]->Release();
  CoTaskMemFree(activates);
  if (FAILED(hr) || !transform_) {
    Log::Line("decoder ActivateObject hr=0x%08lX", hr);
    return false;
  }

  // Input type: H.264 byte stream (Annex-B accepted).
  IMFMediaType* in_type = nullptr;
  hr = MFCreateMediaType(&in_type);
  if (FAILED(hr)) return false;
  in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  in_type->SetGUID(MF_MT_SUBTYPE, kSubtypeH264);
  hr = transform_->SetInputType(0, in_type, 0);
  in_type->Release();
  if (FAILED(hr)) {
    Log::Line("decoder SetInputType hr=0x%08lX", hr);
    return false;
  }

  // Output type: pick the decoder's own NV12 output type (it carries the
  // attributes the MFT requires, e.g. frame size). Fall back to the first
  // available type when NV12 is not offered.
  IMFMediaType* out_type = nullptr;
  for (DWORD i = 0; i < 64; ++i) {
    IMFMediaType* avail = nullptr;
    if (FAILED(transform_->GetOutputAvailableType(0, i, &avail))) break;
    GUID subtype{};
    avail->GetGUID(MF_MT_SUBTYPE, &subtype);
    if (subtype == MFVideoFormat_NV12) {
      out_type = avail;
      break;
    }
    if (!out_type) out_type = avail;  // remember first candidate
    else avail->Release();
  }
  if (!out_type) {
    Log::Line("decoder: no available output types");
    return false;
  }
  hr = transform_->SetOutputType(0, out_type, 0);
  out_type->Release();
  if (FAILED(hr)) {
    Log::Line("decoder SetOutputType hr=0x%08lX", hr);
    return false;
  }

  // Low-latency hints where supported.
  ICodecAPI* codec_api = nullptr;
  if (SUCCEEDED(transform_->QueryInterface(__uuidof(ICodecAPI),
                                           reinterpret_cast<void**>(&codec_api)))) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_UI4;
    v.ulVal = 1;
    codec_api->SetValue(&CODECAPI_AVLowLatencyMode, &v);
    VariantClear(&v);
    codec_api->Release();
  }

  hr = transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
  if (FAILED(hr)) Log::Line("decoder BeginStreaming hr=0x%08lX", hr);
  transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
  return true;
}

bool H264Decoder::Feed(const uint8_t* annexb, size_t len, uint64_t ts_us) {
  if (!transform_ || !annexb || len == 0) return false;
  last_ts_us_ = ts_us;

  IMFMediaBuffer* buf = nullptr;
  HRESULT hr = MFCreateMemoryBuffer(static_cast<DWORD>(len), &buf);
  if (FAILED(hr)) return false;
  BYTE* dst = nullptr;
  hr = buf->Lock(&dst, nullptr, nullptr);
  if (FAILED(hr)) {
    buf->Release();
    return false;
  }
  memcpy(dst, annexb, len);
  buf->Unlock();

  IMFSample* sample = nullptr;
  hr = MFCreateSample(&sample);
  if (FAILED(hr)) {
    buf->Release();
    return false;
  }
  sample->AddBuffer(buf);
  buf->Release();
  sample->SetSampleTime(static_cast<LONGLONG>(ts_us * 10));
  sample->SetSampleDuration(0);

  const HRESULT input_hr = transform_->ProcessInput(0, sample, 0);
  sample->Release();
  return input_hr == S_OK || input_hr == MF_E_NOTACCEPTING;
}

bool H264Decoder::GetFrame(std::vector<uint8_t>* nv12, uint32_t* width, uint32_t* height,
                           uint64_t* ts_us) {
  if (!transform_) return false;

  MFT_OUTPUT_STREAM_INFO info{};
  HRESULT hr = transform_->GetOutputStreamInfo(0, &info);
  bool have_info = SUCCEEDED(hr);

  for (int attempts = 0; attempts < 4; ++attempts) {
    MFT_OUTPUT_DATA_BUFFER out{};
    out.dwStreamID = 0;

    IMFSample* sample = nullptr;
    if (have_info && (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0) {
      hr = MFCreateSample(&sample);
      if (FAILED(hr)) return false;
      IMFMediaBuffer* buf = nullptr;
      hr = MFCreateMemoryBuffer(info.cbSize ? info.cbSize : (1920 * 1080 * 3 / 2), &buf);
      if (FAILED(hr)) {
        sample->Release();
        return false;
      }
      sample->AddBuffer(buf);
      buf->Release();
      out.pSample = sample;
    }

    DWORD status = 0;
    hr = transform_->ProcessOutput(0, 1, &out, &status);
    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
      if (sample) sample->Release();
      return false;  // no frame available yet
    }
    if (FAILED(hr)) {
      if (sample) sample->Release();
      return false;
    }

    IMFSample* got = out.pSample ? out.pSample : sample;
    if (!got) return false;

    IMFMediaBuffer* buf = nullptr;
    hr = got->GetBufferByIndex(0, &buf);
    if (FAILED(hr)) {
      hr = got->ConvertToContiguousBuffer(&buf);
    }
    if (SUCCEEDED(hr) && buf) {
      BYTE* src = nullptr;
      DWORD max_len = 0, cur_len = 0;
      if (SUCCEEDED(buf->Lock(&src, &max_len, &cur_len)) && src) {
        // Determine geometry from output type.
        IMFMediaType* out_type = nullptr;
        UINT32 w = 0, h = 0;
        if (SUCCEEDED(transform_->GetOutputCurrentType(0, &out_type))) {
          MFGetAttributeSize(out_type, MF_MT_FRAME_SIZE, &w, &h);
          out_type->Release();
        }
        if (w == 0 || h == 0) {
          w = 1280;
          h = 720;
        }
        const size_t frame_bytes = static_cast<size_t>(w) * h * 3 / 2;
        if (cur_len >= static_cast<DWORD>(frame_bytes)) {
          nv12->assign(src, src + frame_bytes);
          if (width) *width = w;
          if (height) *height = h;
          if (ts_us) *ts_us = last_ts_us_;
        }
        buf->Unlock();
      }
      buf->Release();
    }
    LONGLONG sample_time = 0;
    got->GetSampleTime(&sample_time);
    if (ts_us && sample_time > 0) *ts_us = static_cast<uint64_t>(sample_time / 10);
    got->Release();
    // `got` may be either the MFT-provided sample or the one we allocated; the
    // single Release above covers both cases.

    if (nv12 && !nv12->empty()) return true;
    // Loop again if the MFT emitted multiple outputs.
  }
  return false;
}

}  // namespace qtw
