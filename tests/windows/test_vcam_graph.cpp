// qtitpcwebcam — integration test: builds a live DirectShow graph around the
// qtitpcwebcam Virtual Camera (filter -> sample grabber -> null renderer),
// runs it for ~1.5 s and verifies frames are delivered with correct NV12 size.
// Read-only; does not require admin. The Sample Grabber interfaces are
// declared locally because modern Windows SDKs ship without qedit.h.
#include <windows.h>

#include <dshow.h>

#include <cstdio>
#include <vector>

namespace {

constexpr GUID CLSID_qtitpcwebcamFilter = {
    0xb7a3f2c1, 0x8d94, 0x4e52, {0x9a, 0x6b, 0x3c, 0x5d, 0x7e, 0x8f, 0x9a, 0x01}};
constexpr GUID CLSID_SampleGrabber_ = {
    0xc1f400a0, 0x3f08, 0x11d3, {0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37}};
constexpr GUID CLSID_NullRenderer_ = {
    0xc1f400a4, 0x3f08, 0x11d3, {0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37}};
constexpr GUID IID_ISampleGrabber_ = {
    0x6b652fff, 0x11fe, 0x4fce, {0x92, 0xad, 0x02, 0x66, 0xb5, 0xd7, 0xc7, 0x8f}};
constexpr GUID IID_ISampleGrabberCB_ = {
    0x0579154a, 0x2b53, 0x4994, {0xb0, 0xd0, 0xe3, 0xd6, 0xde, 0x6c, 0x66, 0x3f}};

MIDL_INTERFACE("0579154A-2B53-4994-B0D0-E3D6DE6C663F")
ISampleGrabberCB_ : public IUnknown {
 public:
  virtual HRESULT STDMETHODCALLTYPE SampleCB(double, IMediaSample*) = 0;
  virtual HRESULT STDMETHODCALLTYPE BufferCB(double, BYTE*, long) = 0;
};

// Exact vtable order from the original qedit.idl (SetOneShot comes FIRST).
MIDL_INTERFACE("6B652FFF-11FE-4FCE-92AD-0266B5D7C78F")
ISampleGrabber_ : public IUnknown {
 public:
  virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE*) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE*) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long*, long*) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample**) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetCallback(ISampleGrabberCB_*, long) = 0;
};

volatile LONG g_frames = 0;

class GrabCallback : public ISampleGrabberCB_ {
 public:
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_ISampleGrabberCB_) {
      *ppv = static_cast<ISampleGrabberCB_*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&ref_); }
  ULONG STDMETHODCALLTYPE Release() override { return InterlockedDecrement(&ref_); }
  HRESULT STDMETHODCALLTYPE SampleCB(double, IMediaSample*) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE BufferCB(double, BYTE*, long len) override {
    InterlockedIncrement(&g_frames);
    last_len_ = len;
    return S_OK;
  }

  long LastLen() const { return last_len_; }

 private:
  volatile LONG ref_ = 1;
  long last_len_ = 0;
};

void FreeMediaTypeHelper(AM_MEDIA_TYPE* mt) {
  if (!mt) return;
  if (mt->pbFormat) CoTaskMemFree(mt->pbFormat);
  if (mt->pUnk) mt->pUnk->Release();
  CoTaskMemFree(mt);
}

}  // namespace

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  _set_error_mode(_OUT_TO_STDERR);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_FILE);
  _CrtSetReportFile(_CRT_ERROR, _CRTDBG_FILE_STDERR);
  printf("starting graph test\n");
  if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
    printf("CoInitializeEx failed\n");
    return 2;
  }
  printf("COM initialized\n");

  IGraphBuilder* graph = nullptr;
  ICaptureGraphBuilder2* capture = nullptr;
  IBaseFilter* cam = nullptr;
  IBaseFilter* grabber_filter = nullptr;
  IBaseFilter* null_renderer = nullptr;
  HRESULT hr = E_FAIL;

  do {
    hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_IGraphBuilder,
                          reinterpret_cast<void**>(&graph));
    if (FAILED(hr)) {
      printf("FilterGraph create failed hr=0x%08lX\n", hr);
      break;
    }
    printf("graph created\n");
    hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
                          IID_ICaptureGraphBuilder2, reinterpret_cast<void**>(&capture));
    if (FAILED(hr)) {
      printf("CaptureGraphBuilder2 failed hr=0x%08lX\n", hr);
      break;
    }
    capture->SetFiltergraph(graph);

    hr = CoCreateInstance(CLSID_qtitpcwebcamFilter, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IBaseFilter, reinterpret_cast<void**>(&cam));
    if (FAILED(hr)) {
      printf("creating virtual camera filter failed hr=0x%08lX\n", hr);
      break;
    }
    printf("vcam filter created\n");
    hr = CoCreateInstance(CLSID_SampleGrabber_, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                          reinterpret_cast<void**>(&grabber_filter));
    if (FAILED(hr)) {
      printf("SampleGrabber create failed hr=0x%08lX\n", hr);
      break;
    }
    hr = CoCreateInstance(CLSID_NullRenderer_, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                          reinterpret_cast<void**>(&null_renderer));
    if (FAILED(hr)) {
      printf("NullRenderer create failed hr=0x%08lX\n", hr);
      break;
    }
    printf("filters created\n");

    graph->AddFilter(cam, L"qtitpcwebcam Virtual Camera");
    graph->AddFilter(grabber_filter, L"Grabber");
    graph->AddFilter(null_renderer, L"Null Renderer");

    // Force 1280x720 NV12 through IAMStreamConfig.
    IAMStreamConfig* config = nullptr;
    hr = capture->FindInterface(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, cam,
                                IID_IAMStreamConfig, reinterpret_cast<void**>(&config));
    if (FAILED(hr)) {
      printf("FindInterface(IAMStreamConfig) failed hr=0x%08lX\n", hr);
      break;
    }
    int caps_count = 0, caps_size = 0;
    config->GetNumberOfCapabilities(&caps_count, &caps_size);
    printf("stream config caps: %d (size %d)\n", caps_count, caps_size);
    bool set_format = false;
    for (int i = 0; i < caps_count && !set_format; ++i) {
      AM_MEDIA_TYPE* mt = nullptr;
      std::vector<BYTE> scc(caps_size > 0 ? caps_size : 128);
      if (FAILED(config->GetStreamCaps(i, &mt, scc.data()))) continue;
      auto* vih = reinterpret_cast<VIDEOINFOHEADER*>(mt->pbFormat);
      if (mt->subtype == MEDIASUBTYPE_NV12 && vih->bmiHeader.biWidth == 1280 &&
          abs(vih->bmiHeader.biHeight) == 720) {
        hr = config->SetFormat(mt);
        printf("SetFormat 720p NV12 hr=0x%08lX\n", hr);
        set_format = SUCCEEDED(hr);
      }
      FreeMediaTypeHelper(mt);
    }
    config->Release();
    if (!set_format) {
      printf("no 720p NV12 cap accepted\n");
      break;
    }

    hr = capture->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, cam, grabber_filter,
                               null_renderer);
    printf("RenderStream hr=0x%08lX\n", hr);
    if (FAILED(hr)) {
      break;
    }

    ISampleGrabber_* grab = nullptr;
    hr = grabber_filter->QueryInterface(IID_ISampleGrabber_, reinterpret_cast<void**>(&grab));
    printf("grabber QI hr=0x%08lX\n", hr);
    if (FAILED(hr)) break;
    GrabCallback cb;
    grab->SetCallback(&cb, 1);  // BufferCB
    printf("SetCallback ok\n");
    grab->Release();

    IMediaControl* control = nullptr;
    graph->QueryInterface(IID_IMediaControl, reinterpret_cast<void**>(&control));
    printf("calling Run\n");
    hr = control->Run();
    printf("Run hr=0x%08lX\n", hr);
    if (FAILED(hr)) {
      control->Release();
      break;
    }

    Sleep(1500);
    control->Stop();
    control->Release();

    const long frames = g_frames;
    printf("frames delivered in 1.5 s: %ld (last buffer %ld bytes)\n", frames,
           cb.LastLen());

    if (frames >= 30 && cb.LastLen() == 1280 * 720 * 3 / 2) {
      printf("PASS: virtual camera streams 720p NV12 frames\n");
      hr = S_OK;
    } else if (frames > 0) {
      printf("PARTIAL: frames delivered but size/count unexpected\n");
      hr = E_FAIL;
    } else {
      printf("FAIL: no frames delivered\n");
      hr = E_FAIL;
    }
  } while (false);

  if (null_renderer) null_renderer->Release();
  if (grabber_filter) grabber_filter->Release();
  if (cam) cam->Release();
  if (capture) capture->Release();
  if (graph) graph->Release();
  CoUninitialize();
  return SUCCEEDED(hr) ? 0 : 1;
}
