// qtitpcwebcam — Media Foundation virtual camera media source (Windows 11 22H2+).
//
// A minimal but complete IMFMediaSource with one NV12 IMFMediaStream, fed from
// the qtitpcwebcam shared frame buffer. Used by MFCreateVirtualCamera on
// Windows 11 to expose "qtitpcwebcam Virtual Camera" to Media Foundation apps.
//
// Delivery model: RequestSample() stores the caller's token; a worker thread
// inside the source pulls the newest NV12 frame from the shared buffer, wraps
// it in an IMFSample (attaching the token via MFSampleExtension_Token) and
// queues a MEMediaSample event on the stream's event queue.
#ifndef QTITPCWEBCAM_MF_MEDIA_SOURCE_H
#define QTITPCWEBCAM_MF_MEDIA_SOURCE_H

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfvirtualcamera.h>
#include <ks.h>
#include <ksmedia.h>
#include <cstdint>

// Stable GUIDs for the MF virtual camera.
constexpr GUID kVirtualCameraGuid = {
    0xc4d2e9b8, 0x7a61, 0x4f35, {0x8b, 0x29, 0x1e, 0x4a, 0x6c, 0x7d, 0x8e, 0x02}};
constexpr GUID kProviderGuid = {
    0xd5e3f0c9, 0x8b72, 0x4a46, {0x9c, 0x3a, 0x2f, 0x5b, 0x7d, 0x8e, 0x9f, 0x03}};
constexpr GUID kSensorGroupGuid = {
    0xe6f4a1da, 0x9c83, 0x4b57, {0x8d, 0x4b, 0x30, 0x6c, 0x8e, 0x9f, 0xa0, 0x04}};

namespace qtw {

class MfStream;

class MfMediaSource : public IMFMediaSource, public IMFGetService {
 public:
  MfMediaSource();

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
  ULONG STDMETHODCALLTYPE AddRef() override;
  ULONG STDMETHODCALLTYPE Release() override;

  // IMFMediaEventGenerator.
  HRESULT STDMETHODCALLTYPE GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override;
  HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* pCallback,
                                          IUnknown* punkState) override;
  HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* pResult,
                                        IMFMediaEvent** ppEvent) override;
  HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType met, REFGUID evExtendedType,
                                       HRESULT hrStatus, const PROPVARIANT* pvValue) override;

  // IMFMediaSource.
  HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* pdwCharacteristics) override;
  HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(
      IMFPresentationDescriptor** ppPresentationDescriptor) override;
  HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor* pPresentationDescriptor,
                                  const GUID* pguidTimeFormat,
                                  const PROPVARIANT* pvarStartPosition) override;
  HRESULT STDMETHODCALLTYPE Stop() override;
  HRESULT STDMETHODCALLTYPE Pause() override;
  HRESULT STDMETHODCALLTYPE Shutdown() override;

  // IMFGetService.
  HRESULT STDMETHODCALLTYPE GetService(REFGUID guidService, REFIID riid,
                                       LPVOID* ppvObject) override;

  HRESULT Init();

 private:
  friend class MfStream;
  void SetRunning(bool running);
  volatile LONG ref_ = 1;
  IMFMediaEventQueue* event_queue_ = nullptr;
  MfStream* stream_ = nullptr;
  IMFPresentationDescriptor* pd_ = nullptr;
  CRITICAL_SECTION lock_{};
  DWORD state_ = 0;  // 0 stopped, 1 paused, 2 running
  bool shutdown_ = false;
};

class MfStream : public IMFMediaStream {
 public:
  explicit MfStream(MfMediaSource* owner);
  ~MfStream();

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
  ULONG STDMETHODCALLTYPE AddRef() override;
  ULONG STDMETHODCALLTYPE Release() override;

  // IMFMediaEventGenerator.
  HRESULT STDMETHODCALLTYPE GetEvent(DWORD dwFlags, IMFMediaEvent** ppEvent) override;
  HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback* pCallback,
                                          IUnknown* punkState) override;
  HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult* pResult,
                                        IMFMediaEvent** ppEvent) override;
  HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType met, REFGUID evExtendedType,
                                       HRESULT hrStatus, const PROPVARIANT* pvValue) override;

  // IMFMediaStream.
  HRESULT STDMETHODCALLTYPE GetMediaSource(IMFMediaSource** ppMediaSource) override;
  HRESULT STDMETHODCALLTYPE GetStreamDescriptor(IMFStreamDescriptor** ppStreamDescriptor) override;
  HRESULT STDMETHODCALLTYPE RequestSample(IUnknown* pToken) override;

  // Internal.
  HRESULT Init(IMFMediaType* media_type);
  void SetRunning(bool running);
  void ShutdownStream();

 private:
  friend class MfMediaSource;
  static DWORD WINAPI PumpProc(void* param);
  void PumpLoop();
  HRESULT DeliverFrame(IUnknown* token);  // returns S_OK even when idle

  volatile LONG ref_ = 1;
  MfMediaSource* owner_ = nullptr;
  IMFMediaEventQueue* event_queue_ = nullptr;
  IMFStreamDescriptor* descriptor_ = nullptr;
  volatile LONG running_ = 0;
  bool shutdown_ = false;
  bool pending_request_ = false;
  IUnknown* pending_token_ = nullptr;
  HANDLE pump_thread_ = nullptr;
  HANDLE pump_stop_ = nullptr;
  uint64_t sample_pos_ = 0;
};

// Creates and registers the virtual camera (Windows 11 22H2+ only). The camera
// remains registered for as long as the calling process stays alive.
HRESULT RegisterVirtualCamera(IMFVirtualCamera** out_camera);
HRESULT UnregisterVirtualCamera(IMFVirtualCamera* camera);

}  // namespace qtw

#endif  // QTITPCWEBCAM_MF_MEDIA_SOURCE_H
