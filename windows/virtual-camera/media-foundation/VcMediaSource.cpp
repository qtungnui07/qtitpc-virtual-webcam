// qtitpcwebcam — Media Foundation virtual camera implementation.
#include "VcMediaSource.h"
#include "../common/SharedFrameBuffer.h"

#include <vector>

namespace qtw {

namespace {
constexpr wchar_t kPlaceholderText1[] = L"qtitpcwebcam";
constexpr wchar_t kPlaceholderText2[] = L"Waiting for device";
}  // namespace

// ================================================================== MfMediaSource

MfMediaSource::MfMediaSource() {
  InitializeCriticalSection(&lock_);
}

HRESULT MfMediaSource::QueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_POINTER;
  if (riid == __uuidof(IUnknown)) {
    *ppv = static_cast<IUnknown*>(static_cast<IMFMediaSource*>(this));
  } else if (riid == __uuidof(IMFMediaSource) || riid == __uuidof(IMFMediaEventGenerator)) {
    *ppv = static_cast<IMFMediaSource*>(this);
  } else if (riid == __uuidof(IMFGetService)) {
    *ppv = static_cast<IMFGetService*>(this);
  } else {
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  reinterpret_cast<IUnknown*>(*ppv)->AddRef();
  return S_OK;
}

ULONG MfMediaSource::AddRef() { return InterlockedIncrement(&ref_); }

ULONG MfMediaSource::Release() {
  const LONG r = InterlockedDecrement(&ref_);
  if (r == 0) {
    if (stream_) { stream_->ShutdownStream(); stream_->Release(); stream_ = nullptr; }
    if (pd_) pd_->Release();
    if (event_queue_) event_queue_->Release();
    DeleteCriticalSection(&lock_);
    delete this;
  }
  return r;
}

HRESULT MfMediaSource::Init() {
  HRESULT hr = MFCreateEventQueue(&event_queue_);
  if (FAILED(hr)) return hr;

  // NV12 1280x720@30 fixed media type (matches the stream we feed).
  IMFMediaType* mt = nullptr;
  hr = MFCreateMediaType(&mt);
  if (FAILED(hr)) return hr;
  mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
  mt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
  mt->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
  mt->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
  mt->SetUINT32(MF_MT_SAMPLE_SIZE, 1280 * 720 * 3 / 2);
  mt->SetUINT64(MF_MT_FRAME_SIZE, (static_cast<UINT64>(1280) << 32) | 720);
  mt->SetUINT64(MF_MT_FRAME_RATE, (static_cast<UINT64>(30) << 32) | 1);
  mt->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, (static_cast<UINT64>(1) << 32) | 1);

  stream_ = new (std::nothrow) MfStream(this);
  if (!stream_) {
    mt->Release();
    return E_OUTOFMEMORY;
  }
  hr = stream_->Init(mt);
  mt->Release();
  if (FAILED(hr)) return hr;

  IMFStreamDescriptor* sd = nullptr;
  hr = stream_->GetStreamDescriptor(&sd);
  if (FAILED(hr)) return hr;

  hr = MFCreatePresentationDescriptor(1, &sd, &pd_);
  sd->Release();
  if (FAILED(hr)) return hr;
  pd_->SelectStream(0);
  return S_OK;
}

HRESULT MfMediaSource::GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) {
  if (!event_queue_) return MF_E_SHUTDOWN;
  return event_queue_->GetEvent(dwFlags, ppEvent);
}

HRESULT MfMediaSource::BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) {
  if (!event_queue_) return MF_E_SHUTDOWN;
  return event_queue_->BeginGetEvent(pCallback, punkState);
}

HRESULT MfMediaSource::EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) {
  if (!event_queue_) return MF_E_SHUTDOWN;
  return event_queue_->EndGetEvent(pResult, ppEvent);
}

HRESULT MfMediaSource::QueueEvent(MediaEventType met, REFGUID evExtendedType,
                                  HRESULT hrStatus, const PROPVARIANT* pvValue) {
  if (!event_queue_) return MF_E_SHUTDOWN;
  return event_queue_->QueueEventParamVar(met, evExtendedType, hrStatus, pvValue);
}

HRESULT MfMediaSource::GetCharacteristics(DWORD* pdwCharacteristics) {
  if (!pdwCharacteristics) return E_POINTER;
  *pdwCharacteristics = MFMEDIASOURCE_IS_LIVE;
  return S_OK;
}

HRESULT MfMediaSource::CreatePresentationDescriptor(
    IMFPresentationDescriptor** ppPresentationDescriptor) {
  if (!ppPresentationDescriptor) return E_POINTER;
  EnterCriticalSection(&lock_);
  if (shutdown_) {
    LeaveCriticalSection(&lock_);
    return MF_E_SHUTDOWN;
  }
  *ppPresentationDescriptor = pd_;
  if (*ppPresentationDescriptor) (*ppPresentationDescriptor)->AddRef();
  LeaveCriticalSection(&lock_);
  return *ppPresentationDescriptor ? S_OK : E_UNEXPECTED;
}

HRESULT MfMediaSource::Start(IMFPresentationDescriptor*, const GUID*,
                             const PROPVARIANT*) {
  EnterCriticalSection(&lock_);
  if (shutdown_) {
    LeaveCriticalSection(&lock_);
    return MF_E_SHUTDOWN;
  }
  const bool was_running = state_ == 2;
  state_ = 2;
  LeaveCriticalSection(&lock_);

  SetRunning(true);
  if (stream_ && stream_->event_queue_) {
    if (!was_running) {
      stream_->event_queue_->QueueEventParamVar(MENewStream, GUID_NULL, S_OK, nullptr);
      event_queue_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, nullptr);
    } else {
      event_queue_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, nullptr);
    }
  }
  return S_OK;
}

HRESULT MfMediaSource::Stop() {
  EnterCriticalSection(&lock_);
  if (shutdown_) {
    LeaveCriticalSection(&lock_);
    return MF_E_SHUTDOWN;
  }
  state_ = 0;
  LeaveCriticalSection(&lock_);
  SetRunning(false);
  if (stream_ && stream_->event_queue_) {
    stream_->event_queue_->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr);
  }
  if (event_queue_) event_queue_->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
  return S_OK;
}

HRESULT MfMediaSource::Pause() {
  EnterCriticalSection(&lock_);
  if (shutdown_) {
    LeaveCriticalSection(&lock_);
    return MF_E_SHUTDOWN;
  }
  state_ = 1;
  LeaveCriticalSection(&lock_);
  SetRunning(false);
  if (stream_ && stream_->event_queue_) {
    stream_->event_queue_->QueueEventParamVar(MEStreamPaused, GUID_NULL, S_OK, nullptr);
  }
  if (event_queue_) event_queue_->QueueEventParamVar(MESourcePaused, GUID_NULL, S_OK, nullptr);
  return S_OK;
}

HRESULT MfMediaSource::Shutdown() {
  EnterCriticalSection(&lock_);
  if (shutdown_) {
    LeaveCriticalSection(&lock_);
    return S_OK;
  }
  shutdown_ = true;
  LeaveCriticalSection(&lock_);
  SetRunning(false);
  if (stream_) stream_->ShutdownStream();
  if (event_queue_) event_queue_->Shutdown();
  return S_OK;
}

HRESULT MfMediaSource::GetService(REFGUID guidService, REFIID riid, LPVOID* ppvObject) {
  (void)guidService;
  if (!ppvObject) return E_POINTER;
  // Frames come from the shared buffer; camera-driver control surfaces are not
  // implemented, so unknown services are declined cleanly.
  if (riid == __uuidof(IUnknown)) {
    *ppvObject = static_cast<IUnknown*>(static_cast<IMFMediaSource*>(this));
    AddRef();
    return S_OK;
  }
  *ppvObject = nullptr;
  return E_NOINTERFACE;
}

void MfMediaSource::SetRunning(bool running) {
  if (stream_) stream_->SetRunning(running);
}

// ================================================================== MfStream

MfStream::MfStream(MfMediaSource* owner) : owner_(owner) {
  owner_->AddRef();
}

MfStream::~MfStream() {
  ShutdownStream();
  if (event_queue_) event_queue_->Release();
  if (descriptor_) descriptor_->Release();
  if (pending_token_) pending_token_->Release();
  if (pump_stop_) CloseHandle(pump_stop_);
  if (owner_) owner_->Release();
}

HRESULT MfStream::QueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_POINTER;
  if (riid == __uuidof(IUnknown)) {
    *ppv = static_cast<IUnknown*>(this);
  } else if (riid == __uuidof(IMFMediaStream) || riid == __uuidof(IMFMediaEventGenerator)) {
    *ppv = static_cast<IMFMediaStream*>(this);
  } else {
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  reinterpret_cast<IUnknown*>(*ppv)->AddRef();
  return S_OK;
}

ULONG MfStream::AddRef() { return InterlockedIncrement(&ref_); }

ULONG MfStream::Release() {
  const LONG r = InterlockedDecrement(&ref_);
  if (r == 0) delete this;
  return r;
}

HRESULT MfStream::Init(IMFMediaType* media_type) {
  HRESULT hr = MFCreateEventQueue(&event_queue_);
  if (FAILED(hr)) return hr;

  hr = MFCreateStreamDescriptor(0, 1, &media_type, &descriptor_);
  if (FAILED(hr)) return hr;

  IMFMediaTypeHandler* handler = nullptr;
  hr = descriptor_->GetMediaTypeHandler(&handler);
  if (SUCCEEDED(hr)) {
    handler->SetCurrentMediaType(media_type);
    handler->Release();
  }

  pump_stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!pump_stop_) return HRESULT_FROM_WIN32(GetLastError());
  pump_thread_ = CreateThread(nullptr, 0, PumpProc, this, 0, nullptr);
  if (!pump_thread_) return HRESULT_FROM_WIN32(GetLastError());
  return S_OK;
}

HRESULT MfStream::GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) {
  if (!event_queue_) return MF_E_SHUTDOWN;
  return event_queue_->GetEvent(dwFlags, ppEvent);
}

HRESULT MfStream::BeginGetEvent(IMFAsyncCallback* pCallback, IUnknown* punkState) {
  if (!event_queue_) return MF_E_SHUTDOWN;
  return event_queue_->BeginGetEvent(pCallback, punkState);
}

HRESULT MfStream::EndGetEvent(IMFAsyncResult* pResult, IMFMediaEvent** ppEvent) {
  if (!event_queue_) return MF_E_SHUTDOWN;
  return event_queue_->EndGetEvent(pResult, ppEvent);
}

HRESULT MfStream::QueueEvent(MediaEventType met, REFGUID evExtendedType,
                             HRESULT hrStatus, const PROPVARIANT* pvValue) {
  if (!event_queue_) return MF_E_SHUTDOWN;
  return event_queue_->QueueEventParamVar(met, evExtendedType, hrStatus, pvValue);
}

HRESULT MfStream::GetMediaSource(IMFMediaSource** ppMediaSource) {
  if (!ppMediaSource) return E_POINTER;
  *ppMediaSource = static_cast<IMFMediaSource*>(owner_);
  owner_->AddRef();
  return S_OK;
}

HRESULT MfStream::GetStreamDescriptor(IMFStreamDescriptor** ppStreamDescriptor) {
  if (!ppStreamDescriptor) return E_POINTER;
  *ppStreamDescriptor = descriptor_;
  if (*ppStreamDescriptor) (*ppStreamDescriptor)->AddRef();
  return *ppStreamDescriptor ? S_OK : E_UNEXPECTED;
}

HRESULT MfStream::RequestSample(IUnknown* pToken) {
  EnterCriticalSection(&owner_->lock_);
  if (shutdown_) {
    LeaveCriticalSection(&owner_->lock_);
    return MF_E_SHUTDOWN;
  }
  if (pToken) pToken->AddRef();
  if (pending_token_) pending_token_->Release();
  pending_token_ = pToken;
  pending_request_ = true;
  LeaveCriticalSection(&owner_->lock_);
  return S_OK;
}

void MfStream::SetRunning(bool running) { running_ = running ? 1 : 0; }

void MfStream::ShutdownStream() {
  running_ = 0;
  shutdown_ = true;
  if (pump_stop_) SetEvent(pump_stop_);
  if (pump_thread_) {
    WaitForSingleObject(pump_thread_, 3000);
    CloseHandle(pump_thread_);
    pump_thread_ = nullptr;
  }
  if (event_queue_) event_queue_->Shutdown();
}

DWORD WINAPI MfStream::PumpProc(void* param) {
  static_cast<MfStream*>(param)->PumpLoop();
  return 0;
}

void MfStream::PumpLoop() {
  while (!shutdown_) {
    if (!running_ || !pending_request_) {
      if (WaitForSingleObject(pump_stop_, 20) == WAIT_OBJECT_0) break;
      continue;
    }
    EnterCriticalSection(&owner_->lock_);
    IUnknown* token = pending_token_;
    pending_token_ = nullptr;
    pending_request_ = false;
    LeaveCriticalSection(&owner_->lock_);

    HRESULT hr = DeliverFrame(token);
    if (token) token->Release();
    if (FAILED(hr)) break;
  }
}

HRESULT MfStream::DeliverFrame(IUnknown* token) {
  if (shutdown_ || !event_queue_) return S_OK;

  FrameConsumer consumer;
  static thread_local FrameConsumer cached;
  FrameConsumer& c = cached;
  if (!c.Attached() && !c.Attach()) return S_OK;  // desktop not running yet

  const uint32_t frame_bytes = c.FrameBytes();
  if (frame_bytes == 0) return S_OK;
  std::vector<uint8_t> buf(frame_bytes);
  uint64_t ts_us = 0;
  uint32_t vseq = 0, flags = 0;
  bool live = c.GetLatest(80, buf.data(), &ts_us, &vseq, &flags);
  (void)vseq;

  IMFSample* sample = nullptr;
  IMFMediaBuffer* mbuf = nullptr;
  HRESULT hr = MFCreateMemoryBuffer(frame_bytes, &mbuf);
  if (FAILED(hr)) return hr;
  BYTE* dst = nullptr;
  hr = mbuf->Lock(&dst, nullptr, nullptr);
  if (SUCCEEDED(hr)) {
    if (live) {
      memcpy(dst, buf.data(), frame_bytes);
    } else {
      // Placeholder: mid-gray frame (text rendering requires a D3D surface we
      // do not attach here; a calm gray is preferred over garbage).
      memset(dst, 118, static_cast<size_t>(frame_bytes));
      memset(dst + static_cast<size_t>(frame_bytes) / 3 * 2, 128, frame_bytes / 6 * 2);
    }
    mbuf->Unlock();
  } else {
    mbuf->Release();
    return hr;
  }
  hr = MFCreateSample(&sample);
  if (FAILED(hr)) {
    mbuf->Release();
    return hr;
  }
  sample->AddBuffer(mbuf);
  mbuf->Release();

  sample->SetSampleTime(static_cast<LONGLONG>(ts_us * 10));
  sample->SetSampleDuration(333333);
  sample->SetUINT32(MFSampleExtension_Discontinuity, live ? FALSE : TRUE);
  if (token) sample->SetUnknown(MFSampleExtension_Token, token);

  PROPVARIANT var{};
  var.vt = VT_UNKNOWN;
  var.punkVal = sample;
  event_queue_->QueueEventParamVar(MEMediaSample, GUID_NULL, S_OK, &var);
  sample->Release();
  ++sample_pos_;
  return S_OK;
}

// ================================================================== registration

HRESULT RegisterVirtualCamera(IMFVirtualCamera** out_camera) {
  if (!out_camera) return E_POINTER;
  *out_camera = nullptr;

  auto* source = new (std::nothrow) MfMediaSource();
  if (!source) return E_OUTOFMEMORY;
  HRESULT hr = source->Init();
  if (FAILED(hr)) {
    source->Release();
    return hr;
  }

  hr = MFCreateVirtualCamera(
      MFVirtualCameraType_SoftwareCameraSource,
      MFVirtualCameraLifetime_Session,
      MFVirtualCameraAccess_CurrentUser,
      L"qtitpcwebcam Virtual Camera",
      L"qtitpcwebcam-virtual-camera",
      nullptr,  // categories: none
      0,
      out_camera);
  if (FAILED(hr)) {
    source->Release();
    return hr;
  }
  // Keep the source alive for the lifetime of the camera object.
  source->Release();
  return S_OK;
}

HRESULT UnregisterVirtualCamera(IMFVirtualCamera* camera) {
  if (!camera) return E_POINTER;
  return camera->Shutdown();
}

}  // namespace qtw
