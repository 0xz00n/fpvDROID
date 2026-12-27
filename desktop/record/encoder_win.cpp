// Windows' encoder: Media Foundation's sink writer, which runs a graphics chip's encoder (or Microsoft's own for H.264,
// on the processor) and hands the encoded pictures over; the file is written here (clip_fragments.h), as Windows writes
// fragments of H.264 alone. Its functions are looked up when they are wanted: the N editions of Windows come without
// Media Foundation, and the app must start there all the same.
#include <windows.h>

#include <codecapi.h>
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#include "clip_file.h"
#include "clip_fragments.h"
#include "encoder.h"
#include "log.h"

namespace kp::desk {
namespace {

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

struct Mf {
  decltype(&::MFStartup) startup = nullptr;
  decltype(&::MFShutdown) shutdown = nullptr;
  decltype(&::MFCreateAttributes) attributes = nullptr;
  decltype(&::MFCreateMediaType) media_type = nullptr;
  decltype(&::MFCreateSample) sample = nullptr;
  decltype(&::MFCreateMemoryBuffer) buffer = nullptr;
  decltype(&::MFCreateDXGIDeviceManager) device_manager = nullptr;
  decltype(&::MFCreateSinkWriterFromMediaSink) writer = nullptr;
  decltype(&::MFCreateSampleGrabberSinkActivate) grabber = nullptr;
  bool ok = false;

  static const Mf &get() {
    static const Mf mf;
    return mf;
  }

private:
  Mf() {
    const HMODULE plat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const HMODULE rw = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const HMODULE mf = LoadLibraryExW(L"mf.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!plat || !rw || !mf) return;
    ok = find(plat, "MFStartup", startup) && find(plat, "MFShutdown", shutdown) &&
         find(plat, "MFCreateAttributes", attributes) && find(plat, "MFCreateMediaType", media_type) &&
         find(plat, "MFCreateSample", sample) && find(plat, "MFCreateMemoryBuffer", buffer) &&
         find(plat, "MFCreateDXGIDeviceManager", device_manager) &&
         find(rw, "MFCreateSinkWriterFromMediaSink", writer) &&
         find(mf, "MFCreateSampleGrabberSinkActivate", grabber);
  }
  template <class F>
  static bool find(HMODULE m, const char *name, F &f) {
    f = reinterpret_cast<F>(reinterpret_cast<void *>(GetProcAddress(m, name)));
    return f != nullptr;
  }
};

// The writer's word that the file is whole: finish() waits for it with an end to its patience, which Finalize() by
// itself has not.
class Finished : public IMFSinkWriterCallback {
public:
  Finished() : _event(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
  bool wait(DWORD ms) { return WaitForSingleObject(_event, ms) == WAIT_OBJECT_0; }
  HRESULT result() const { return _hr; }

  STDMETHODIMP QueryInterface(REFIID id, void **out) override {
    if (id != __uuidof(IUnknown) && id != __uuidof(IMFSinkWriterCallback)) {
      *out = nullptr;
      return E_NOINTERFACE;
    }
    *out = static_cast<IMFSinkWriterCallback *>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++_refs; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG left = --_refs;
    if (!left) delete this;
    return left;
  }
  STDMETHODIMP OnFinalize(HRESULT hr) override {
    _hr = hr;
    SetEvent(_event);
    return S_OK;
  }
  STDMETHODIMP OnMarker(DWORD, void *) override { return S_OK; }

private:
  virtual ~Finished() { CloseHandle(_event); }
  std::atomic<ULONG> _refs{1};
  const HANDLE _event;
  std::atomic<HRESULT> _hr{E_PENDING};
};

// Where the encoded pictures come, one after another on Media Foundation's threads: into the clip's file.
class Encoded : public IMFSampleGrabberSinkCallback {
public:
  Encoded(const ClipFormat &f, Codec codec, bool bt709, const std::filesystem::path &path)
      : _rate(f.rate), _file(std::make_unique<ClipFragments>(f, codec, bt709, path)) {}
  // One could not be written, or is not what the file takes
  bool failed() const { return _failed; }
  // The file's end: no picture is taken after it. False: it is not whole.
  bool end() {
    const std::lock_guard l(_m);
    const bool ok = _file && _file->end();
    _file.reset();
    return ok && !_failed;
  }

  STDMETHODIMP QueryInterface(REFIID id, void **out) override {
    if (id != __uuidof(IUnknown) && id != __uuidof(IMFClockStateSink) &&
        id != __uuidof(IMFSampleGrabberSinkCallback)) {
      *out = nullptr;
      return E_NOINTERFACE;
    }
    *out = static_cast<IMFSampleGrabberSinkCallback *>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++_refs; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG left = --_refs;
    if (!left) delete this;
    return left;
  }
  STDMETHODIMP OnProcessSample(REFGUID, DWORD, LONGLONG time, LONGLONG, const BYTE *bytes, DWORD size) override {
    const std::lock_guard l(_m);
    // (time_of() the other way round: the place it had)
    const int64_t n = (time * _rate.num + int64_t(5000000) * _rate.den) / (int64_t(10000000) * _rate.den);
    if (_file && !_failed && !_file->add(bytes, size, n)) _failed = true;
    return S_OK;
  }
  STDMETHODIMP OnSetPresentationClock(IMFPresentationClock *) override { return S_OK; }
  STDMETHODIMP OnShutdown() override { return S_OK; }
  STDMETHODIMP OnClockStart(MFTIME, LONGLONG) override { return S_OK; }
  STDMETHODIMP OnClockStop(MFTIME) override { return S_OK; }
  STDMETHODIMP OnClockPause(MFTIME) override { return S_OK; }
  STDMETHODIMP OnClockRestart(MFTIME) override { return S_OK; }
  STDMETHODIMP OnClockSetRate(MFTIME, float) override { return S_OK; }

private:
  virtual ~Encoded() = default;
  std::atomic<ULONG> _refs{1};
  const ClipRate _rate;
  std::mutex _m;
  std::unique_ptr<ClipFragments> _file;  // none: it has ended
  std::atomic<bool> _failed{false};
};

class MfEncoder : public Encoder {
public:
  explicit MfEncoder(EncoderKind kind) : _hardware(kind != EncoderKind::Processor), _codec(codec_of(kind)) {}
  ~MfEncoder() override {
    _held.Reset();
    let_go();
    _finished.Reset();
    if (_started) _mf.shutdown();
    if (_com) CoUninitialize();
  }

  bool open(const ClipFormat &f, const std::string &path) override {
    if (!_mf.ok) return no("Media Foundation is not on this computer", E_NOTIMPL);
    _format = f;
    _com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    HRESULT hr = _mf.startup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) return no("Media Foundation did not start", hr);
    _started = true;
    if (!_hardware) return begin(path, nullptr);
    // One graphics chip at a time, the one that had an encoder last time first. Left to look for one itself, the writer
    // tries every encoder there is without the chip it belongs to: MEASURED with an NVIDIA card beside a Ryzen's
    // graphics, 2 to 4 s to open, 0.4 so.
    static std::atomic<int64_t> chosen{0};
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return no("the list of graphics chips", hr);
    for (const bool known : {true, false}) {
      ComPtr<IDXGIAdapter1> chip;
      for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &chip)); i++) {
        DXGI_ADAPTER_DESC1 d{};
        chip->GetDesc1(&d);
        const int64_t id = int64_t(d.AdapterLuid.HighPart) << 32 | d.AdapterLuid.LowPart;
        if ((id == chosen.load()) != known || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        _bt709 = d.VendorId != kNvidia;
        if (begin(path, chip.Get())) {
          chosen.store(id);
          return true;
        }
        let_go();
      }
    }
    return false;
  }

  bool frame(const uint8_t *nv12, int64_t n) override {
    if (_failed) return false;
    const DWORD bytes = static_cast<DWORD>(_format.bytes());
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    BYTE *to = nullptr;
    HRESULT hr = _mf.buffer(bytes, &buffer);
    if (SUCCEEDED(hr)) hr = buffer->Lock(&to, nullptr, nullptr);
    if (SUCCEEDED(hr)) {
      std::memcpy(to, nv12, bytes);
      buffer->Unlock();
      buffer->SetCurrentLength(bytes);
      hr = _mf.sample(&sample);
    }
    if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
    if (FAILED(hr)) return failed("a picture's memory", hr);
    // The picture before stands until this one: only now is it known for how long.
    if (_held && !hand_over(n)) return false;
    _held = sample;
    _held_n = n;
    return keeps_up();
  }

  bool finish() override {
    if (_failed) return false;
    if (_held && !hand_over(_held_n + 1)) return false;
    HRESULT hr = _writer->Finalize();
    if (SUCCEEDED(hr)) hr = _finished->wait(kFinishMs) ? _finished->result() : MF_E_TIMEOUT_;
    if (FAILED(hr)) return failed("the end of the file", hr);
    if (!_encoded->end()) return failed("the clip's file", E_FAIL);
    return true;
  }

  std::string name() const override { return _name; }
  bool bt709() const override { return _bt709; }

private:
  // MEASURED 2026-12-25: told that a clip's colours are BT.601's, an NVIDIA chip's encoder leaves them to the MP4,
  // which says so, and an AMD chip's writes "unspecified" into the pictures' own stream, which players go by first:
  // they then take 720 lines for BT.709's. That one it writes, so it has its pictures in that; and so have the chips
  // not tried (Intel's, Qualcomm's), as every encoder knows it. (In H.265 both say in the stream what they are told,
  // 2026-12-26.)
  static constexpr UINT kNvidia = 0x10DE;
  static constexpr DWORD kFinishMs = 30000;  // (a slow disk has much of a clip still to write)
  static constexpr UINT64 kAhead = 24;       // pictures the encoder may be behind before frame() waits for it
  static constexpr HRESULT MF_E_TIMEOUT_ = HRESULT_FROM_WIN32(ERROR_TIMEOUT);

  UINT32 key_every() const { return static_cast<UINT32>(_format.rate.hz() * kKeyFrameSeconds + 0.5); }
  LONGLONG time_of(int64_t n) const {  // in 100 ns
    return (n * _format.rate.den * 10000000 + _format.rate.num / 2) / _format.rate.num;
  }

  void describe(IMFMediaType &t, const GUID &kind) const {
    t.SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t.SetGUID(MF_MT_SUBTYPE, kind);
    MFSetAttributeSize(&t, MF_MT_FRAME_SIZE, _format.width, _format.height);
    MFSetAttributeRatio(&t, MF_MT_FRAME_RATE, _format.rate.num, _format.rate.den);
    MFSetAttributeRatio(&t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    t.SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    t.SetUINT32(MF_MT_VIDEO_PRIMARIES, _bt709 ? MFVideoPrimaries_BT709 : MFVideoPrimaries_BT470_2_SysBG);
    t.SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);  // (the same curve as smpte170m's)
    t.SetUINT32(MF_MT_YUV_MATRIX, _bt709 ? MFVideoTransferMatrix_BT709 : MFVideoTransferMatrix_BT601);
    t.SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
  }

  // The writer and what it writes to. (A clip that was not finished keeps the pictures that had come by then.)
  void let_go() {
    _writer.Reset();
    if (_sink) _sink->Shutdown();
    _sink.Reset();
    if (_encoded) _encoded->end();
    _encoded.Reset();
  }

  // The writer on the file, with the encoder of that graphics chip (null: Microsoft's own).
  bool begin(const std::string &path, IDXGIAdapter1 *chip) {
    HRESULT hr;
    const bool h265 = _codec == Codec::H265;
    ComPtr<IMFMediaType> out, in;
    if (FAILED(hr = _mf.media_type(&out)) || FAILED(hr = _mf.media_type(&in))) return no("media types", hr);
    describe(*out.Get(), h265 ? MFVideoFormat_HEVC : MFVideoFormat_H264);
    out->SetUINT32(MF_MT_AVG_BITRATE, _format.bitrate_bps);
    out->SetUINT32(MF_MT_MPEG2_PROFILE,
                   h265 ? UINT32(eAVEncH265VProfile_Main_420_8) : UINT32(eAVEncH264VProfile_High));
    out->SetUINT32(MF_MT_MAX_KEYFRAME_SPACING, key_every());
    describe(*in.Get(), MFVideoFormat_NV12);
    in->SetUINT32(MF_MT_DEFAULT_STRIDE, _format.width);
    in->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    in->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    in->SetUINT32(MF_MT_SAMPLE_SIZE, static_cast<UINT32>(_format.bytes()));

    ComPtr<IMFAttributes> how;
    if (FAILED(hr = _mf.attributes(&how, 5))) return no("attributes", hr);
    how->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, _hardware);
    how->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);  // (frame() waits itself, and not for ever)
    _finished.Attach(new Finished);
    how->SetUnknown(MF_SINK_WRITER_ASYNC_CALLBACK, _finished.Get());
    if (chip) {
      ComPtr<ID3D11Device> device;
      ComPtr<ID3D10Multithread> shared;
      ComPtr<IMFDXGIDeviceManager> manager;
      UINT token = 0;
      if (FAILED(hr = D3D11CreateDevice(chip, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                        nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)) ||
          FAILED(hr = device.As(&shared)) || FAILED(hr = _mf.device_manager(&token, &manager)))
        return no("a graphics chip without video", hr);
      shared->SetMultithreadProtected(TRUE);
      if (FAILED(hr = manager->ResetDevice(device.Get(), token))) return no("the graphics chip", hr);
      how->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, manager.Get());
    }
    ComPtr<IMFActivate> grabber;
    _encoded.Attach(new Encoded(_format, _codec, _bt709, path.empty() ? std::filesystem::path() : path_of(path)));
    if (FAILED(hr = _mf.grabber(out.Get(), _encoded.Get(), &grabber)) ||
        FAILED(hr = grabber->SetUINT32(MF_SAMPLEGRABBERSINK_IGNORE_CLOCK, TRUE)) ||  // (as fast as they come)
        FAILED(hr = grabber->ActivateObject(IID_PPV_ARGS(&_sink))))
      return no("what takes the pictures", hr);
    if (FAILED(hr = _mf.writer(_sink.Get(), how.Get(), &_writer))) return no("the writer", hr);
    // The rate held on average, with room above it for a second that needs more
    ComPtr<IMFAttributes> control;
    if (FAILED(hr = _mf.attributes(&control, 5))) return no("attributes", hr);
    control->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR);
    control->SetUINT32(CODECAPI_AVEncCommonMeanBitRate, _format.bitrate_bps);
    control->SetUINT32(CODECAPI_AVEncCommonMaxBitRate, _format.bitrate_bps / 2 * 3);
    control->SetUINT32(CODECAPI_AVEncMPVGOPSize, key_every());
    control->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
    if (FAILED(hr = _writer->SetInputMediaType(_stream, in.Get(), control.Get())) &&
        FAILED(hr = _writer->SetInputMediaType(_stream, in.Get(), nullptr)))  // (an encoder that knows none of those)
      return no("the encoder", hr);
    if (!look_who()) return no("the writer took the processor's encoder", MF_E_TOPO_CODEC_NOT_FOUND);
    if (FAILED(hr = _writer->BeginWriting())) return no("the encoder's start", hr);
    return true;
  }

  // Which encoder the writer took. False: a hardware one was asked for, and it is none.
  bool look_who() {
    const std::string codec = std::string(name_of(_codec)) + ", ";
    _name = codec + "software";
    ComPtr<IMFSinkWriterEx> ex;
    if (FAILED(_writer.As(&ex))) return !_hardware;
    for (DWORD i = 0;; i++) {
      ComPtr<IMFTransform> t;
      ComPtr<IMFAttributes> a;
      GUID category;
      if (FAILED(ex->GetTransformForStream(_stream, i, &category, &t))) return !_hardware;
      if (category != MFT_CATEGORY_VIDEO_ENCODER || FAILED(t->GetAttributes(&a))) continue;
      UINT32 length = 0;
      if (FAILED(a->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &length))) return !_hardware;
      WCHAR vendor[64]{}, title[256]{};
      a->GetString(MFT_ENUM_HARDWARE_VENDOR_ID_Attribute, vendor, 64, nullptr);
      a->GetString(MFT_FRIENDLY_NAME_Attribute, title, 256, nullptr);
      const std::wstring who = std::wstring(vendor) + L" " + title;
      const auto has = [&](const wchar_t *w) { return who.find(w) != std::wstring::npos; };
      _name = codec + (has(L"VEN_10DE") || has(L"NVIDIA")                             ? "NVIDIA"
                                    : has(L"VEN_1002") || has(L"VEN_1022") || has(L"AMD")          ? "AMD"
                                    : has(L"VEN_8086") || has(L"Intel")                            ? "Intel"
                                    : has(L"VEN_QCOM") || has(L"VEN_4D4F4351") || has(L"Qualcomm") ? "Qualcomm"
                                                                                                   : "hardware");
      return true;
    }
  }

  bool hand_over(int64_t until) {
    _held->SetSampleTime(time_of(_held_n));
    _held->SetSampleDuration(time_of(until) - time_of(_held_n));
    const HRESULT hr = _writer->WriteSample(_stream, _held.Get());
    _held.Reset();
    return SUCCEEDED(hr) || failed("a picture", hr);
  }

  // Waits while the encoder is more than kAhead pictures behind; false when it stands still.
  bool keeps_up() {
    if (_encoded->failed()) return failed("the clip's file", E_FAIL);
    UINT64 done = 0;
    for (auto since = Clock::now();; std::this_thread::sleep_for(std::chrono::milliseconds(2))) {
      MF_SINK_WRITER_STATISTICS s{};
      s.cb = sizeof s;
      const HRESULT hr = _writer->GetStatistics(_stream, &s);
      if (FAILED(hr)) return failed("the encoder", hr);
      if (s.qwNumSamplesReceived <= s.qwNumSamplesEncoded + kAhead) return true;
      if (s.qwNumSamplesEncoded != done) done = s.qwNumSamplesEncoded, since = Clock::now();
      if (Clock::now() - since > std::chrono::duration<double>(kEncoderStuckSeconds))
        return failed("the encoder stands still", MF_E_TIMEOUT_);
    }
  }

  bool no(const char *what, HRESULT hr) const {
    KP_LOGW("DVR: Media Foundation, %s%s, %s: %08lx", name_of(_codec), _hardware ? "" : " software", what,
            static_cast<unsigned long>(hr));
    return false;
  }
  bool failed(const char *what, HRESULT hr) {
    _failed = true;
    return no(what, hr);
  }

  const Mf &_mf = Mf::get();
  const bool _hardware;
  const Codec _codec;
  bool _com = false, _started = false, _failed = false, _bt709 = false;
  ClipFormat _format;
  std::string _name;
  ComPtr<Finished> _finished;
  ComPtr<IMFSinkWriter> _writer;
  ComPtr<IMFMediaSink> _sink;  // what hands the encoded pictures over, and where they go
  ComPtr<Encoded> _encoded;
  static constexpr DWORD _stream = 0;  // (the one that what takes the pictures has)
  ComPtr<IMFSample> _held;  // the newest picture, not handed over yet
  int64_t _held_n = 0;
};

}  // namespace

std::unique_ptr<Encoder> make_encoder(EncoderKind kind) { return std::make_unique<MfEncoder>(kind); }

}  // namespace kp::desk
