// qtitpcwebcam — DirectShow virtual camera source filter implementation.
#include "VcFilter.h"
#include "../common/SharedFrameBuffer.h"

#include <new>
#include <uuids.h>
#include <vector>
#include <cstring>
#include <cstdint>

namespace qtw {

namespace {

// Build a FOURCC-based media subtype GUID.
constexpr GUID FourccGuid(uint32_t fourcc) {
  return {static_cast<unsigned long>(fourcc), 0x0000, 0x0010,
          {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
}
const GUID MEDIASUBTYPE_NV12_GUID = FourccGuid('21VN');  // 'NV12' little-endian
const GUID MEDIASUBTYPE_YUY2_GUID = FourccGuid('2YUY');

volatile LONG g_object_count = 0;  // live COM objects (DllCanUnloadNow)

void ModuleAdd() { InterlockedIncrement(&g_qtw_object_count); }
void ModuleRelease() { InterlockedDecrement(&g_qtw_object_count); }

}  // namespace

volatile LONG g_qtw_object_count = 0;

namespace {

// Advertised capture geometries (each advertised as NV12 and YUY2).
struct FormatEntry {
  uint32_t w, h, fps;
};
constexpr FormatEntry kFormats[] = {
    {640, 480, 30}, {1280, 720, 30}, {1920, 1080, 30},
};
constexpr int kFormatCount = static_cast<int>(sizeof(kFormats) / sizeof(kFormats[0]));
constexpr int kMediaTypeCount = kFormatCount * 2;

uint32_t FrameBytesFor(uint32_t w, uint32_t h) { return w * h * 3 / 2; }

HRESULT CopyMediaType(const AM_MEDIA_TYPE* src, AM_MEDIA_TYPE* dst) {
  *dst = *src;
  if (src->cbFormat && src->pbFormat) {
    dst->pbFormat = static_cast<BYTE*>(CoTaskMemAlloc(src->cbFormat));
    if (!dst->pbFormat) return E_OUTOFMEMORY;
    memcpy(dst->pbFormat, src->pbFormat, src->cbFormat);
  } else {
    dst->pbFormat = nullptr;
    dst->cbFormat = 0;
  }
  if (src->pUnk) {
    src->pUnk->AddRef();
    dst->pUnk = src->pUnk;
  }
  return S_OK;
}

bool IsEqualFmt(const GUID& a, const GUID& b) { return a == b; }

// NV12 -> YUY2 conversion (4:2:0 -> 4:2:2 interleaved).
void Nv12ToYuy2(const uint8_t* nv12, uint8_t* yuy2, uint32_t w, uint32_t h) {
  const uint8_t* y_plane = nv12;
  const uint8_t* uv_plane = nv12 + static_cast<size_t>(w) * h;
  const uint32_t half_w = w / 2;
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t* yrow = y_plane + static_cast<size_t>(y) * w;
    const uint8_t* uvrow = uv_plane + static_cast<size_t>(y / 2) * w;
    uint8_t* out = yuy2 + static_cast<size_t>(y) * w * 2;
    for (uint32_t x = 0; x < half_w; ++x) {
      out[4 * x + 0] = yrow[2 * x + 0];
      out[4 * x + 1] = uvrow[2 * x + 0];  // U
      out[4 * x + 2] = yrow[2 * x + 1];
      out[4 * x + 3] = uvrow[2 * x + 1];  // V
    }
  }
}

// Monotonic 100 ns clock for sample timestamps.
REFERENCE_TIME Now100ns() {
  LARGE_INTEGER freq, counter;
  QueryPerformanceFrequency(&freq);
  QueryPerformanceCounter(&counter);
  return static_cast<REFERENCE_TIME>(
      static_cast<double>(counter.QuadPart) * 10000000.0 / static_cast<double>(freq.QuadPart));
}

}  // namespace

// ================================================================== VcSourceFilter

VcSourceFilter::VcSourceFilter() {
  ModuleAdd();
  InitializeCriticalSection(&state_lock_);
  pin_ = new (std::nothrow) VcOutputPin(this);
}

VcSourceFilter::~VcSourceFilter() {
  if (pin_) {
    pin_->StopWorker();
    pin_->NonDelegatingRelease();
    pin_ = nullptr;
  }
  DeleteCriticalSection(&state_lock_);
  if (clock_) clock_->Release();
  if (graph_) graph_->Release();
  ModuleRelease();
}

HRESULT VcSourceFilter::NonDelegatingQueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_POINTER;
  if (riid == __uuidof(IUnknown)) {
    *ppv = static_cast<IUnknown*>(static_cast<INonDelegatingUnknown*>(this));
  } else if (riid == __uuidof(IBaseFilter) || riid == __uuidof(IMediaFilter) ||
             riid == __uuidof(IPersist)) {
    *ppv = static_cast<IBaseFilter*>(this);
  } else if (riid == __uuidof(IAMFilterMiscFlags)) {
    *ppv = static_cast<IAMFilterMiscFlags*>(this);
  } else {
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  reinterpret_cast<IUnknown*>(*ppv)->AddRef();
  return S_OK;
}

ULONG VcSourceFilter::NonDelegatingAddRef() { return InterlockedIncrement(&ref_count_); }

ULONG VcSourceFilter::NonDelegatingRelease() {
  const LONG r = InterlockedDecrement(&ref_count_);
  if (r == 0) delete this;
  return r;
}

HRESULT VcSourceFilter::GetClassID(CLSID* pClassID) {
  if (!pClassID) return E_POINTER;
  *pClassID = CLSID_qtitpcwebcamFilter;
  return S_OK;
}

HRESULT VcSourceFilter::Stop() {
  EnterCriticalSection(&state_lock_);
  if (pin_) pin_->StopWorker();
  state_ = State_Stopped;
  LeaveCriticalSection(&state_lock_);
  return S_OK;
}

HRESULT VcSourceFilter::Pause() {
#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-filter] Pause enter\n");
#endif
  EnterCriticalSection(&state_lock_);
  if (state_ == State_Stopped && pin_ && !pin_->StartWorker()) {
    LeaveCriticalSection(&state_lock_);
    return E_FAIL;
  }
  state_ = State_Paused;
  LeaveCriticalSection(&state_lock_);
  return S_OK;
}

HRESULT VcSourceFilter::Run(REFERENCE_TIME tStart) {
  EnterCriticalSection(&state_lock_);
  if (state_ == State_Stopped && pin_ && !pin_->StartWorker()) {
    LeaveCriticalSection(&state_lock_);
    return E_FAIL;
  }
  start_time_ = tStart;
  state_ = State_Running;
  LeaveCriticalSection(&state_lock_);
  return S_OK;
}

HRESULT VcSourceFilter::GetState(DWORD, FILTER_STATE* pState) {
  if (!pState) return E_POINTER;
  EnterCriticalSection(&state_lock_);
  *pState = state_;
  LeaveCriticalSection(&state_lock_);
  return S_OK;
}

HRESULT VcSourceFilter::SetSyncSource(IReferenceClock* pClock) {
  EnterCriticalSection(&state_lock_);
  if (clock_) clock_->Release();
  clock_ = pClock;
  if (clock_) clock_->AddRef();
  LeaveCriticalSection(&state_lock_);
  return S_OK;
}

HRESULT VcSourceFilter::GetSyncSource(IReferenceClock** pClock) {
  if (!pClock) return E_POINTER;
  EnterCriticalSection(&state_lock_);
  *pClock = clock_;
  if (*pClock) (*pClock)->AddRef();
  LeaveCriticalSection(&state_lock_);
  return S_OK;
}

HRESULT VcSourceFilter::EnumPins(IEnumPins** ppEnum) {
  if (!ppEnum) return E_POINTER;
  *ppEnum = new (std::nothrow) VcEnumPins(this);
  return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

HRESULT VcSourceFilter::FindPin(LPCWSTR Id, IPin** ppPin) {
  if (!Id || !ppPin) return E_POINTER;
  if (wcscmp(Id, L"Output") == 0 && pin_) {
    *ppPin = static_cast<IPin*>(pin_);
    pin_->AddRef();
    return S_OK;
  }
  *ppPin = nullptr;
  return VFW_E_NOT_FOUND;
}

HRESULT VcSourceFilter::QueryFilterInfo(FILTER_INFO* pInfo) {
  if (!pInfo) return E_POINTER;
  wcsncpy_s(pInfo->achName, filter_name_, _TRUNCATE);
  pInfo->pGraph = graph_;
  if (pInfo->pGraph) pInfo->pGraph->AddRef();
  return S_OK;
}

HRESULT VcSourceFilter::JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName) {
  EnterCriticalSection(&state_lock_);
  if (graph_) graph_->Release();
  graph_ = pGraph;
  if (graph_) graph_->AddRef();
  if (pName) wcsncpy_s(filter_name_, pName, _TRUNCATE);
  LeaveCriticalSection(&state_lock_);
  return S_OK;
}

HRESULT VcSourceFilter::QueryVendorInfo(WCHAR** pVendorInfo) {
  if (!pVendorInfo) return E_POINTER;
  const wchar_t* vendor = L"qtitpcwebcam";
  const size_t bytes = (wcslen(vendor) + 1) * sizeof(WCHAR);
  *pVendorInfo = static_cast<WCHAR*>(CoTaskMemAlloc(bytes));
  if (!*pVendorInfo) return E_OUTOFMEMORY;
  memcpy(*pVendorInfo, vendor, bytes);
  return S_OK;
}

ULONG VcSourceFilter::GetMiscFlags() { return AM_FILTER_MISC_FLAGS_IS_SOURCE; }

// ================================================================== VcOutputPin

VcOutputPin::VcOutputPin(VcSourceFilter* owner) : owner_(owner) {
  ModuleAdd();
  mt_.majortype = MEDIATYPE_Video;
  mt_.subtype = MEDIASUBTYPE_NV12_GUID;
  mt_.formattype = FORMAT_VideoInfo;
  mt_.bTemporalCompression = FALSE;
  mt_.bFixedSizeSamples = TRUE;
  mt_.lSampleSize = FrameBytesFor(1280, 720);
  mt_.pbFormat = static_cast<BYTE*>(CoTaskMemAlloc(sizeof(VIDEOINFOHEADER)));
  if (mt_.pbFormat) {
    mt_.cbFormat = sizeof(VIDEOINFOHEADER);
    ZeroMemory(mt_.pbFormat, sizeof(VIDEOINFOHEADER));
    auto* vih = reinterpret_cast<VIDEOINFOHEADER*>(mt_.pbFormat);
    vih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    vih->bmiHeader.biWidth = 1280;
    vih->bmiHeader.biHeight = 720;
    vih->bmiHeader.biPlanes = 1;
    vih->bmiHeader.biBitCount = 12;
    vih->bmiHeader.biCompression = '21VN';
    vih->bmiHeader.biSizeImage = FrameBytesFor(1280, 720);
    vih->AvgTimePerFrame = 333333;
  }
  mt_allocated_ = mt_.pbFormat != nullptr;
}

VcOutputPin::~VcOutputPin() {
  StopWorker();
  if (mt_allocated_ && mt_.pbFormat) CoTaskMemFree(mt_.pbFormat);
  if (mt_.pUnk) mt_.pUnk->Release();
  if (allocator_) allocator_->Release();
  if (mem_input_) mem_input_->Release();
  if (connected_pin_) connected_pin_->Release();
  ModuleRelease();
}

HRESULT VcOutputPin::NonDelegatingQueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_POINTER;
  if (riid == __uuidof(IUnknown)) {
    *ppv = static_cast<IUnknown*>(static_cast<INonDelegatingUnknown*>(this));
  } else if (riid == __uuidof(IPin)) {
    *ppv = static_cast<IPin*>(this);
  } else if (riid == __uuidof(IAMStreamConfig)) {
    *ppv = static_cast<IAMStreamConfig*>(this);
  } else if (riid == __uuidof(IKsPropertySet)) {
    *ppv = static_cast<IKsPropertySet*>(this);
  } else if (riid == __uuidof(IMediaSeeking)) {
    *ppv = static_cast<IMediaSeeking*>(this);
  } else {
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  reinterpret_cast<IUnknown*>(*ppv)->AddRef();
  return S_OK;
}

ULONG VcOutputPin::NonDelegatingAddRef() { return InterlockedIncrement(&ref_count_); }

ULONG VcOutputPin::NonDelegatingRelease() {
  const LONG r = InterlockedDecrement(&ref_count_);
  if (r == 0) delete this;
  return r;
}

// ---------------------------------------------------------------- connect flow

HRESULT VcOutputPin::Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) {
  if (!pReceivePin) return E_POINTER;
  auto* owner = owner_;
#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-pin] Connect enter\n");
#endif
  EnterCriticalSection(&owner->StateLock());

  if (connected_pin_) {
    LeaveCriticalSection(&owner->StateLock());
    return VFW_E_ALREADY_CONNECTED;
  }
  if (owner->State() != State_Stopped) {
    LeaveCriticalSection(&owner->StateLock());
    return VFW_E_NOT_STOPPED;
  }

  AM_MEDIA_TYPE chosen{};
  bool have_chosen = false;

  if (pmt && pmt->majortype != GUID_NULL && pmt->subtype != GUID_NULL) {
    if (QueryAccept(pmt) != S_OK) {
      LeaveCriticalSection(&owner->StateLock());
      return VFW_E_TYPE_NOT_ACCEPTED;
    }
    if (FAILED(CopyMediaType(pmt, &chosen))) {
      LeaveCriticalSection(&owner->StateLock());
      return E_OUTOFMEMORY;
    }
    have_chosen = true;
  } else {
    // Honor a format pinned through SetFormat before falling back to the
    // advertised enumeration.
    if (mt_allocated_ && pReceivePin->QueryAccept(&mt_) == S_OK &&
        SUCCEEDED(CopyMediaType(&mt_, &chosen))) {
      have_chosen = true;
    }
    for (int i = 0; i < kMediaTypeCount && !have_chosen; ++i) {
      AM_MEDIA_TYPE* candidate = nullptr;
      if (GetStreamCaps(i, &candidate, nullptr) == S_OK) {
        if (pReceivePin->QueryAccept(candidate) == S_OK &&
            SUCCEEDED(CopyMediaType(candidate, &chosen))) {
          have_chosen = true;
        }
        FreeMediaType(candidate);
      }
    }
    if (!have_chosen) {
      LeaveCriticalSection(&owner->StateLock());
      return VFW_E_NO_ACCEPTABLE_TYPES;
    }
  }

  HRESULT hr = pReceivePin->ReceiveConnection(this, &chosen);
#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-pin] ReceiveConnection hr=0x%08lX\n", hr);
#endif
  if (FAILED(hr)) {
    FreeMediaType(&chosen);
    LeaveCriticalSection(&owner->StateLock());
    return hr;
  }

  IMemInputPin* input = nullptr;
  hr = pReceivePin->QueryInterface(__uuidof(IMemInputPin), reinterpret_cast<void**>(&input));
#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-pin] QI(IMemInputPin) hr=0x%08lX\n", hr);
#endif
  if (FAILED(hr)) {
    pReceivePin->Disconnect();
    FreeMediaType(&chosen);
    LeaveCriticalSection(&owner->StateLock());
    return hr;
  }
  hr = NegotiateAllocator(input);
#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-pin] NegotiateAllocator hr=0x%08lX\n", hr);
#endif
  if (FAILED(hr)) {
    input->Release();
    pReceivePin->Disconnect();
    FreeMediaType(&chosen);
    LeaveCriticalSection(&owner->StateLock());
    return hr;
  }

  // Swap in the negotiated state.
  connected_pin_ = pReceivePin;
  connected_pin_->AddRef();
  mem_input_ = input;  // reference transferred
  if (mt_allocated_ && mt_.pbFormat) CoTaskMemFree(mt_.pbFormat);
  if (mt_.pUnk) { mt_.pUnk->Release(); mt_.pUnk = nullptr; }
  mt_ = chosen;
  mt_allocated_ = mt_.pbFormat != nullptr;

  if (mt_.formattype == FORMAT_VideoInfo && mt_.pbFormat &&
      mt_.cbFormat >= sizeof(VIDEOINFOHEADER)) {
    auto* vih = reinterpret_cast<const VIDEOINFOHEADER*>(mt_.pbFormat);
    width_ = static_cast<uint32_t>(vih->bmiHeader.biWidth);
    height_ = static_cast<uint32_t>(abs(vih->bmiHeader.biHeight));
    if (vih->AvgTimePerFrame > 0) {
      fps_ = static_cast<uint32_t>((10000000.0 / vih->AvgTimePerFrame) + 0.5);
      if (fps_ == 0) fps_ = 30;
    }
  }
  wants_yuy2_ = IsEqualFmt(mt_.subtype, MEDIASUBTYPE_YUY2_GUID);

#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-pin] Connect complete %ux%u@%u yuy2=%d\n", width_, height_, fps_,
          wants_yuy2_ ? 1 : 0);
#endif
  LeaveCriticalSection(&owner->StateLock());
  return S_OK;
}

HRESULT VcOutputPin::ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt) {
  if (!pConnector || !pmt) return E_POINTER;
  if (connected_pin_) return VFW_E_ALREADY_CONNECTED;
  if (QueryAccept(pmt) != S_OK) return VFW_E_TYPE_NOT_ACCEPTED;
  connected_pin_ = pConnector;
  connected_pin_->AddRef();
  AM_MEDIA_TYPE copy{};
  if (FAILED(CopyMediaType(pmt, &copy))) return E_OUTOFMEMORY;
  if (mt_allocated_ && mt_.pbFormat) CoTaskMemFree(mt_.pbFormat);
  if (mt_.pUnk) { mt_.pUnk->Release(); mt_.pUnk = nullptr; }
  mt_ = copy;
  mt_allocated_ = mt_.pbFormat != nullptr;
  return S_OK;
}

HRESULT VcOutputPin::Disconnect() {
  auto* owner = owner_;
  EnterCriticalSection(&owner->StateLock());
  if (!connected_pin_) {
    LeaveCriticalSection(&owner->StateLock());
    return S_FALSE;
  }
  if (owner->State() != State_Stopped) {
    LeaveCriticalSection(&owner->StateLock());
    return VFW_E_NOT_STOPPED;
  }
  if (allocator_) {
    allocator_->Decommit();
    allocator_->Release();
    allocator_ = nullptr;
  }
  if (mem_input_) { mem_input_->Release(); mem_input_ = nullptr; }
  connected_pin_->Release();
  connected_pin_ = nullptr;
  LeaveCriticalSection(&owner->StateLock());
  return S_OK;
}

HRESULT VcOutputPin::NegotiateAllocator(IMemInputPin* input) {
  IMemAllocator* alloc = nullptr;
  HRESULT hr = input->GetAllocator(&alloc);
  if (FAILED(hr) || !alloc) return FAILED(hr) ? hr : E_FAIL;

  ALLOCATOR_PROPERTIES props{}, actual{};
  hr = alloc->GetProperties(&props);
  if (FAILED(hr)) props = ALLOCATOR_PROPERTIES{};
  props.cBuffers = props.cBuffers > 2 ? props.cBuffers : 2;
  const uint32_t max_bytes = FrameBytesFor(1920, 1080);
  props.cbBuffer = static_cast<long>((max_bytes + 4095u) & ~4095u);
  props.cbAlign = props.cbAlign ? props.cbAlign : 1;
  props.cbPrefix = 0;
  hr = alloc->SetProperties(&props, &actual);
  if (FAILED(hr)) {
    alloc->Release();
    return hr;
  }
  hr = input->NotifyAllocator(alloc, TRUE);
  if (FAILED(hr)) {
    alloc->Release();
    return hr;
  }
  allocator_ = alloc;
  return S_OK;
}

HRESULT VcOutputPin::ConnectedTo(IPin** ppPin) {
  if (!ppPin) return E_POINTER;
  EnterCriticalSection(&owner_->StateLock());
  *ppPin = connected_pin_;
  if (*ppPin) (*ppPin)->AddRef();
  LeaveCriticalSection(&owner_->StateLock());
  return *ppPin ? S_OK : VFW_E_NOT_CONNECTED;
}

HRESULT VcOutputPin::ConnectionMediaType(AM_MEDIA_TYPE* pmt) {
  if (!pmt) return E_POINTER;
  EnterCriticalSection(&owner_->StateLock());
  if (!connected_pin_) {
    LeaveCriticalSection(&owner_->StateLock());
    return VFW_E_NOT_CONNECTED;
  }
  const HRESULT hr = CopyMediaType(&mt_, pmt);
  LeaveCriticalSection(&owner_->StateLock());
  return hr;
}

HRESULT VcOutputPin::QueryPinInfo(PIN_INFO* pInfo) {
  if (!pInfo) return E_POINTER;
  pInfo->pFilter = static_cast<IBaseFilter*>(owner_);
  owner_->AddRef();
  pInfo->dir = PINDIR_OUTPUT;
  wcsncpy_s(pInfo->achName, L"Output", _TRUNCATE);
  return S_OK;
}

HRESULT VcOutputPin::QueryDirection(PIN_DIRECTION* pPinDir) {
  if (!pPinDir) return E_POINTER;
  *pPinDir = PINDIR_OUTPUT;
  return S_OK;
}

HRESULT VcOutputPin::QueryId(LPWSTR* Id) {
  if (!Id) return E_POINTER;
  const wchar_t* id = L"Output";
  const size_t bytes = (wcslen(id) + 1) * sizeof(WCHAR);
  *Id = static_cast<LPWSTR>(CoTaskMemAlloc(bytes));
  if (!*Id) return E_OUTOFMEMORY;
  memcpy(*Id, id, bytes);
  return S_OK;
}

HRESULT VcOutputPin::EnumMediaTypes(IEnumMediaTypes** ppEnum) {
  if (!ppEnum) return E_POINTER;
  *ppEnum = new (std::nothrow) VcEnumMediaTypes(this, 0);
  return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

HRESULT VcOutputPin::QueryAccept(const AM_MEDIA_TYPE* pmt) {
  if (!pmt) return E_POINTER;
  if (pmt->majortype != MEDIATYPE_Video) return S_FALSE;
  if (!IsEqualFmt(pmt->subtype, MEDIASUBTYPE_NV12_GUID) &&
      !IsEqualFmt(pmt->subtype, MEDIASUBTYPE_YUY2_GUID)) {
    return S_FALSE;
  }
  if (pmt->formattype != FORMAT_VideoInfo || pmt->cbFormat < sizeof(VIDEOINFOHEADER) ||
      !pmt->pbFormat) {
    return S_FALSE;
  }
  auto* vih = reinterpret_cast<const VIDEOINFOHEADER*>(pmt->pbFormat);
  const LONG w = vih->bmiHeader.biWidth;
  const LONG h = abs(vih->bmiHeader.biHeight);
  bool ok = false;
  for (const auto& f : kFormats) {
    if (w == static_cast<LONG>(f.w) && h == static_cast<LONG>(f.h)) ok = true;
  }
  if (!ok) return S_FALSE;
  return S_OK;
}

// ---------------------------------------------------------------- IKsPropertySet

HRESULT VcOutputPin::Set(REFGUID, DWORD, void*, DWORD, void*, DWORD) {
  return E_NOTIMPL;
}

HRESULT VcOutputPin::Get(REFGUID guidPropSet, DWORD dwPropID, void*, DWORD,
                         void* pPropData, DWORD cbPropData, DWORD* pcbReturned) {
  if (guidPropSet == AMPROPSETID_Pin && dwPropID == AMPROPERTY_PIN_CATEGORY) {
    if (cbPropData < sizeof(GUID)) return E_NOT_SUFFICIENT_BUFFER;
    *static_cast<GUID*>(pPropData) = PIN_CATEGORY_CAPTURE;
    if (pcbReturned) *pcbReturned = sizeof(GUID);
    return S_OK;
  }
  return E_PROP_ID_UNSUPPORTED;
}

HRESULT VcOutputPin::QuerySupported(REFGUID guidPropSet, DWORD dwPropID,
                                    DWORD* pTypeSupport) {
  if (!pTypeSupport) return E_POINTER;
  if (guidPropSet == AMPROPSETID_Pin &&
      (dwPropID == AMPROPERTY_PIN_CATEGORY || dwPropID == AMPROPERTY_PIN_MEDIUM)) {
    *pTypeSupport = KSPROPERTY_SUPPORT_GET;
    return S_OK;
  }
  return E_PROP_ID_UNSUPPORTED;
}

// ---------------------------------------------------------------- IAMStreamConfig

HRESULT VcOutputPin::SetFormat(AM_MEDIA_TYPE* pmt) {
  if (!pmt) return E_POINTER;
  if (QueryAccept(pmt) != S_OK) return VFW_E_INVALIDMEDIATYPE;
  auto* owner = owner_;
  EnterCriticalSection(&owner->StateLock());

  if (connected_pin_) {
    // Dynamic format change is not supported in v1; reject a differing type.
    const bool same = IsEqualFmt(mt_.subtype, pmt->subtype) &&
                      mt_.cbFormat == pmt->cbFormat &&
                      memcmp(mt_.pbFormat, pmt->pbFormat, mt_.cbFormat) == 0;
    LeaveCriticalSection(&owner->StateLock());
    return same ? S_OK : VFW_E_RUNTIME_ERROR;
  }

  AM_MEDIA_TYPE copy{};
  HRESULT hr = CopyMediaType(pmt, &copy);
  if (SUCCEEDED(hr)) {
    if (mt_allocated_ && mt_.pbFormat) CoTaskMemFree(mt_.pbFormat);
    if (mt_.pUnk) { mt_.pUnk->Release(); mt_.pUnk = nullptr; }
    mt_ = copy;
    mt_allocated_ = mt_.pbFormat != nullptr;
    if (mt_.formattype == FORMAT_VideoInfo && mt_.pbFormat &&
        mt_.cbFormat >= sizeof(VIDEOINFOHEADER)) {
      auto* vih = reinterpret_cast<const VIDEOINFOHEADER*>(mt_.pbFormat);
      width_ = static_cast<uint32_t>(vih->bmiHeader.biWidth);
      height_ = static_cast<uint32_t>(abs(vih->bmiHeader.biHeight));
      if (vih->AvgTimePerFrame > 0) {
        fps_ = static_cast<uint32_t>((10000000.0 / vih->AvgTimePerFrame) + 0.5);
        if (fps_ == 0) fps_ = 30;
      }
    }
    wants_yuy2_ = IsEqualFmt(mt_.subtype, MEDIASUBTYPE_YUY2_GUID);
  }
  LeaveCriticalSection(&owner->StateLock());
  return hr;
}

HRESULT VcOutputPin::GetFormat(AM_MEDIA_TYPE** pmt) {
  if (!pmt) return E_POINTER;
  *pmt = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
  if (!*pmt) return E_OUTOFMEMORY;
  EnterCriticalSection(&owner_->StateLock());
  const HRESULT hr = CopyMediaType(&mt_, *pmt);
  LeaveCriticalSection(&owner_->StateLock());
  if (FAILED(hr)) {
    CoTaskMemFree(*pmt);
    *pmt = nullptr;
    return hr;
  }
  return S_OK;
}

HRESULT VcOutputPin::GetNumberOfCapabilities(int* iCount, int* iSize) {
  if (!iCount || !iSize) return E_POINTER;
  *iCount = kMediaTypeCount;
  *iSize = sizeof(VIDEO_STREAM_CONFIG_CAPS);
  return S_OK;
}

HRESULT VcOutputPin::GetStreamCaps(int iIndex, AM_MEDIA_TYPE** pmt, BYTE* pSCC) {
  if (!pmt) return E_POINTER;
  if (iIndex < 0 || iIndex >= kMediaTypeCount) return VFW_E_ENUM_OUT_OF_RANGE;
  const FormatEntry& f = kFormats[iIndex / 2];
  const bool yuy2 = (iIndex % 2) == 1;
  AM_MEDIA_TYPE* mt = nullptr;
  HRESULT hr = BuildMediaType(yuy2, f.w, f.h, f.fps, &mt);
  if (FAILED(hr)) return hr;
  if (pSCC) {
    auto* caps = reinterpret_cast<VIDEO_STREAM_CONFIG_CAPS*>(pSCC);
    ZeroMemory(caps, sizeof(*caps));
    caps->guid = FORMAT_VideoInfo;
    caps->InputSize.cx = static_cast<long>(f.w);
    caps->InputSize.cy = static_cast<long>(f.h);
    caps->MinCroppingSize.cx = static_cast<long>(f.w);
    caps->MinCroppingSize.cy = static_cast<long>(f.h);
    caps->MaxCroppingSize.cx = static_cast<long>(f.w);
    caps->MaxCroppingSize.cy = static_cast<long>(f.h);
    caps->CropGranularityX = 1;
    caps->CropGranularityY = 1;
    caps->CropAlignX = 1;
    caps->CropAlignY = 1;
    caps->MinOutputSize.cx = static_cast<long>(f.w);
    caps->MinOutputSize.cy = static_cast<long>(f.h);
    caps->MaxOutputSize.cx = static_cast<long>(f.w);
    caps->MaxOutputSize.cy = static_cast<long>(f.h);
    caps->OutputGranularityX = 1;
    caps->OutputGranularityY = 1;
    caps->MinFrameInterval = 166666;
    caps->MaxFrameInterval = 66666666;
  }
  *pmt = mt;
  return S_OK;
}

HRESULT VcOutputPin::BuildMediaType(bool yuy2, uint32_t w, uint32_t h, uint32_t fps,
                                    AM_MEDIA_TYPE** out) {
  auto* mt = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
  auto* vih = static_cast<VIDEOINFOHEADER*>(CoTaskMemAlloc(sizeof(VIDEOINFOHEADER)));
  if (!mt || !vih) {
    CoTaskMemFree(mt);
    CoTaskMemFree(vih);
    return E_OUTOFMEMORY;
  }
  ZeroMemory(mt, sizeof(*mt));
  ZeroMemory(vih, sizeof(*vih));
  mt->majortype = MEDIATYPE_Video;
  mt->subtype = yuy2 ? MEDIASUBTYPE_YUY2_GUID : MEDIASUBTYPE_NV12_GUID;
  mt->formattype = FORMAT_VideoInfo;
  mt->bTemporalCompression = FALSE;
  mt->bFixedSizeSamples = TRUE;
  mt->lSampleSize = FrameBytesFor(w, h);
  vih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  vih->bmiHeader.biWidth = static_cast<LONG>(w);
  vih->bmiHeader.biHeight = static_cast<LONG>(h);
  vih->bmiHeader.biPlanes = 1;
  vih->bmiHeader.biBitCount = yuy2 ? 16 : 12;
  vih->bmiHeader.biCompression = yuy2 ? '2YUY' : '21VN';
  vih->bmiHeader.biSizeImage = FrameBytesFor(w, h);
  vih->AvgTimePerFrame = 10000000 / fps;
  mt->pbFormat = reinterpret_cast<BYTE*>(vih);
  mt->cbFormat = sizeof(VIDEOINFOHEADER);
  *out = mt;
  return S_OK;
}

void VcOutputPin::FreeMediaType(AM_MEDIA_TYPE* mt) {
  if (!mt) return;
  if (mt->pbFormat) CoTaskMemFree(mt->pbFormat);
  if (mt->pUnk) mt->pUnk->Release();
  ZeroMemory(mt, sizeof(*mt));
}

// ---------------------------------------------------------------- worker control

bool VcOutputPin::StartWorker() {
  if (worker_) return true;
  auto* w = new (std::nothrow) VcWorkerThread(this);
  if (!w) return false;
  if (!w->Start()) {
    delete w;
    return false;
  }
  worker_ = w;
  return true;
}

void VcOutputPin::StopWorker() {
  if (!worker_) return;
  worker_->Stop();
  delete worker_;
  worker_ = nullptr;
}

// ---------------------------------------------------------------- delivery

HRESULT VcOutputPin::DeliverSample(const uint8_t* nv12, uint32_t width, uint32_t height,
                                   uint64_t ts_us, bool placeholder) {
  (void)placeholder;
  (void)ts_us;  // timestamps come from the filter clock below
#ifdef QTW_VC_DEBUG
  static int s_dbg_del = 0;
  if (++s_dbg_del <= 6) fprintf(stderr, "[vcam-pin] Deliver enter w=%u h=%u\n", width, height);
#endif
  if (!connected_pin_ || !mem_input_ || !allocator_) return VFW_E_NOT_CONNECTED;

  IMediaSample* sample = nullptr;
  HRESULT hr = allocator_->GetBuffer(&sample, nullptr, nullptr, 0);
#ifdef QTW_VC_DEBUG
  if (s_dbg_del <= 6) fprintf(stderr, "[vcam-pin] GetBuffer hr=0x%08lX\n", hr);
#endif
  if (FAILED(hr) || !sample) return hr;

  const uint32_t out_bytes =
      wants_yuy2_ ? width * height * 2 : width * height * 3 / 2;
  if (sample->GetSize() < static_cast<long>(out_bytes)) {
    sample->Release();
    return VFW_E_BUFFER_OVERFLOW;
  }

  BYTE* buf = nullptr;
  hr = sample->GetPointer(&buf);
  if (FAILED(hr)) {
    sample->Release();
    return hr;
  }
  if (wants_yuy2_) {
    Nv12ToYuy2(nv12, buf, width, height);
  } else {
    memcpy(buf, nv12, out_bytes);
  }
  sample->SetActualDataLength(static_cast<long>(out_bytes));

  REFERENCE_TIME rt = Now100ns() - owner_->StartTime();
  if (rt < 0) rt = 0;
  const uint32_t fps = fps_ ? fps_ : 30;
  const REFERENCE_TIME duration = 10000000 / fps;
  REFERENCE_TIME rt_end = rt + duration;
  sample->SetTime(&rt, &rt_end);
  sample->SetSyncPoint(TRUE);
  sample->SetDiscontinuity(FALSE);

  hr = mem_input_->Receive(sample);
  sample->Release();
  return hr;
}

// ================================================================== enumerators

VcEnumPins::VcEnumPins(VcSourceFilter* filter) : filter_(filter) {
  filter_->AddRef();
}

HRESULT VcEnumPins::QueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_POINTER;
  if (riid == __uuidof(IUnknown) || riid == __uuidof(IEnumPins)) {
    *ppv = static_cast<IEnumPins*>(this);
    AddRef();
    return S_OK;
  }
  *ppv = nullptr;
  return E_NOINTERFACE;
}

ULONG VcEnumPins::AddRef() { return InterlockedIncrement(&ref_count_); }

ULONG VcEnumPins::Release() {
  const LONG r = InterlockedDecrement(&ref_count_);
  if (r == 0) delete this;
  return r;
}

HRESULT VcEnumPins::Next(ULONG cPins, IPin** ppPins, ULONG* pcFetched) {
  if (!ppPins) return E_POINTER;
  ULONG fetched = 0;
  while (fetched < cPins && index_ == 0) {
    IPin* p = static_cast<IPin*>(filter_->Pin());
    if (!p) break;
    p->AddRef();
    ppPins[fetched++] = p;
    index_ = 1;
  }
  if (pcFetched) *pcFetched = fetched;
  return fetched == cPins ? S_OK : S_FALSE;
}

HRESULT VcEnumPins::Skip(ULONG cPins) {
  index_ += cPins;
  return index_ <= 1 ? S_OK : S_FALSE;
}

HRESULT VcEnumPins::Reset() {
  index_ = 0;
  return S_OK;
}

HRESULT VcEnumPins::Clone(IEnumPins** ppEnum) {
  if (!ppEnum) return E_POINTER;
  auto* clone = new (std::nothrow) VcEnumPins(filter_);
  if (!clone) return E_OUTOFMEMORY;
  clone->index_ = index_;
  *ppEnum = clone;
  return S_OK;
}

VcEnumMediaTypes::VcEnumMediaTypes(VcOutputPin* pin, ULONG index) : pin_(pin), index_(index) {
  pin_->AddRef();
}

HRESULT VcEnumMediaTypes::QueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_POINTER;
  if (riid == __uuidof(IUnknown) || riid == __uuidof(IEnumMediaTypes)) {
    *ppv = static_cast<IEnumMediaTypes*>(this);
    AddRef();
    return S_OK;
  }
  *ppv = nullptr;
  return E_NOINTERFACE;
}

ULONG VcEnumMediaTypes::AddRef() { return InterlockedIncrement(&ref_count_); }

ULONG VcEnumMediaTypes::Release() {
  const LONG r = InterlockedDecrement(&ref_count_);
  if (r == 0) delete this;
  return r;
}

HRESULT VcEnumMediaTypes::Next(ULONG cMediaTypes, AM_MEDIA_TYPE** ppMediaTypes,
                               ULONG* pcFetched) {
  if (!ppMediaTypes) return E_POINTER;
  ULONG fetched = 0;
  while (fetched < cMediaTypes && index_ < kMediaTypeCount) {
    const FormatEntry& f = kFormats[index_ / 2];
    const bool yuy2 = (index_ % 2) == 1;
    AM_MEDIA_TYPE* mt = nullptr;
    if (FAILED(VcOutputPin::BuildMediaType(yuy2, f.w, f.h, f.fps, &mt))) break;
    ppMediaTypes[fetched++] = mt;
    ++index_;
  }
  if (pcFetched) *pcFetched = fetched;
  return fetched == cMediaTypes ? S_OK : S_FALSE;
}

HRESULT VcEnumMediaTypes::Skip(ULONG cMediaTypes) {
  index_ += cMediaTypes;
  return index_ < kMediaTypeCount ? S_OK : S_FALSE;
}

HRESULT VcEnumMediaTypes::Reset() {
  index_ = 0;
  return S_OK;
}

HRESULT VcEnumMediaTypes::Clone(IEnumMediaTypes** ppEnum) {
  if (!ppEnum) return E_POINTER;
  auto* clone = new (std::nothrow) VcEnumMediaTypes(pin_, index_);
  if (!clone) return E_OUTOFMEMORY;
  *ppEnum = clone;
  return S_OK;
}

// ================================================================== worker thread

VcWorkerThread::VcWorkerThread(VcOutputPin* pin) : pin_(pin) {
  stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

VcWorkerThread::~VcWorkerThread() {
  Stop();
  if (stop_event_) CloseHandle(stop_event_);
}

bool VcWorkerThread::Start() {
  if (thread_) return true;
  if (!stop_event_) return false;
  ResetEvent(stop_event_);
  running_ = 1;
  thread_ = CreateThread(nullptr, 0, ThreadProc, this, 0, nullptr);
  if (!thread_) {
    running_ = 0;
    return false;
  }
  return true;
}

void VcWorkerThread::Stop() {
  if (!thread_) return;
  running_ = 0;
  SetEvent(stop_event_);
  WaitForSingleObject(thread_, 5000);
  CloseHandle(thread_);
  thread_ = nullptr;
}

DWORD WINAPI VcWorkerThread::ThreadProc(void* param) {
  static_cast<VcWorkerThread*>(param)->RunLoop();
  return 0;
}

void VcWorkerThread::RunLoop() {
#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-worker] loop enter\n");
#endif
  FrameConsumer consumer;
  std::vector<uint8_t> frame;
  std::vector<uint8_t> placeholder_cache;
  uint32_t frame_w = 0, frame_h = 0;
  uint32_t deliver_w = 0, deliver_h = 0;
  uint32_t last_deliver_w = 0, last_deliver_h = 0;
  DWORD last_placeholder_render_ms = 0;
  bool placeholder_valid = false;

  while (running_) {
#ifdef QTW_VC_DEBUG
    static int s_dbg_iter = 0;
    if (++s_dbg_iter <= 12) fprintf(stderr, "[vcam-worker] iter %d w=%u h=%u\n", s_dbg_iter,
                                    deliver_w, deliver_h);
#endif
    deliver_w = pin_->Width();
    deliver_h = pin_->Height();

    if (deliver_w == 0 || deliver_h == 0) {
      Sleep(30);  // nothing negotiated yet
      continue;
    }
    if (deliver_w != last_deliver_w || deliver_h != last_deliver_h) {
      frame.resize(static_cast<size_t>(deliver_w) * deliver_h * 3 / 2);
      placeholder_cache.resize(frame.size());
      placeholder_valid = false;
      last_deliver_w = deliver_w;
      last_deliver_h = deliver_h;
#ifdef QTW_VC_DEBUG
      fprintf(stderr, "[vcam-worker] resized to %u\n", deliver_w);
#endif
    }

    uint64_t ts_us = 0;
    uint32_t vseq = 0, flags = 0;
    bool got_live = false;
    if (consumer.Attached() || consumer.Attach()) {
      got_live = consumer.GetLatest(20, frame.data(), &ts_us, &vseq, &flags);
      if (got_live) {
        frame_w = consumer.Width();
        frame_h = consumer.Height();
      }
    }
#ifdef QTW_VC_DEBUG
    if (s_dbg_iter <= 12) fprintf(stderr, "[vcam-worker] got_live=%d\n", got_live ? 1 : 0);
#endif

    if (frame_w != deliver_w || frame_h != deliver_h) got_live = false;

    const DWORD now = GetTickCount();
    if (!got_live && (!placeholder_valid || now - last_placeholder_render_ms > 1000)) {
      RenderPlaceholder(placeholder_cache.data(), deliver_w, deliver_h);
      last_placeholder_render_ms = now;
      placeholder_valid = true;
#ifdef QTW_VC_DEBUG
      if (s_dbg_iter <= 12) fprintf(stderr, "[vcam-worker] placeholder rendered\n");
#endif
    }

    const uint8_t* payload = got_live ? frame.data() : placeholder_cache.data();

    // Deliver at the negotiated frame rate.
    const DWORD fps = pin_->Fps() ? pin_->Fps() : 30;
    const DWORD frame_interval = 1000 / fps;
    const DWORD elapsed = now - last_frame_ms_;
    if (elapsed < frame_interval) Sleep(frame_interval - elapsed);
    last_frame_ms_ = GetTickCount();

#ifdef QTW_VC_DEBUG
    if (s_dbg_iter <= 12) fprintf(stderr, "[vcam-worker] delivering\n");
#endif
    pin_->DeliverSample(payload, deliver_w, deliver_h, ts_us, !got_live);
  }
}

void VcWorkerThread::RenderPlaceholder(uint8_t* nv12, uint32_t w, uint32_t h) {
#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-worker] placeholder enter w=%u h=%u\n", w, h);
#endif
  BITMAPINFO bmi{};
  bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bmi.bmiHeader.biWidth = static_cast<LONG>(w);
  bmi.bmiHeader.biHeight = -static_cast<LONG>(h);
  bmi.bmiHeader.biPlanes = 1;
  bmi.bmiHeader.biBitCount = 32;
  bmi.bmiHeader.biCompression = BI_RGB;

  uint8_t* rgb = nullptr;
  HDC mem_dc = CreateCompatibleDC(nullptr);
  HBITMAP bmp = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS,
                                 reinterpret_cast<void**>(&rgb), nullptr, 0);
  if (!mem_dc || !bmp || !rgb) {
    if (bmp) DeleteObject(bmp);
    if (mem_dc) DeleteDC(mem_dc);
    memset(nv12, 96, static_cast<size_t>(w) * h);
    memset(nv12 + static_cast<size_t>(w) * h, 128, static_cast<size_t>(w) * h / 2);
    return;
  }
  HGDIOBJ old = SelectObject(mem_dc, bmp);
  HBRUSH bg = CreateSolidBrush(RGB(20, 22, 30));
  RECT rc = {0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
  FillRect(mem_dc, &rc, bg);
  DeleteObject(bg);
  SetTextColor(mem_dc, RGB(235, 238, 245));
  SetBkMode(mem_dc, TRANSPARENT);
  HFONT font = CreateFontW(-static_cast<LONG>(h / 12), 0, 0, 0, FW_SEMIBOLD, FALSE,
                           FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                           L"Segoe UI");
  HGDIOBJ old_font = SelectObject(mem_dc, font);
#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-worker] drawing text\n");
#endif
  const wchar_t* line1 = L"qtitpcwebcam";
  const wchar_t* line2 = L"Waiting for device";
  RECT r1 = rc;
  r1.top = static_cast<LONG>(h) / 2 - static_cast<LONG>(h) / 8;
  r1.bottom = r1.top + static_cast<LONG>(h) / 8;
  DrawTextW(mem_dc, line1, -1, &r1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  RECT r2 = rc;
  r2.top = static_cast<LONG>(h) / 2 + static_cast<LONG>(h) / 10;
  r2.bottom = r2.top + static_cast<LONG>(h) / 8;
  DrawTextW(mem_dc, line2, -1, &r2, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
#ifdef QTW_VC_DEBUG
  fprintf(stderr, "[vcam-worker] text drawn, converting\n");
#endif
  SelectObject(mem_dc, old_font);
  SelectObject(mem_dc, old);
  DeleteObject(font);

  // RGB -> NV12 (BT.601). Must run BEFORE DeleteObject(bmp): the DIB section
  // memory that `rgb` points into is freed with the bitmap.
  const size_t y_size = static_cast<size_t>(w) * h;
  for (uint32_t y = 0; y < h; ++y) {
    const uint8_t* row = rgb + static_cast<size_t>(y) * w * 4;
    uint8_t* yrow = nv12 + static_cast<size_t>(y) * w;
    for (uint32_t x = 0; x < w; ++x) {
      const int r_ = row[4 * x + 0], g_ = row[4 * x + 1], b_ = row[4 * x + 2];
      int yy = (77 * r_ + 150 * g_ + 29 * b_) >> 8;
      yrow[x] = static_cast<uint8_t>(yy < 16 ? 16 : (yy > 235 ? 235 : yy));
    }
  }
  uint8_t* uv = nv12 + y_size;
  for (uint32_t y = 0; y < h / 2; ++y) {
    const uint8_t* row0 = rgb + static_cast<size_t>(2 * y) * w * 4;
    const uint8_t* row1 = row0 + static_cast<size_t>(w) * 4;
    uint8_t* uvrow = uv + static_cast<size_t>(y) * w;
    for (uint32_t x = 0; x < w / 2; ++x) {
      const int r_ = (row0[8 * x + 0] + row1[8 * x + 0]) >> 1;
      const int g_ = (row0[8 * x + 1] + row1[8 * x + 1]) >> 1;
      const int b_ = (row0[8 * x + 2] + row1[8 * x + 2]) >> 1;
      int u = ((-43 * r_ - 85 * g_ + 128 * b_) >> 8) + 128;
      int v = ((128 * r_ - 107 * g_ - 21 * b_) >> 8) + 128;
      uvrow[2 * x + 0] = static_cast<uint8_t>(u < 0 ? 0 : (u > 255 ? 255 : u));
      uvrow[2 * x + 1] = static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
    }
  }

  DeleteObject(bmp);
  DeleteDC(mem_dc);
}

}  // namespace qtw
