// qtitpcwebcam — DirectShow virtual camera source filter.
//
// A self-contained software video capture source that publishes the frames it
// receives from qtitpcwebcam Desktop through the shared frame buffer (see
// common/SharedFrameBuffer.h). Implemented without the DirectShow Base Classes
// library: all COM interfaces are implemented here.
//
// Filter interfaces: IBaseFilter, IAMFilterMiscFlags.
// Output pin interfaces: IPin, IEnumMediaTypes (peer), IAMStreamConfig,
// IMediaSeeking (stub).
#ifndef QTITPCWEBCAM_VC_FILTER_H
#define QTITPCWEBCAM_VC_FILTER_H
#ifdef QTW_VC_DEBUG
#include <cstdio>
#endif

#include <windows.h>
#include <dshow.h>
#include <cstdint>

// Stable class id for the qtitpcwebcam virtual camera.
constexpr GUID CLSID_qtitpcwebcamFilter = {
    0xb7a3f2c1, 0x8d94, 0x4e52, {0x9a, 0x6b, 0x3c, 0x5d, 0x7e, 0x8f, 0x9a, 0x01}};

// The non-delegating IUnknown used for COM aggregation support (same iid as the
// DirectShow Base Classes definition).
MIDL_INTERFACE("56a868c3-0ad4-11ce-b03a-0020af0ba770")
INonDelegatingUnknown : public IUnknown {
 public:
  virtual HRESULT STDMETHODCALLTYPE NonDelegatingQueryInterface(REFIID, void**) = 0;
  virtual ULONG STDMETHODCALLTYPE NonDelegatingAddRef() = 0;
  virtual ULONG STDMETHODCALLTYPE NonDelegatingRelease() = 0;
};

namespace qtw {

class VcOutputPin;
class VcWorkerThread;

// Live COM object count (shared with Registration.cpp for DllCanUnloadNow).
extern volatile LONG g_qtw_object_count;

// ---------------------------------------------------------------- VcSourceFilter
class VcSourceFilter : public IBaseFilter,
                       public IAMFilterMiscFlags,
                       public INonDelegatingUnknown {
 public:
  // INonDelegatingUnknown.
  HRESULT STDMETHODCALLTYPE NonDelegatingQueryInterface(REFIID riid, void** ppv) override;
  ULONG STDMETHODCALLTYPE NonDelegatingAddRef() override;
  ULONG STDMETHODCALLTYPE NonDelegatingRelease() override;

  // IUnknown (delegating).
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    return NonDelegatingQueryInterface(riid, ppv);
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return NonDelegatingAddRef(); }
  ULONG STDMETHODCALLTYPE Release() override { return NonDelegatingRelease(); }

  // IPersist.
  HRESULT STDMETHODCALLTYPE GetClassID(CLSID* pClassID) override;

  // IMediaFilter.
  HRESULT STDMETHODCALLTYPE Stop() override;
  HRESULT STDMETHODCALLTYPE Pause() override;
  HRESULT STDMETHODCALLTYPE Run(REFERENCE_TIME tStart) override;
  HRESULT STDMETHODCALLTYPE GetState(DWORD dwMilliSecsTimeout, FILTER_STATE* pState) override;
  HRESULT STDMETHODCALLTYPE SetSyncSource(IReferenceClock* pClock) override;
  HRESULT STDMETHODCALLTYPE GetSyncSource(IReferenceClock** pClock) override;

  // IBaseFilter.
  HRESULT STDMETHODCALLTYPE EnumPins(IEnumPins** ppEnum) override;
  HRESULT STDMETHODCALLTYPE FindPin(LPCWSTR Id, IPin** ppPin) override;
  HRESULT STDMETHODCALLTYPE QueryFilterInfo(FILTER_INFO* pInfo) override;
  HRESULT STDMETHODCALLTYPE JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName) override;
  HRESULT STDMETHODCALLTYPE QueryVendorInfo(WCHAR** pVendorInfo) override;

  // IAMFilterMiscFlags.
  ULONG STDMETHODCALLTYPE GetMiscFlags() override;

  VcSourceFilter();
  ~VcSourceFilter();

  IReferenceClock* Clock() const { return clock_; }
  IFilterGraph* Graph() const { return graph_; }
  VcOutputPin* Pin() const { return pin_; }

  CRITICAL_SECTION& StateLock() { return state_lock_; }
  FILTER_STATE State() const { return state_; }
  void SetState(FILTER_STATE s) { state_ = s; }
  REFERENCE_TIME StartTime() const { return start_time_; }
  void SetStartTime(REFERENCE_TIME t) { start_time_ = t; }

 private:
  LONG ref_count_ = 1;  // non-delegating refcount
  IReferenceClock* clock_ = nullptr;
  IFilterGraph* graph_ = nullptr;
  WCHAR filter_name_[128] = L"qtitpcwebcam Virtual Camera";
  VcOutputPin* pin_ = nullptr;
  CRITICAL_SECTION state_lock_{};
  FILTER_STATE state_ = State_Stopped;
  REFERENCE_TIME start_time_ = 0;
};

// ---------------------------------------------------------------- VcOutputPin
class VcOutputPin : public IPin, public IAMStreamConfig, public IMediaSeeking,
                    public IKsPropertySet, public INonDelegatingUnknown {
 public:
  // INonDelegatingUnknown.
  HRESULT STDMETHODCALLTYPE NonDelegatingQueryInterface(REFIID riid, void** ppv) override;
  ULONG STDMETHODCALLTYPE NonDelegatingAddRef() override;
  ULONG STDMETHODCALLTYPE NonDelegatingRelease() override;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    return NonDelegatingQueryInterface(riid, ppv);
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return NonDelegatingAddRef(); }
  ULONG STDMETHODCALLTYPE Release() override { return NonDelegatingRelease(); }

  // IPin — connection management.
  HRESULT STDMETHODCALLTYPE Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) override;
  HRESULT STDMETHODCALLTYPE ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt) override;
  HRESULT STDMETHODCALLTYPE Disconnect() override;
  // IPin — pin information.
  HRESULT STDMETHODCALLTYPE ConnectedTo(IPin** ppPin) override;
  HRESULT STDMETHODCALLTYPE ConnectionMediaType(AM_MEDIA_TYPE* pmt) override;
  HRESULT STDMETHODCALLTYPE QueryPinInfo(PIN_INFO* pInfo) override;
  HRESULT STDMETHODCALLTYPE QueryDirection(PIN_DIRECTION* pPinDir) override;
  HRESULT STDMETHODCALLTYPE QueryId(LPWSTR* Id) override;
  // IPin — enumerator support.
  HRESULT STDMETHODCALLTYPE EnumMediaTypes(IEnumMediaTypes** ppEnum) override;
  // IPin — downstream notifications (source pins do not receive data).
  HRESULT STDMETHODCALLTYPE QueryAccept(const AM_MEDIA_TYPE* pmt) override;
  HRESULT STDMETHODCALLTYPE EndOfStream() override { return S_OK; }
  HRESULT STDMETHODCALLTYPE BeginFlush() override { return S_OK; }
  HRESULT STDMETHODCALLTYPE EndFlush() override { return S_OK; }
  HRESULT STDMETHODCALLTYPE NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }

  // IAMStreamConfig.
  HRESULT STDMETHODCALLTYPE SetFormat(AM_MEDIA_TYPE* pmt) override;
  HRESULT STDMETHODCALLTYPE GetFormat(AM_MEDIA_TYPE** pmt) override;
  HRESULT STDMETHODCALLTYPE GetNumberOfCapabilities(int* iCount, int* iSize) override;
  HRESULT STDMETHODCALLTYPE GetStreamCaps(int iIndex, AM_MEDIA_TYPE** pmt, BYTE* pSCC) override;

  // IKsPropertySet — the Capture Graph Builder locates capture pins by asking
  // for AMPROPERTY_PIN_CATEGORY, so a real category answer is required.
  HRESULT STDMETHODCALLTYPE Set(REFGUID guidPropSet, DWORD dwPropID, void* pInstanceData,
                                DWORD cbInstanceData, void* pPropData,
                                DWORD cbPropData) override;
  HRESULT STDMETHODCALLTYPE Get(REFGUID guidPropSet, DWORD dwPropID, void* pInstanceData,
                                DWORD cbInstanceData, void* pPropData, DWORD cbPropData,
                                DWORD* pcbReturned) override;
  HRESULT STDMETHODCALLTYPE QuerySupported(REFGUID guidPropSet, DWORD dwPropID,
                                           DWORD* pTypeSupport) override;

  // IMediaSeeking (stub — sources rarely need real seeking).
  HRESULT STDMETHODCALLTYPE GetCapabilities(DWORD* pCapabilities) override {
    if (pCapabilities) *pCapabilities = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE CheckCapabilities(DWORD* pCapabilities) override {
    if (pCapabilities) *pCapabilities = 0;
    return S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE IsFormatSupported(const GUID*) override { return S_FALSE; }
  HRESULT STDMETHODCALLTYPE QueryPreferredFormat(GUID* pFormat) override {
    if (!pFormat) return E_POINTER;
    *pFormat = TIME_FORMAT_MEDIA_TIME;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetTimeFormat(const GUID*) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE GetPositions(LONGLONG* pCurrent, LONGLONG* pStop) override {
    if (pCurrent) *pCurrent = 0;
    if (pStop) *pStop = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetCurrentPosition(LONGLONG* pCurrent) override {
    if (!pCurrent) return E_POINTER;
    *pCurrent = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetStopPosition(LONGLONG* pStop) override {
    if (!pStop) return E_POINTER;
    *pStop = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetAvailable(LONGLONG* pEarliest, LONGLONG* pLatest) override {
    if (pEarliest) *pEarliest = 0;
    if (pLatest) *pLatest = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDuration(LONGLONG* pDuration) override {
    if (!pDuration) return E_POINTER;
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE GetRate(double* pdRate) override {
    if (!pdRate) return E_POINTER;
    *pdRate = 1.0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetRate(double) override { return E_INVALIDARG; }
  HRESULT STDMETHODCALLTYPE GetPreroll(LONGLONG* pllPreroll) override {
    if (!pllPreroll) return E_POINTER;
    *pllPreroll = 0;
    return S_OK;
  }
  // NOTE: the Win32 GetTimeFormat macro renames IMediaSeeking::GetTimeFormat
  // to GetTimeFormatW; the W-spelling is required to override it.
  HRESULT STDMETHODCALLTYPE GetTimeFormatW(GUID* pFormat) override {
    if (pFormat) *pFormat = TIME_FORMAT_MEDIA_TIME;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetPositions(LONGLONG*, DWORD, LONGLONG*, DWORD) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE IsUsingTimeFormat(const GUID*) override { return E_NOTIMPL; }
  HRESULT STDMETHODCALLTYPE ConvertTimeFormat(LONGLONG*, const GUID*, LONGLONG, const GUID*) override { return E_NOTIMPL; }

  // Internals.
  VcOutputPin(VcSourceFilter* owner);
  ~VcOutputPin();

  VcSourceFilter* Owner() const { return owner_; }

  const AM_MEDIA_TYPE& MediaType() const { return mt_; }
  bool IsConnected() const { return connected_pin_ != nullptr; }
  uint32_t Width() const { return width_; }
  uint32_t Height() const { return height_; }
  uint32_t Fps() const { return fps_; }
  bool WantsYuy2() const { return wants_yuy2_; }

  // Worker lifecycle, driven by the filter's state transitions.
  bool StartWorker();
  void StopWorker();

  // Called by the worker thread: deliver one frame. Blocks while delivering.
  HRESULT DeliverSample(const uint8_t* nv12, uint32_t width, uint32_t height,
                        uint64_t ts_us, bool placeholder);

  // Media type helpers.
  static HRESULT BuildMediaType(bool yuy2, uint32_t w, uint32_t h, uint32_t fps,
                                AM_MEDIA_TYPE** out);
  static void FreeMediaType(AM_MEDIA_TYPE* mt);

 private:
  HRESULT NegotiateAllocator(IMemInputPin* input);

  VcSourceFilter* owner_ = nullptr;
  LONG ref_count_ = 1;

  IPin* connected_pin_ = nullptr;
  IMemInputPin* mem_input_ = nullptr;
  IMemAllocator* allocator_ = nullptr;
  AM_MEDIA_TYPE mt_{};
  bool mt_allocated_ = false;
  bool wants_yuy2_ = false;
  uint32_t width_ = 1280, height_ = 720, fps_ = 30;
  VcWorkerThread* worker_ = nullptr;
};

// ---------------------------------------------------------------- Enumerators
class VcEnumPins : public IEnumPins {
 public:
  explicit VcEnumPins(VcSourceFilter* filter);
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
  ULONG STDMETHODCALLTYPE AddRef() override;
  ULONG STDMETHODCALLTYPE Release() override;
  HRESULT STDMETHODCALLTYPE Next(ULONG cPins, IPin** ppPins, ULONG* pcFetched) override;
  HRESULT STDMETHODCALLTYPE Skip(ULONG cPins) override;
  HRESULT STDMETHODCALLTYPE Reset() override;
  HRESULT STDMETHODCALLTYPE Clone(IEnumPins** ppEnum) override;

 private:
  ~VcEnumPins() = default;
  LONG ref_count_ = 1;
  VcSourceFilter* filter_ = nullptr;
  ULONG index_ = 0;
};

class VcEnumMediaTypes : public IEnumMediaTypes {
 public:
  VcEnumMediaTypes(VcOutputPin* pin, ULONG index);
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
  ULONG STDMETHODCALLTYPE AddRef() override;
  ULONG STDMETHODCALLTYPE Release() override;
  HRESULT STDMETHODCALLTYPE Next(ULONG cMediaTypes, AM_MEDIA_TYPE** ppMediaTypes,
                                 ULONG* pcFetched) override;
  HRESULT STDMETHODCALLTYPE Skip(ULONG cMediaTypes) override;
  HRESULT STDMETHODCALLTYPE Reset() override;
  HRESULT STDMETHODCALLTYPE Clone(IEnumMediaTypes** ppEnum) override;

 private:
  ~VcEnumMediaTypes() = default;
  LONG ref_count_ = 1;
  VcOutputPin* pin_ = nullptr;
  ULONG index_ = 0;
};

// Worker thread: drives frame delivery while the filter is active.
class VcWorkerThread {
 public:
  explicit VcWorkerThread(VcOutputPin* pin);
  ~VcWorkerThread();

  void RunLoop();  // runs until stopped (executed on the worker thread)

 private:
  friend class VcOutputPin;
  bool Start();
  void Stop();
  static DWORD WINAPI ThreadProc(void* param);
  void RenderPlaceholder(uint8_t* nv12, uint32_t w, uint32_t h);

  VcOutputPin* pin_;
  HANDLE thread_ = nullptr;
  HANDLE stop_event_ = nullptr;
  volatile LONG running_ = 0;
  DWORD last_frame_ms_ = 0;
};

}  // namespace qtw

#endif  // QTITPCWEBCAM_VC_FILTER_H
