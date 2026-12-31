#ifndef NOMINMAX
#define NOMINMAX
#endif
#pragma comment(lib, "mfuuid.lib")

#include "Renderer/Diagnostics.h"
#include "Renderer/StatisticsKey.h"
#include "Settings/ContentProfiles.h"
#include "Settings/Settings.h"
#include "Settings/SettingsChoices.h"
#include "UI/LegacyPropertyPages.h"

#ifdef _WIN32
#include <Windows.h>
#include <commctrl.h>
#include <d3d11.h>
#include <d3d9.h>
#include <evr9.h>
#include <initguid.h>
#include <wrl/client.h>
#endif

#include "DirectShow/external/BaseClasses/streams.h"

#ifdef _WIN32
#include <dvdmedia.h>
#endif

#include "DirectShow/Include/FilterInterfaces.h"
#include "DirectShow/Include/ID3DVideoMemoryConfiguration.h"
#include "DirectShow/Include/IMediaSideData.h"
#include "DirectShow/Include/ISubRender11.h"
#include "DirectShow/Include/SubRenderIntf.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string_view>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;

// The former MPCVR-compatible class must stay unregistered after the packages were unified.
static constexpr CLSID CLSID_MPCCompatible{
    0x71f080aa, 0x8661, 0x4093, {0xb1, 0x5e, 0x4f, 0x69, 0x03, 0xe7, 0x7d, 0x0a}};
HINSTANCE g_hInst{nullptr};

static void Check(const HRESULT hr, const char* const text)
{
    if (FAILED(hr))
    {
        std::printf("FAIL %s %08lX\n", text, static_cast<unsigned long>(hr));
        std::exit(1);
    }
}

static bool hardware{false};
static bool measureTest{false};
static bool startupTest{false};
static bool mpcbeOwnerTest{false};

// MPC-BE's allocator presenter aggregates the renderer and forwards interface
// requests to its non-delegating IUnknown. Exercise that ownership as well as
// its early put_Owner call, rather than testing only an unaggregated filter.
class TestPresenter final : public IUnknown
{
    std::atomic<ULONG> refs{1U};
    ComPtr<IUnknown> inner;

  public:
    [[nodiscard]] HRESULT Initialize(IClassFactory* const factory)
    {
        return factory->CreateInstance(this, IID_PPV_ARGS(&inner));
    }

    STDMETHODIMP QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if (id == IID_IUnknown)
        {
            *out = static_cast<IUnknown*>(this);
            AddRef();
            return S_OK;
        }
        return inner ? inner->QueryInterface(id, out) : E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++refs;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG remaining{--refs};
        if (!remaining)
        {
            delete this;
        }
        return remaining;
    }
};

static bool interlacedTest{false}, bottomFirst{false}, weaveTest{false}, eosTest{false}, yadifTest{false},
    forceBffTest{false}, motionTest{false}, sharpenTest{false};
// Broadcast TV (issue 24): the decoder's per-picture flags change while
// playing. 1 = alternate woven and field pictures, 2 = alternate field order.
static int mixedFields{0};
static std::atomic<bool> unevenDurations{false};
static bool flushRaceTest{false}, rtxTest{false}, rtxHdrTest{false};
static bool frameStepTest{false};
// A decoder that is fast enough on average but takes 250 ms longer for every
// sixtieth picture (copy-back stalls). --small-queues: the buffering before
// the CPU and GPU Queues existed, for comparison.
static bool hiccupTest{false}, smallQueues{false}, queueChangeTest{false};
// Screen recordings (issue 54): unchanged pictures are left out, so frames
// arrive seconds apart. The pattern source sends two frames while playing,
// then one every SparseFrame.
static bool sparseTest{false};
// One picture, then nothing for seconds: a still DVD menu (issue 105).
static bool stillTest{false};
// The source also plays the DVD Navigator: title, menu, title (issue 105).
static bool dvdTest{false};
static std::atomic<DVD_DOMAIN> dvdDomain{DVD_DOMAIN_Title};
static std::atomic<unsigned> dvdPictures{0U};
static bool profileKeyTest{false};
static bool controlTest{false}; // the control channel for remote apps
static std::string controlReply;
static bool hdrSourceTest{false}; // the test video is HDR (PQ) instead of SDR
constexpr REFERENCE_TIME SparseFrame{80000000};
static std::atomic<bool> blockSampleTime{false};
static HANDLE sampleTimeEntered{nullptr}, sampleTimeRelease{nullptr};
static DXGI_FORMAT textureFormat{DXGI_FORMAT_P010};
static UINT textureBind{D3D11_BIND_DECODER};
static std::atomic<HRESULT> sourceFailure{S_OK};

[[nodiscard]] static DWORD FourCC()
{
    return textureFormat == DXGI_FORMAT_NV12   ? MAKEFOURCC('N', 'V', '1', '2')
           : textureFormat == DXGI_FORMAT_P016 ? MAKEFOURCC('P', '0', '1', '6')
                                               : MAKEFOURCC('P', '0', '1', '0');
}

[[nodiscard]] static long SampleBytes()
{
    return 64 * 64 * 3 / (textureFormat == DXGI_FORMAT_NV12 ? 2 : 1);
}

class TextureSample final : public IMediaSample, public IMediaSampleD3D11
{
    std::atomic<ULONG> refs{1U};
    ComPtr<IMediaSample> sample;
    ComPtr<ID3D11Texture2D> texture;

  public:
    TextureSample(IMediaSample* const source, ID3D11Texture2D* const tex) : sample{source}, texture{tex} {}

    STDMETHODIMP QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if ((id == IID_IUnknown) || (id == IID_IMediaSample))
        {
            *out = static_cast<IMediaSample*>(this);
        }
        else if (id == __uuidof(IMediaSampleD3D11))
        {
            *out = static_cast<IMediaSampleD3D11*>(this);
        }
        else if ((id == __uuidof(IMediaSideData)) || (id == IID_IMediaSample2))
        {
            return sample->QueryInterface(id, out);
        }
        else
        {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++refs;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG n{--refs};
        if (!n)
        {
            delete this;
        }
        return n;
    }

    STDMETHODIMP GetD3D11Texture(const int view, ID3D11Texture2D** out, UINT* slice) override
    {
        if (!out || !slice)
        {
            return E_POINTER;
        }
        if (view)
        {
            return E_INVALIDARG;
        }
        *out = texture.Get();
        (*out)->AddRef();
        *slice = 1U;
        return S_OK;
    }

    void ReplaceTexture(ID3D11Texture2D* const next)
    {
        texture = next;
    }

    STDMETHODIMP GetPointer(BYTE** p) override
    {
        return sample->GetPointer(p);
    }

    STDMETHODIMP_(long) GetSize() override
    {
        return sample->GetSize();
    }

    STDMETHODIMP GetTime(REFERENCE_TIME* const a, REFERENCE_TIME* const b) override
    {
        if (blockSampleTime.exchange(false))
        {
            ::SetEvent(sampleTimeEntered);
            if (::WaitForSingleObject(sampleTimeRelease, 5000) != WAIT_OBJECT_0)
            {
                return E_FAIL;
            }
        }
        return sample->GetTime(a, b);
    }

    STDMETHODIMP SetTime(REFERENCE_TIME* const a, REFERENCE_TIME* const b) override
    {
        return sample->SetTime(a, b);
    }

    STDMETHODIMP IsSyncPoint() override
    {
        return sample->IsSyncPoint();
    }

    STDMETHODIMP SetSyncPoint(const BOOL b) override
    {
        return sample->SetSyncPoint(b);
    }

    STDMETHODIMP IsPreroll() override
    {
        return sample->IsPreroll();
    }

    STDMETHODIMP SetPreroll(const BOOL b) override
    {
        return sample->SetPreroll(b);
    }

    STDMETHODIMP_(long) GetActualDataLength() override
    {
        return sample->GetActualDataLength();
    }

    STDMETHODIMP SetActualDataLength(const long n) override
    {
        return sample->SetActualDataLength(n);
    }

    STDMETHODIMP GetMediaType(AM_MEDIA_TYPE** mt) override
    {
        return sample->GetMediaType(mt);
    }

    STDMETHODIMP SetMediaType(AM_MEDIA_TYPE* const mt) override
    {
        return sample->SetMediaType(mt);
    }

    STDMETHODIMP IsDiscontinuity() override
    {
        return sample->IsDiscontinuity();
    }

    STDMETHODIMP SetDiscontinuity(const BOOL b) override
    {
        return sample->SetDiscontinuity(b);
    }

    STDMETHODIMP GetMediaTime(LONGLONG* const a, LONGLONG* const b) override
    {
        return sample->GetMediaTime(a, b);
    }

    STDMETHODIMP SetMediaTime(LONGLONG* const a, LONGLONG* const b) override
    {
        return sample->SetMediaTime(a, b);
    }
};

// Behaves like XySubFilter: delivers inside RequestFrame, positions bitmaps
// for the consumer's videoOutputRect and sends premultiplied BGRA pixels.
class FakeSubFrame final : public ISubRenderFrame
{
    std::atomic<ULONG> refs{1U};
    RECT output;
    std::vector<BYTE> pixels;

  public:
    explicit FakeSubFrame(const RECT rect) : output{rect}
    {
        const int w{static_cast<int>(rect.right - rect.left) / 2}, h{static_cast<int>(rect.bottom - rect.top) / 2};
        pixels.resize(static_cast<std::size_t>(w) * h * 4U);
        for (std::size_t i{0U}; i < pixels.size(); i += 4U)
        {
            pixels[i + 2U] = 255U; // red
            pixels[i + 3U] = 255U;
        }
    }

    STDMETHODIMP QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if ((id != IID_IUnknown) && (id != __uuidof(ISubRenderFrame)))
        {
            return E_NOINTERFACE;
        }
        *out = static_cast<ISubRenderFrame*>(this);
        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++refs;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG n{--refs};
        if (!n)
        {
            delete this;
        }
        return n;
    }

    STDMETHODIMP GetOutputRect(RECT* rect) noexcept override
    {
        *rect = output;
        return S_OK;
    }

    STDMETHODIMP GetClipRect(RECT* rect) noexcept override
    {
        *rect = output;
        return S_OK;
    }

    STDMETHODIMP GetBitmapCount(int* count) noexcept override
    {
        *count = 1;
        return S_OK;
    }

    STDMETHODIMP GetBitmap([[maybe_unused]] const int index,
                           ULONGLONG* id,
                           POINT* position,
                           SIZE* size,
                           LPCVOID* data,
                           int* pitch) noexcept override
    {
        const int w{static_cast<int>(output.right - output.left) / 2},
            h{static_cast<int>(output.bottom - output.top) / 2};
        *id = 1U;
        *position = {output.left + w / 2, output.top + h / 2};
        *size = {w, h};
        *data = pixels.data();
        *pitch = w * 4;
        return S_OK;
    }
};

class FakeSubProvider final : public ISubRenderProvider
{
    std::atomic<ULONG> refs{1U};

  public:
    ISubRenderConsumer* consumer{nullptr};
    bool empty{false};
    unsigned requests{0U};

    STDMETHODIMP QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if ((id != IID_IUnknown) && (id != __uuidof(ISubRenderOptions)) && (id != __uuidof(ISubRenderProvider)))
        {
            return E_NOINTERFACE;
        }
        *out = static_cast<ISubRenderProvider*>(this);
        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++refs;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG n{--refs};
        if (!n)
        {
            delete this;
        }
        return n;
    }

    STDMETHODIMP
    RequestFrame(const REFERENCE_TIME start, const REFERENCE_TIME stop, const LPVOID context) noexcept override
    try
    {
        ++requests;
        RECT video{};
        if (FAILED(consumer->GetRect("videoOutputRect", &video)))
        {
            return E_FAIL;
        }
        if (empty)
        {
            return consumer->DeliverFrame(start, stop, context, nullptr);
        }
        ComPtr<FakeSubFrame> frame;
        frame.Attach(new FakeSubFrame(video));
        return consumer->DeliverFrame(start, stop, context, frame.Get());
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    STDMETHODIMP Disconnect() noexcept override
    {
        return S_OK;
    }

    STDMETHODIMP GetBool([[maybe_unused]] const LPCSTR field, [[maybe_unused]] bool* const value) noexcept override
    {
        return E_INVALIDARG;
    }

    STDMETHODIMP GetInt([[maybe_unused]] const LPCSTR field, [[maybe_unused]] int* const value) noexcept override
    {
        return E_INVALIDARG;
    }

    STDMETHODIMP GetSize([[maybe_unused]] const LPCSTR field, [[maybe_unused]] SIZE* const value) noexcept override
    {
        return E_INVALIDARG;
    }

    STDMETHODIMP GetRect([[maybe_unused]] const LPCSTR field, [[maybe_unused]] RECT* const value) noexcept override
    {
        return E_INVALIDARG;
    }

    STDMETHODIMP GetUlonglong([[maybe_unused]] const LPCSTR field,
                              [[maybe_unused]] ULONGLONG* const value) noexcept override
    {
        return E_INVALIDARG;
    }

    STDMETHODIMP GetDouble([[maybe_unused]] const LPCSTR field, [[maybe_unused]] double* const value) noexcept override
    {
        return E_INVALIDARG;
    }

    STDMETHODIMP
    GetString([[maybe_unused]] const LPCSTR field,
              [[maybe_unused]] LPWSTR* const value,
              [[maybe_unused]] int* const chars) noexcept override
    {
        return E_INVALIDARG;
    }

    STDMETHODIMP
    GetBin([[maybe_unused]] const LPCSTR field,
           [[maybe_unused]] LPVOID* const value,
           [[maybe_unused]] int* size) noexcept override
    {
        return E_INVALIDARG;
    }

    STDMETHODIMP SetBool([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const bool value) noexcept override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetInt([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const int value) noexcept override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetSize([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const SIZE value) noexcept override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetRect([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const RECT value) noexcept override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetUlonglong([[maybe_unused]] const LPCSTR field,
                              [[maybe_unused]] const ULONGLONG value) noexcept override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetDouble([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const double value) noexcept override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    SetString([[maybe_unused]] const LPCSTR field,
              [[maybe_unused]] const LPWSTR value,
              [[maybe_unused]] const int chars) noexcept override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    SetBin([[maybe_unused]] const LPCSTR field,
           [[maybe_unused]] const LPVOID value,
           [[maybe_unused]] const int size) noexcept override
    {
        return E_NOTIMPL;
    }
};

class SubtitleProbe final : public ISubRender11Callback
{
    std::atomic<ULONG> refs{1U};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Buffer> vertices;
    ComPtr<ID3D11ShaderResourceView> bitmap;
    ComPtr<ID3D11SamplerState> sampler;

  public:
    unsigned attached{0U}, detached{0U}, drawn{0U};
    bool empty{false};
    // The frame duration given with each call, of which MPC-HC shows
    // 1e7 / duration as the frame rate in its status bar.
    std::atomic<REFERENCE_TIME> shortest{LLONG_MAX}, longest{0};

    STDMETHODIMP QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if ((id != IID_IUnknown) && (id != __uuidof(ISubRender11Callback)))
        {
            return E_NOINTERFACE;
        }
        *out = static_cast<ISubRender11Callback*>(this);
        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++refs;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        const ULONG n{--refs};
        if (!n)
        {
            delete this;
        }
        return n;
    }

    STDMETHODIMP SetDevice11(ID3D11Device* const next) noexcept override
    {
        vertices.Reset();
        bitmap.Reset();
        sampler.Reset();
        device = next;
        if (!next)
        {
            ++detached;
            return S_OK;
        }
        ++attached;
        const std::array<float, 20U> quad{-1, 1, 0, 0, 0, 1, 1, 0, 1, 0, -1, -1, 0, 0, 1, 1, -1, 0, 1, 1};
        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = sizeof(quad);
        buffer.Usage = D3D11_USAGE_IMMUTABLE;
        buffer.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA initial{};
        initial.pSysMem = quad.data();
        HRESULT hr{device->CreateBuffer(&buffer, &initial, &vertices)};
        if (FAILED(hr))
        {
            return hr;
        }
        const std::array<BYTE, 4U> green{0, 255, 0, 0};
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        initial.pSysMem = green.data();
        initial.SysMemPitch = 4;
        ComPtr<ID3D11Texture2D> texture;
        hr = device->CreateTexture2D(&desc, &initial, &texture);
        if (FAILED(hr))
        {
            return hr;
        }
        hr = device->CreateShaderResourceView(texture.Get(), nullptr, &bitmap);
        if (FAILED(hr))
        {
            return hr;
        }
        D3D11_SAMPLER_DESC sample{};
        sample.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sample.AddressU = sample.AddressV = sample.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sample.MaxLOD = D3D11_FLOAT32_MAX;
        return device->CreateSamplerState(&sample, &sampler);
    }

    STDMETHODIMP
    Render11([[maybe_unused]] const REFERENCE_TIME start,
             [[maybe_unused]] const REFERENCE_TIME stop,
             const REFERENCE_TIME atpf,
             [[maybe_unused]] RECT video,
             [[maybe_unused]] const RECT clipped,
             [[maybe_unused]] const RECT output,
             [[maybe_unused]] const double scale,
             [[maybe_unused]] const int offset,
             [[maybe_unused]] const DWORD flags) noexcept override
    {
        if (!device)
        {
            return E_UNEXPECTED;
        }
        shortest = std::min(shortest.load(), atpf);
        longest = std::max(longest.load(), atpf);
        if (empty)
        {
            return E_FAIL;
        } // MPC-BE returns this when no subtitle is active.
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        ComPtr<ID3D11RenderTargetView> view;
        context->OMGetRenderTargets(1, &view, nullptr);
        if (!view)
        {
            return E_FAIL;
        }
        // Like the host callback: provide bitmap/vertices, use renderer shaders.
        auto resource{bitmap.Get()};
        auto sampling{sampler.Get()};
        auto buffer{vertices.Get()};
        UINT stride{5U * sizeof(float)}, vertexOffset{0U};
        context->PSSetShaderResources(0, 1, &resource);
        context->PSSetSamplers(0, 1, &sampling);
        context->IASetVertexBuffers(0U, 1U, &buffer, &stride, &vertexOffset);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->Draw(4, 0);
        ++drawn;
        return S_OK;
    }
};

class PatternStream final : public CSourceStream
{
    unsigned index{0U};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HANDLE mutex{nullptr};

  public:
    PatternStream(CSource* const owner, HRESULT* const hr) : CSourceStream(NAME("P010 pattern"), hr, owner, L"Output")
    {
    }

    ~PatternStream()
    {
        if (mutex)
        {
            ::CloseHandle(mutex);
        }
    }

    [[nodiscard]] HRESULT CompleteConnect(IPin* const pin) override
    {
        HRESULT hr{CSourceStream::CompleteConnect(pin)};
        if (FAILED(hr) || !hardware)
        {
            return hr;
        }
        ComPtr<ID3D11DecoderConfiguration> config;
        hr = pin->QueryInterface(IID_PPV_ARGS(&config));
        if (FAILED(hr))
        {
            return hr;
        }
        hr = ::D3D11CreateDevice(nullptr,
                                 D3D_DRIVER_TYPE_HARDWARE,
                                 nullptr,
                                 D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                 nullptr,
                                 0,
                                 D3D11_SDK_VERSION,
                                 &device,
                                 nullptr,
                                 &context);
        if (FAILED(hr))
        {
            return hr;
        }
        if (mutex)
        {
            ::CloseHandle(mutex);
        }
        mutex = ::CreateMutexW(nullptr, FALSE, nullptr);
        if (!mutex)
        {
            return HRESULT_FROM_WIN32(::GetLastError());
        }
        hr = config->ActivateD3D11Decoding(device.Get(), context.Get(), mutex, 0);
        if (FAILED(hr))
        {
            return hr;
        }
        ComPtr<IMemInputPin> input;
        hr = pin->QueryInterface(IID_PPV_ARGS(&input));
        if (FAILED(hr))
        {
            return hr;
        }
        ComPtr<IMemAllocator> proposed;
        if ((input->GetAllocator(&proposed) != E_NOTIMPL) || proposed)
        {
            std::printf("FAIL renderer offered CPU allocator after native decoder activation\n");
            return E_FAIL;
        }
        std::printf("PASS native decoder owns allocator after device activation\n");
        ALLOCATOR_PROPERTIES nativeProperties{};
        Check(input->GetAllocatorRequirements(&nativeProperties), "native allocator requirements");
        // Match MPC-BE's native DecideBufferSize: it supplies only the surface
        // count and retains the renderer's byte size and alignment requirements.
        nativeProperties.cBuffers = 22;
        ComPtr<IMemAllocator> nativeAllocator;
        Check(::CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&nativeAllocator)),
              "native allocator base-class requirements probe");
        ALLOCATOR_PROPERTIES nativeActual{};
        Check(nativeAllocator->SetProperties(&nativeProperties, &nativeActual), "native allocator set properties");
        Check(nativeAllocator->Commit(), "native allocator commit with MPC-BE negotiation");
        Check(nativeAllocator->Decommit(), "native allocator decommit");
        std::puts("PASS MPC-BE native buffer negotiation commits without VFW_E_SIZENOTSET");
        return S_OK;
    }

    [[nodiscard]] HRESULT GetDeliveryBuffer(IMediaSample** out,
                                            REFERENCE_TIME* const start,
                                            REFERENCE_TIME* const stop,
                                            const DWORD flags) override
    {
        ComPtr<IMediaSample> base;
        HRESULT hr{CSourceStream::GetDeliveryBuffer(&base, start, stop, flags)};
        if (FAILED(hr))
        {
            return hr;
        }
        if (!hardware)
        {
            *out = base.Detach();
            return S_OK;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = 64;
        desc.MipLevels = 1;
        desc.ArraySize = 2;
        desc.Format = textureFormat;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = textureBind;
        ComPtr<ID3D11Texture2D> texture;
        hr = device->CreateTexture2D(&desc, nullptr, &texture);
        if (FAILED(hr))
        {
            if (sourceFailure.exchange(hr) == S_OK)
            {
                std::printf("SOURCE CreateTexture2D DXGI format %u, bind %u, HRESULT %08lX\n",
                            static_cast<unsigned>(desc.Format),
                            textureBind,
                            static_cast<unsigned long>(hr));
            }
            return hr;
        }
        *out = new TextureSample(base.Get(), texture.Get());
        return S_OK;
    }

    [[nodiscard]] HRESULT GetMediaType(CMediaType* const mt) override
    {
        mt->InitMediaType();
        mt->SetType(&MEDIATYPE_Video);
        GUID p010{FourCC(), 0U, 0x10U, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
        mt->SetSubtype(&p010);
        mt->SetFormatType(&FORMAT_VideoInfo2);
        auto info{reinterpret_cast<VIDEOINFOHEADER2*>(mt->AllocFormatBuffer(sizeof(VIDEOINFOHEADER2)))};
        if (!info)
        {
            return E_OUTOFMEMORY;
        }
        *info = {};
        info->AvgTimePerFrame = 333333;
        info->dwInterlaceFlags =
            interlacedTest ? (AMINTERLACE_IsInterlaced | (bottomFirst ? 0 : AMINTERLACE_Field1First)) : 0;
        if (hdrSourceTest) // PQ, MFVideoTransFunc_2084
        {
            info->dwControlFlags = AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT | 15U << 27;
        }
        info->dwPictAspectRatioX = dvdTest ? 16 : 1;
        info->dwPictAspectRatioY = dvdTest ? 9 : 1;
        info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info->bmiHeader.biWidth = info->bmiHeader.biHeight = 64;
        info->bmiHeader.biPlanes = 1;
        info->bmiHeader.biBitCount = textureFormat == DXGI_FORMAT_NV12 ? 12 : 24;
        info->bmiHeader.biCompression = p010.Data1;
        info->bmiHeader.biSizeImage = SampleBytes();
        mt->SetSampleSize(SampleBytes());
        return S_OK;
    }

    [[nodiscard]] HRESULT DecideBufferSize(IMemAllocator* const allocator, ALLOCATOR_PROPERTIES* const props) override
    {
        props->cBuffers = 2U;
        props->cbBuffer = SampleBytes();
        props->cbAlign = 1U;
        ALLOCATOR_PROPERTIES actual{};
        return allocator->SetProperties(props, &actual);
    }

    [[nodiscard]] HRESULT OnThreadCreate() override
    {
        index = 0U;
        return S_OK;
    }

    [[nodiscard]] HRESULT FillBuffer(IMediaSample* const sample) override
    {
        // The measurement starts after the other checks and needs pictures
        // still playing then: 20 s instead of 3 s.
        if (stillTest && (index > 0U))
        {
            // The same picture once more, as after a change of the menu's
            // button, then nothing again.
            for (int i{0}; (i < (index == 1U ? 150 : 250)) && !CheckRequest(nullptr); ++i)
            {
                ::Sleep(20);
            }
            if ((index > 1U) || CheckRequest(nullptr))
            {
                return S_FALSE;
            }
        }
        if (index >= (eosTest || sparseTest ? 6U : measureTest || queueChangeTest || dvdTest ? 600U : 90U))
        {
            return S_FALSE;
        }
        dvdPictures = static_cast<unsigned>(index);
        if (hiccupTest && (index > 30U) && (index % 60U == 0U))
        {
            ::Sleep(250);
        }
        BYTE* bytes{nullptr};
        HRESULT hr{sample->GetPointer(&bytes)};
        if (FAILED(hr))
        {
            return hr;
        }
        ComPtr<IMediaSample2> propsSample;
        if (SUCCEEDED(sample->QueryInterface(IID_PPV_ARGS(&propsSample))))
        {
            AM_SAMPLE2_PROPERTIES props{};
            Check(propsSample->GetProperties(sizeof(props), reinterpret_cast<BYTE*>(&props)), "sample properties");
            props.dwTypeSpecificFlags = weaveTest ? AM_VIDEO_FLAG_WEAVE : bottomFirst ? 0U : AM_VIDEO_FLAG_FIELD1FIRST;
            if ((mixedFields == 1U) && index % 2U)
            {
                props.dwTypeSpecificFlags = AM_VIDEO_FLAG_WEAVE;
            }
            if (mixedFields == 2)
            {
                props.dwTypeSpecificFlags = index % 2U ? 0U : AM_VIDEO_FLAG_FIELD1FIRST;
            }
            Check(propsSample->SetProperties(sizeof(props), reinterpret_cast<const BYTE*>(&props)),
                  "sample field flags");
        }
        ComPtr<IMediaSideData> side;
        hr = sample->QueryInterface(IID_PPV_ARGS(&side));
        if (FAILED(hr))
        {
            return hr;
        }
        const BYTE* old{nullptr};
        std::size_t oldBytes{0U};
        if (SUCCEEDED(side->GetSideData(IID_MediaSideDataHDR, &old, &oldBytes)))
        {
            std::printf("FAIL reused allocator sample retained old HDR metadata\n");
            return E_FAIL;
        }
        MediaSideDataHDR hdr{};
        hdr.display_primaries_x[0U] = .265;
        hdr.display_primaries_y[0U] = .69;
        hdr.display_primaries_x[1U] = .15;
        hdr.display_primaries_y[1U] = .06;
        hdr.display_primaries_x[2U] = .68;
        hdr.display_primaries_y[2U] = .32;
        hdr.white_point_x = .3127;
        hdr.white_point_y = .329;
        hdr.max_display_mastering_luminance = 1000U;
        hdr.min_display_mastering_luminance = .0001;
        // The RTX Video HDR test needs an SDR source: no HDR metadata.
        if (!rtxHdrTest)
        {
            hr = side->SetSideData(IID_MediaSideDataHDR, reinterpret_cast<const BYTE*>(&hdr), sizeof(hdr));
            if (FAILED(hr))
            {
                return hr;
            }
            MediaSideDataHDRContentLightLevel light{1200, 400};
            hr = side->SetSideData(
                IID_MediaSideDataHDRContentLightLevel, reinterpret_cast<const BYTE*>(&light), sizeof(light));
            if (FAILED(hr))
            {
                return hr;
            }
        }
        if (textureFormat == DXGI_FORMAT_NV12)
        {
            std::fill_n(bytes, 64U * 64U, static_cast<BYTE>(90U));
            for (unsigned i{64U * 64U}; i < 64U * 64U * 3U / 2U; i += 2U)
            {
                bytes[i] = 48U;
                bytes[i + 1U] = 210U;
            }
        }
        else
        {
            const unsigned factor{textureFormat == DXGI_FORMAT_P016 ? 257U : 256U};
            const auto data{reinterpret_cast<std::uint16_t*>(bytes)};
            std::fill_n(data, 64U * 64U, static_cast<std::uint16_t>(90U * factor));
            for (unsigned i{64U * 64U}; i < 64U * 64U * 3U / 2U; i += 2U)
            {
                data[i] = static_cast<std::uint16_t>(48U * factor);
                data[i + 1U] = static_cast<std::uint16_t>(210U * factor);
            }
        }
        if (hardware)
        {
            ComPtr<IMediaSampleD3D11> gpu;
            hr = sample->QueryInterface(IID_PPV_ARGS(&gpu));
            if (FAILED(hr))
            {
                return hr;
            }
            ComPtr<ID3D11Texture2D> tex;
            UINT slice{0U};
            hr = gpu->GetD3D11Texture(0U, &tex, &slice);
            if (FAILED(hr))
            {
                return hr;
            }
            if (::WaitForSingleObject(mutex, 1000) != WAIT_OBJECT_0)
            {
                return E_FAIL;
            }
            // Intel ignores UpdateSubresource on NV12 decoder textures after a
            // later device is created in the same process. Initial data still
            // lands, which is how a real decoder surface arrives.
            if (textureFormat == DXGI_FORMAT_NV12)
            {
                D3D11_TEXTURE2D_DESC desc{};
                tex->GetDesc(&desc);
                std::array<D3D11_SUBRESOURCE_DATA, 2U> initial{};
                initial[0U].pSysMem = bytes;
                initial[0U].SysMemPitch = 64U;
                initial[1U] = initial[0U];
                ComPtr<ID3D11Texture2D> primed;
                hr = device->CreateTexture2D(&desc, initial.data(), &primed);
                if (FAILED(hr))
                {
                    ::ReleaseMutex(mutex);
                    return hr;
                }
                static_cast<TextureSample*>(sample)->ReplaceTexture(primed.Get());
            }
            else
            {
                context->UpdateSubresource(tex.Get(), slice, nullptr, bytes, 128U, 0U);
            }
            context->Flush();
            ::ReleaseMutex(mutex);
        }
        if (stillTest && (index == 1U))
        {
            DWORD flags{MediaSideDataControlFlags_EndOfSequence};
            Check(
                side->SetSideData(IID_MediaSideDataControlFlags, reinterpret_cast<const BYTE*>(&flags), sizeof(flags)),
                "end of sequence");
        }
        REFERENCE_TIME start{stillTest     ? 0U
                             : !sparseTest ? index * 333333LL
                             : index < 2U  ? index * 333333LL
                                           : (index - 1U) * SparseFrame},
            stop{start + (mixedFields == 3U ? 166666U : 333333U)};
        // Durations as with millisecond time stamps (33/34 ms).
        if (unevenDurations)
        {
            stop = start + (index % 2U ? 330000U : 340000U);
        }
        sample->SetTime(&start, &stop);
        sample->SetSyncPoint(TRUE);
        sample->SetActualDataLength(SampleBytes());
        ++index;
        return S_OK;
    }
};

// Only the question for the current domain; the disc lives as long as the test.
// Win32 COM is stdcall, so these entries must pop their arguments.
static HRESULT STDMETHODCALLTYPE DvdQueryInterface([[maybe_unused]] IDvdInfo2* const self,
                                                   [[maybe_unused]] REFIID id,
                                                   [[maybe_unused]] void** const out)
{
    return E_NOTIMPL;
}

static ULONG STDMETHODCALLTYPE DvdAddRefRelease([[maybe_unused]] IDvdInfo2* const self)
{
    return 1;
}

static HRESULT STDMETHODCALLTYPE DvdGetCurrentDomain([[maybe_unused]] IDvdInfo2* const self, DVD_DOMAIN* const domain)
{
    *domain = dvdDomain;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE DvdNotImpl()
{
    return E_NOTIMPL;
}

[[nodiscard]] static IDvdInfo2* TestDisc()
{
    static std::array<void*, 64U> table{};
    static void** disc{table.data()};
    for (auto& method : table)
    {
        method = reinterpret_cast<void*>(&DvdNotImpl);
    }
    table[0U] = reinterpret_cast<void*>(&DvdQueryInterface);
    table[1U] = table[2U] = reinterpret_cast<void*>(&DvdAddRefRelease);
    table[3U] = reinterpret_cast<void*>(&DvdGetCurrentDomain);
    return reinterpret_cast<IDvdInfo2*>(&disc);
}

class PatternSource final : public CSource
{
  public:
    STDMETHODIMP NonDelegatingQueryInterface(REFIID id, void** out) override
    {
        if (!dvdTest || (id != IID_IDvdInfo2))
        {
            return CSource::NonDelegatingQueryInterface(id, out);
        }
        static IDvdInfo2* disc{TestDisc()};
        *out = disc;
        return S_OK;
    }

    explicit PatternSource(HRESULT* const hr) : CSource(NAME("P010 test source"), nullptr, CLSID_NULL)
    {
        new PatternStream(this, hr);
    }
};

[[nodiscard]] static int Spread(const std::vector<BYTE>& pixels)
{
    long sum{0};
    for (std::size_t i{0U}; i < pixels.size(); i += 4U)
    {
        sum += std::max({pixels[i], pixels[i + 1U], pixels[i + 2U]}) -
               std::min({pixels[i], pixels[i + 1U], pixels[i + 2U]});
    }
    return static_cast<int>(sum / (pixels.size() / 4U));
}

using FactoryGetter = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);

static constexpr UINT QueryOwnerCursor{WM_APP + 0x550U};
static constexpr UINT HideOwnerCursor{WM_APP + 0x551U};

static LRESULT CALLBACK VideoOwnerTestProcedure(const HWND hwnd, const UINT message, const WPARAM w, const LPARAM l)
{
    if (message == QueryOwnerCursor)
    {
        return reinterpret_cast<LRESULT>(::GetCursor());
    }
    if (message == HideOwnerCursor)
    {
        return reinterpret_cast<LRESULT>(::SetCursor(nullptr));
    }
    return DefWindowProcW(hwnd, message, w, l);
}

[[nodiscard]] static int TestVideoWindowFocus(const FactoryGetter getter, REFCLSID rendererId)
{
    WNDCLASSW cls{};
    cls.lpfnWndProc = VideoOwnerTestProcedure;
    cls.hInstance = g_hInst;
    cls.lpszClassName = L"VideoOwnerFocusTest";
    if (!::RegisterClassW(&cls))
    {
        return 263;
    }
    const HWND host{::CreateWindowW(cls.lpszClassName,
                                    L"Player focus test",
                                    WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    0,
                                    0,
                                    160,
                                    120,
                                    nullptr,
                                    nullptr,
                                    g_hInst,
                                    nullptr)};
    const HWND other{::CreateWindowW(cls.lpszClassName,
                                     L"Other application",
                                     WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                     180,
                                     0,
                                     160,
                                     120,
                                     nullptr,
                                     nullptr,
                                     g_hInst,
                                     nullptr)};
    if (!host || !other)
    {
        return 260;
    }
    const DWORD playerThread{::GetCurrentThreadId()};
    std::atomic<bool> passed{true};
    for (int episode{0}; episode < 4; ++episode)
    {
        const HWND expected{episode < 2 ? host : other};
        ::SetActiveWindow(expected);
        ::SetFocus(expected);
        std::atomic<bool> done{false}, closeHost{false}, hostClosed{false};
        std::thread graphThread(
            [&]()
            {
                Check(::CoInitializeEx(nullptr, COINIT_MULTITHREADED), "focus worker COM");
                // Joining input queues through a cross-thread video child must
                // not restore this old wait cursor when the child is removed.
                ::SetCursor(::LoadCursorW(nullptr, IDC_WAIT));
                ::SendMessageW(host, HideOwnerCursor, 0U, 0U);
                {
                    ComPtr<IClassFactory> factory;
                    Check(getter(rendererId, IID_PPV_ARGS(&factory)), "focus renderer factory");
                    ComPtr<IBaseFilter> renderer;
                    Check(factory->CreateInstance(nullptr, IID_PPV_ARGS(&renderer)), "focus renderer");
                    ComPtr<IVideoWindow> window;
                    Check(renderer.As(&window), "focus video window");
                    const bool pendingOwner{episode % 2 == 0};
                    if (pendingOwner)
                    {
                        Check(window->put_Owner(reinterpret_cast<OAHWND>(host)), "focus pending owner");
                    }
                    ComPtr<IGraphBuilder> graph;
                    Check(::CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph)),
                          "focus graph");
                    Check(graph->AddFilter(renderer.Get(), L"renderer"), "focus add renderer");
                    HRESULT hr{S_OK};
                    const auto rawSource{new PatternSource(&hr)};
                    Check(hr, "focus source");
                    ComPtr<IBaseFilter> source;
                    Check(rawSource->NonDelegatingQueryInterface(IID_PPV_ARGS(&source)), "focus source interface");
                    Check(graph->AddFilter(source.Get(), L"source"), "focus add source");
                    ComPtr<IEnumPins> pins;
                    ComPtr<IPin> input;
                    Check(renderer->EnumPins(&pins), "focus pins");
                    Check(pins->Next(1, &input, nullptr), "focus input");
                    Check(graph->ConnectDirect(rawSource->GetPin(0), input.Get(), nullptr), "focus connect");
                    if (!pendingOwner)
                    {
                        if (::FindWindowExW(host, nullptr, L"PlaceboRendererVideoWindow", nullptr))
                        {
                            passed = false;
                        }
                        Check(window->put_Owner(reinterpret_cast<OAHWND>(host)), "focus owner after connection");
                    }
                    const HWND createdVideo{::FindWindowExW(host, nullptr, L"PlaceboRendererVideoWindow", nullptr)};
                    const DWORD videoThread{::GetWindowThreadProcessId(createdVideo, nullptr)};
                    const LONG_PTR style{::GetWindowLongPtrW(createdVideo, GWL_STYLE)};
                    if (!createdVideo || !(style & WS_CHILD) || (style & (WS_POPUP | WS_VISIBLE)))
                    {
                        passed = false;
                    }
                    if (!videoThread || (videoThread == ::GetCurrentThreadId()) || (videoThread == playerThread))
                    {
                        std::puts("FAIL video window shares the player or loader thread");
                        passed = false;
                    }
                    const HANDLE videoThreadHandle{::OpenThread(SYNCHRONIZE, FALSE, videoThread)};
                    if (!videoThreadHandle)
                    {
                        std::exit(262);
                    }
                    const auto verify{[&](const char* const stage)
                                      {
                                          GUITHREADINFO gui{};
                                          gui.cbSize = sizeof(gui);
                                          if (!::GetGUIThreadInfo(playerThread, &gui) || (gui.hwndActive != expected) ||
                                              (gui.hwndFocus != expected))
                                          {
                                              std::printf("FAIL episode %d %s: active=%p focus=%p expected=%p\n",
                                                          episode,
                                                          stage,
                                                          gui.hwndActive,
                                                          gui.hwndFocus,
                                                          expected);
                                              passed = false;
                                          }
                                      }};
                    verify("embedded");
                    Check(window->put_Owner(reinterpret_cast<OAHWND>(host)), "focus repeated owner");
                    verify("repeated owner");
                    Check(window->put_Visible(OATRUE), "focus show video");
                    verify("shown");
                    const HWND originalVideo{::FindWindowExW(host, nullptr, L"PlaceboRendererVideoWindow", nullptr)};
                    Check(window->put_Owner(reinterpret_cast<OAHWND>(other)), "focus fullscreen parent");
                    verify("new parent");
                    if (!originalVideo || (::GetParent(originalVideo) != other))
                    {
                        passed = false;
                    }
                    Check(window->put_Owner(reinterpret_cast<OAHWND>(host)), "focus restore parent");
                    verify("restored parent");
                    if (::GetParent(originalVideo) != host)
                    {
                        passed = false;
                    }
                    Check(window->put_Visible(OAFALSE), "focus hide video");
                    verify("hidden");
                    ::SendMessageW(host, HideOwnerCursor, 0U, 0U);
                    Check(window->put_Owner(0), "focus detach video");
                    verify("detached");
                    if (::SendMessageW(host, QueryOwnerCursor, 0U, 0U))
                    {
                        std::printf("FAIL episode %d: stale cursor restored after video detach\n", episode);
                        passed = false;
                    }
                    if (::IsWindow(originalVideo) || (::WaitForSingleObject(videoThreadHandle, 0) != WAIT_OBJECT_0))
                    {
                        std::printf("FAIL episode %d: video window thread survives detach\n", episode);
                        passed = false;
                    }
                    ::CloseHandle(videoThreadHandle);
                    ::SetCursor(::LoadCursorW(nullptr, IDC_WAIT));
                    if (::SendMessageW(host, QueryOwnerCursor, 0U, 0U))
                    {
                        std::printf("FAIL episode %d: next-file loading cursor leaks into player\n", episode);
                        passed = false;
                    }
                    if (::GetCursor() != ::LoadCursorW(nullptr, IDC_WAIT))
                    {
                        std::puts("FAIL loader cursor was overwritten instead of isolated");
                        passed = false;
                    }
                    if (::FindWindowExW(host, nullptr, L"PlaceboRendererVideoWindow", nullptr))
                    {
                        passed = false;
                    }
                    Check(window->put_Owner(reinterpret_cast<OAHWND>(host)), "focus recreate child");
                    verify("recreated");
                    const HWND recreatedVideo{::FindWindowExW(host, nullptr, L"PlaceboRendererVideoWindow", nullptr)};
                    if (!recreatedVideo || (::GetParent(recreatedVideo) != host))
                    {
                        passed = false;
                    }
                    ::SendMessageW(host, HideOwnerCursor, 0U, 0U);
                    if (episode == 3)
                    {
                        closeHost = true;
                        while (!hostClosed)
                        {
                            MSG message;
                            while (::PeekMessageW(&message, nullptr, 0U, 0U, PM_REMOVE))
                            {
                                ::TranslateMessage(&message);
                                ::DispatchMessageW(&message);
                            }
                            ::MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
                        }
                        Check(window->put_Owner(reinterpret_cast<OAHWND>(other)),
                              "new owner after old parent destroyed");
                        verify("old parent destroyed");
                        const HWND movedVideo{::FindWindowExW(other, nullptr, L"PlaceboRendererVideoWindow", nullptr)};
                        if (!movedVideo || (::GetParent(movedVideo) != other))
                        {
                            passed = false;
                        }
                    }
                }
                if ((episode != 3U) && ::SendMessageW(host, QueryOwnerCursor, 0U, 0U))
                {
                    std::printf("FAIL episode %d: stale cursor restored after renderer release\n", episode);
                    passed = false;
                }
                ::CoUninitialize();
                done = true;
            });
        while (!done)
        {
            if (closeHost && !hostClosed)
            {
                ::DestroyWindow(host);
                hostClosed = true;
            }
            MSG message;
            while (::PeekMessageW(&message, nullptr, 0U, 0U, PM_REMOVE))
            {
                ::TranslateMessage(&message);
                ::DispatchMessageW(&message);
            }
            ::MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
        }
        graphThread.join();
        if ((::GetActiveWindow() != expected) || (::GetFocus() != expected))
        {
            passed = false;
        }
    }
    ::DestroyWindow(other);
    ::DestroyWindow(host);
    ::UnregisterClassW(cls.lpszClassName, cls.hInstance);
    if (!passed)
    {
        return 261;
    }
    std::puts("PASS isolated video window thread, next-file loading cursor, focus, parent switch, detach/recreate and "
              "parent-first destruction");
    return 0;
}

int wmain(int argc, wchar_t** argv)
{
    bool snapshotTest{false};
    for (int i{1}; i < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--snapshot") == 0)
        {
            snapshotTest = true;
        }
    }
    for (int i{1}; i < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--mpcbe-owner") == 0)
        {
            mpcbeOwnerTest = true;
        }
    }
    for (int i{1}; i < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--startup") == 0)
        {
            startupTest = true;
        }
    }
    for (int i{1}; i < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--measure") == 0)
        {
            measureTest = true;
        }
    }
    for (int i{1}; i < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--gpu") == 0)
        {
            hardware = true;
        }
    }
    for (int i{1}; i < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--nv12") == 0)
        {
            textureFormat = DXGI_FORMAT_NV12;
        }
        if (std::wcscmp(argv[i], L"--p016") == 0)
        {
            textureFormat = DXGI_FORMAT_P016;
        }
    }
    for (int i{1}; i < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--srv") == 0)
        {
            textureBind = D3D11_BIND_SHADER_RESOURCE;
        }
    }
    for (int i{1}; i < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--frame-step") == 0)
        {
            frameStepTest = true;
        }
        if (std::wcscmp(argv[i], L"--hiccup") == 0)
        {
            hiccupTest = true;
        }
        if (std::wcscmp(argv[i], L"--small-queues") == 0)
        {
            smallQueues = true;
        }
        if (std::wcscmp(argv[i], L"--queue-change") == 0)
        {
            queueChangeTest = true;
        }
        if (std::wcscmp(argv[i], L"--still") == 0)
        {
            stillTest = true;
        }
        if (std::wcscmp(argv[i], L"--dvd") == 0)
        {
            dvdTest = true;
        }
        if (std::wcscmp(argv[i], L"--sparse") == 0)
        {
            sparseTest = true;
        }
        if (std::wcscmp(argv[i], L"--profile-key") == 0)
        {
            profileKeyTest = true;
        }
        if (std::wcscmp(argv[i], L"--control") == 0)
        {
            controlTest = true;
        }
        if (std::wcscmp(argv[i], L"--hdr-source") == 0)
        {
            hdrSourceTest = true;
        }
        if (std::wcscmp(argv[i], L"--flush-race") == 0)
        {
            flushRaceTest = true;
        }
        if (std::wcscmp(argv[i], L"--sharpen") == 0)
        {
            sharpenTest = true;
        }
        if (std::wcscmp(argv[i], L"--motion") == 0)
        {
            motionTest = true;
        }
        if (std::wcscmp(argv[i], L"--rtx-hdr") == 0)
        {
            rtxHdrTest = true;
        }
        if (std::wcscmp(argv[i], L"--rtx") == 0)
        {
            rtxTest = true;
        }
        if (std::wcscmp(argv[i], L"--interlaced") == 0)
        {
            interlacedTest = true;
        }
        if (std::wcscmp(argv[i], L"--bff") == 0)
        {
            bottomFirst = true;
        }
        if (std::wcscmp(argv[i], L"--weave") == 0)
        {
            weaveTest = true;
        }
        if (std::wcscmp(argv[i], L"--eos") == 0)
        {
            eosTest = true;
        }
        if (std::wcscmp(argv[i], L"--yadif") == 0)
        {
            yadifTest = true;
        }
        if (std::wcscmp(argv[i], L"--force-bff") == 0)
        {
            forceBffTest = true;
        }
        if (std::wcscmp(argv[i], L"--mixed-weave") == 0)
        {
            mixedFields = 1;
        }
        if (std::wcscmp(argv[i], L"--mixed-order") == 0)
        {
            mixedFields = 2;
        }
        // One field's duration per frame, as an MP4 with a sample per field.
        if (std::wcscmp(argv[i], L"--field-duration") == 0)
        {
            mixedFields = 3;
        }
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_hInst = ::GetModuleHandleW(nullptr);
    Check(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED), "COM");
    std::array<wchar_t, 32768U> executable{};
    ::GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    std::wstring directory{executable.data()};
    directory.resize(directory.find_last_of(L"\\") + 1);
    std::wstring dllPath{directory + L"FrankyRenderer.ax"};
    for (int i{1}; i + 1 < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--dll") == 0)
        {
            dllPath = argv[++i];
        }
    }
    const HMODULE dll{::LoadLibraryExW(
        dllPath.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)};
    if (!dll)
    {
        std::printf("FAIL load %lu\n", ::GetLastError());
        return 1;
    }
    using Getter = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
    const auto getter{reinterpret_cast<Getter>(::GetProcAddress(dll, "DllGetClassObject"))};
    for (int i{1}; i < argc; ++i)
    {
        if (std::wcscmp(argv[i], L"--focus") == 0)
        {
            return TestVideoWindowFocus(getter, CLSID_PlaceboRenderer);
        }
        if (std::wcscmp(argv[i], L"--focus-potplayer") == 0)
        {
            return TestVideoWindowFocus(getter, CLSID_PlaceboRenderer);
        } // PotPlayer now uses the native class
    }
    ComPtr<IClassFactory> factory;
    Check(getter(CLSID_PlaceboRenderer, IID_PPV_ARGS(&factory)), "factory");
    {
        ComPtr<IClassFactory> compatibility;
        if ((getter(CLSID_MPCCompatible, IID_PPV_ARGS(&compatibility)) != CLASS_E_CLASSNOTAVAILABLE) || compatibility)
        {
            std::exit(265);
        }
        std::puts("PASS dedicated renderer factory available; MPCVR compatibility factory unavailable");
    }
    {
        const HWND keyWindow{::CreateWindowExW(
            0, L"STATIC", L"Internal shortcut test", WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, g_hInst, nullptr)};
        StatisticsKey::Attach(keyWindow);
        StatisticsKey::Attach(keyWindow);
        if ((StatisticsKey::windows.size() != 1U) || (StatisticsKey::hooks.size() != 1U))
        {
            std::exit(99);
        }
        MSG key{};
        key.message = WM_KEYDOWN;
        key.wParam = 'J';
        if (StatisticsKey::Handle(key, false, false, false, keyWindow) ||
            StatisticsKey::Handle(key, true, false, false, nullptr))
        {
            std::exit(100);
        }
        if (!StatisticsKey::Handle(key, true, false, false, keyWindow) || (key.message != WM_NULL))
        {
            std::exit(101);
        }
        MSG posted{};
        if (!::PeekMessageW(
                &posted, keyWindow, StatisticsKey::ActionMessage, StatisticsKey::ActionMessage, PM_REMOVE) ||
            (posted.wParam != static_cast<WPARAM>(Shortcuts::Action::Statistics)))
        {
            std::exit(102);
        }
        key.message = WM_KEYDOWN;
        key.wParam = 'J';
        key.lParam = 1LL << 30;
        if (!StatisticsKey::Handle(key, true, false, false, keyWindow) ||
            ::PeekMessageW(&posted, keyWindow, StatisticsKey::ActionMessage, StatisticsKey::ActionMessage, PM_REMOVE))
        {
            std::exit(103);
        }
        key.message = WM_SYSKEYDOWN;
        key.wParam = 'A';
        key.lParam = 0;
        if (StatisticsKey::Handle(key, true, true, false, keyWindow) || (key.message != WM_SYSKEYDOWN))
        {
            std::exit(264);
        }
        StatisticsKey::Detach(keyWindow);
        if (!StatisticsKey::windows.empty() || !StatisticsKey::hooks.empty())
        {
            std::exit(104);
        }
        ::DestroyWindow(keyWindow);
        std::puts("PASS Ctrl+J routing, focus restriction, repeat suppression and hook cleanup");
    }

    struct OwnerWindow
    {
        HWND handle{nullptr};

        ~OwnerWindow()
        {
            if (handle)
            {
                ::DestroyWindow(handle);
            }
        }
    } ownerWindow;

    ComPtr<TestPresenter> presenter;
    ComPtr<IBaseFilter> renderer;
    if (mpcbeOwnerTest)
    {
        presenter.Attach(new TestPresenter());
        Check(presenter->Initialize(factory.Get()), "MPC-BE aggregated renderer");
        Check(presenter.As(&renderer), "MPC-BE presenter filter interface");
    }
    else
    {
        Check(factory->CreateInstance(nullptr, IID_PPV_ARGS(&renderer)), "renderer");
    }
    if (!mpcbeOwnerTest)
    {
        // MPC-HC/BE DVD mode: the DVD Navigator sets the disc's Macrovision
        // level on the renderer or its input pin and stops with "Macrovision
        // Error" when that is refused.
        ComPtr<IEnumPins> pins;
        ComPtr<IPin> input;
        Check(renderer->EnumPins(&pins), "renderer pins");
        if (pins->Next(1, &input, nullptr) != S_OK)
        {
            return 64;
        }
        ComPtr<IKsPropertySet> onFilter, onPin;
        if (FAILED(renderer.As(&onFilter)) || FAILED(input.As(&onPin)))
        {
            std::puts("FAIL the renderer has no IKsPropertySet for the DVD Navigator");
            return 64;
        }
        for (IKsPropertySet* const properties : {onFilter.Get(), onPin.Get()})
        {
            for (const DWORD id : {DWORD{AM_PROPERTY_COPY_MACROVISION}, DWORD{AM_PROPERTY_COPY_DIGITAL_CP}})
            {
                DWORD support{0U};
                DWORD level{1U};
                if ((properties->QuerySupported(AM_KSPROPSETID_CopyProt, id, &support) != S_OK) ||
                    !(support & KSPROPERTY_SUPPORT_SET) ||
                    (properties->Set(AM_KSPROPSETID_CopyProt, id, nullptr, 0U, &level, sizeof(level)) != S_OK))
                {
                    std::puts("FAIL the renderer refuses the DVD Navigator's copy protection");
                    return 64;
                }
            }
            DWORD support{0U};
            if ((properties->QuerySupported(AM_KSPROPSETID_FrameStep, AM_PROPERTY_FRAMESTEP_CANSTEP, &support) !=
                 S_OK) ||
                (properties->QuerySupported(AM_KSPROPSETID_CopyProt, AM_PROPERTY_DVDCOPY_TITLE_KEY, &support) !=
                 E_PROP_ID_UNSUPPORTED))
            {
                std::puts("FAIL the renderer's property sets changed");
                return 64;
            }
        }
        std::puts("PASS the renderer accepts the DVD Navigator's copy protection on filter and pin");
    }
    ComPtr<IPlaceboSettings> config;
    Check(renderer.As(&config), "settings interface");
    PlaceboSettings settings;
    Check(config->GetSettings(&settings), "read settings");
    if (::GetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", nullptr, 0))
    {
        auto inactive{settings};
        const auto id{DisplayProfiles::Hash(L"filter:test:inactive")};
        ::wcscpy_s(inactive.displayProfile.data(), inactive.displayProfile.size(), id.c_str());
        inactive.brightness = .17f;
        inactive.smoothMotion = !settings.smoothMotion;
        Check(config->SetSettings(&inactive), "edit inactive display profile");
        PlaceboSettings unchanged;
        Check(config->GetSettings(&unchanged), "active display after inactive edit");
        float savedBrightness{0};
        DWORD bytes{sizeof(savedBrightness)};
        const auto read{::RegGetValueW(HKEY_CURRENT_USER,
                                       DisplayProfiles::Key(id).c_str(),
                                       L"Brightness",
                                       RRF_RT_REG_BINARY,
                                       nullptr,
                                       &savedBrightness,
                                       &bytes)};
        if ((unchanged.brightness != settings.brightness) || (unchanged.smoothMotion != settings.smoothMotion) ||
            std::wcscmp(unchanged.displayProfile.data(), settings.displayProfile.data()) || (read != ERROR_SUCCESS) ||
            (savedBrightness != .17f))
        {
            return 245;
        }
        std::puts("PASS editing an inactive display persists all settings without changing active playback");
    }
    std::array<char, 64U> mixer{};
    if (::GetEnvironmentVariableA("PLACEBO_TEST_MIXER", mixer.data(), static_cast<DWORD>(mixer.size())))
    {
        ::strcpy_s(settings.scaling.filters[4].filter.data(), settings.scaling.filters[4].filter.size(), mixer.data());
    }
    if (::GetEnvironmentVariableA("PLACEBO_TEST_DEBAND", nullptr, 0))
    {
        settings.deband = TRUE;
        settings.debandGrain = 0;
    }
    settings.adaptiveSharpen = sharpenTest;
    settings.smoothMotion = motionTest;
    if (smallQueues)
    {
        settings.cpuQueue = 1;
        settings.gpuQueue = 2;
    }
    settings.rtxSuperResolution = rtxTest;
    settings.rtxHdr = rtxHdrTest;
    settings.autoHdr = FALSE;
    settings.deinterlacing = yadifTest ? 2 : 1;
    settings.fieldOverride = forceBffTest ? 2 : 0;
    settings.saturation = 1.f;
    Check(config->SetSettings(&settings), "set color without display switching");
    ComPtr<ID3D11DecoderConfiguration> filterDecoder;
    Check(renderer.As(&filterDecoder), "decoder configuration on filter");
    ComPtr<ID3D11DecoderTextureConfiguration> filterTextures;
    Check(renderer.As(&filterTextures), "decoder texture configuration on filter");
    ComPtr<IExFilterConfig> hostConfig;
    Check(renderer.As(&hostConfig), "public host configuration");
    int renderType{0};
    Check(hostConfig->Flt_GetInt("renderType", &renderType), "D3D11 render type");
    if (renderType != 11)
    {
        return 13;
    }
    if (hostConfig->Flt_GetInt("unknown", &renderType) != E_INVALIDARG)
    {
        return 14;
    }
    ComPtr<IQualProp> startupQuality;
    if (startupTest)
    {
        Check(renderer->QueryInterface(IID_IQualProp, reinterpret_cast<void**>(startupQuality.GetAddressOf())),
              "DirectShow raw quality counter");
        int raw{0};
        __int64 sum{0};
        Check(startupQuality->get_FramesDroppedInRenderer(&raw), "initial raw drops");
        Check(hostConfig->Flt_GetInt64("placeboStatsDrops", &sum), "initial accumulated drops");
        std::printf("STARTUP fresh renderer raw=%d accumulated=%lld\n", raw, sum);
        if (raw || sum)
        {
            std::exit(108);
        }
    }
    ComPtr<IClassFactory> pageFactory;
    Check(getter(CLSID_FrankyDirect2DPage, IID_PPV_ARGS(&pageFactory)), "settings factory");
    {
        const IID oldId{0x9a1392c7, 0xa9ea, 0x4f3c, {0x8e, 0x24, 0x77, 0x33, 0x3c, 0x9a, 0x81, 0xbf}};
        void* old{nullptr};
        if ((renderer->QueryInterface(oldId, &old) != E_NOINTERFACE) || old)
        {
            std::exit(65);
        }
    }
    {
        const IID oldId{0x37628880, 0x632f, 0x46e9, {0x9a, 0xa9, 0xf7, 0x8d, 0xd0, 0x44, 0x21, 0xe9}};
        void* old{nullptr};
        if ((renderer->QueryInterface(oldId, &old) != E_NOINTERFACE) || old)
        {
            std::exit(95);
        }
    }
    {
        const IID previousId{0xfae47621, 0xc763, 0x4fae, {0x99, 0xa0, 0xc8, 0x45, 0x9f, 0x6b, 0x51, 0xe8}};
        void* previous{nullptr};
        if ((renderer->QueryInterface(previousId, &previous) != E_NOINTERFACE) || previous)
        {
            std::exit(136);
        }
    }
    {
        const IID previousId{0x772c1bf7, 0xe7ea, 0x498c, {0x84, 0xe7, 0xb7, 0xa4, 0x75, 0x3c, 0x76, 0xe9}};
        void* previous{nullptr};
        if ((renderer->QueryInterface(previousId, &previous) != E_NOINTERFACE) || previous)
        {
            std::exit(133);
        }
    }
    {
        const IID previousId{0xb7214b57, 0x2da7, 0x444a, {0x98, 0x05, 0xa8, 0xcb, 0x80, 0x2d, 0xf5, 0x1e}};
        void* previous{nullptr};
        if ((renderer->QueryInterface(previousId, &previous) != E_NOINTERFACE) || previous)
        {
            std::exit(125);
        }
    }
    {
        const IID oldId{0x082bccb7, 0x181b, 0x4d07, {0x9c, 0x18, 0x50, 0x31, 0x47, 0xc4, 0x59, 0x21}};
        void* old{nullptr};
        if ((renderer->QueryInterface(oldId, &old) != E_NOINTERFACE) || old)
        {
            std::exit(112);
        }
    }
    {
        const IID oldId{0x1726072a, 0xdf7c, 0x4be9, {0xb2, 0xd7, 0xe4, 0x49, 0xfb, 0xb0, 0x42, 0xab}};
        void* old{nullptr};
        if ((renderer->QueryInterface(oldId, &old) != E_NOINTERFACE) || old)
        {
            std::exit(170);
        }
    }
    ComPtr<ISpecifyPropertyPages> listedPages;
    Check(renderer.As(&listedPages), "listed property pages");
    CAUUID listed{};
    Check(listedPages->GetPages(&listed), "page list");
    if ((listed.cElems != 1) || (listed.pElems[0] != CLSID_FrankyDirect2DPage))
    {
        std::exit(55);
    }
    ::CoTaskMemFree(listed.pElems);
    for (const auto& id : LegacyPropertyPages::Ids)
    {
        ComPtr<IClassFactory> obsolete;
        if ((getter(id, IID_PPV_ARGS(&obsolete)) != CLASS_E_CLASSNOTAVAILABLE) || obsolete)
        {
            std::exit(150);
        }
    }
    std::puts("PASS only current settings page is exposed; retired dialog factories are unavailable");
    ComPtr<IVideoWindow> window;
    Check(renderer.As(&window), "video window");
    {
        ownerWindow.handle = ::CreateWindowW(L"STATIC",
                                             L"MPC-BE owner test",
                                             WS_POPUP,
                                             0,
                                             0,
                                             128,
                                             128,
                                             nullptr,
                                             nullptr,
                                             ::GetModuleHandleW(nullptr),
                                             nullptr);
        if (!ownerWindow.handle)
        {
            std::exit(252);
        }
        // MPC-BE provides its parent before connection; the ordinary host
        // path below deliberately supplies it afterwards.
        if (mpcbeOwnerTest)
        {
            Check(window->put_Owner(reinterpret_cast<OAHWND>(ownerWindow.handle)), "MPC-BE owner before connection");
        }
    }
    ComPtr<IGraphBuilder> graph;
    Check(::CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph)), "graph");
    Check(graph->AddFilter(renderer.Get(), L"libplacebo"), "add renderer");
    HRESULT hr{S_OK};
    const auto rawSource{new PatternSource(&hr)};
    Check(hr, "source create");
    ComPtr<IBaseFilter> source;
    Check(rawSource->NonDelegatingQueryInterface(IID_PPV_ARGS(&source)), "source interface");
    Check(graph->AddFilter(source.Get(), L"P010"), "add source");
    ComPtr<IEnumPins> list;
    ComPtr<IPin> input;
    Check(renderer->EnumPins(&list), "input list");
    Check(list->Next(1, &input, nullptr), "input");
    Check(graph->ConnectDirect(rawSource->GetPin(0), input.Get(), nullptr), "connect P010");
    if (!mpcbeOwnerTest)
    {
        Check(window->put_Owner(reinterpret_cast<OAHWND>(ownerWindow.handle)), "host owner after connection");
    }
    if (mpcbeOwnerTest)
    {
        ComPtr<IBasicVideo2> videoInfo;
        Check(renderer.As(&videoInfo), "MPC-BE IBasicVideo2 interface");
        long aspectX{0}, aspectY{0U};
        Check(videoInfo->GetPreferredAspectRatio(&aspectX, &aspectY), "MPC-BE video aspect ratio");
        if ((aspectX <= 0) || (aspectY <= 0) || (aspectX != aspectY))
        {
            std::exit(249);
        } // The pattern source uses square 64x64 video.
        OAHWND owner{0};
        Check(window->get_Owner(&owner), "MPC-BE retained owner");
        const HWND video{::FindWindowExW(ownerWindow.handle, nullptr, L"PlaceboRendererVideoWindow", nullptr)};
        if ((owner != reinterpret_cast<OAHWND>(ownerWindow.handle)) || !video ||
            (::GetWindowLongPtrW(video, GWL_STYLE) & WS_VISIBLE))
        {
            std::exit(253);
        }
        RECT parentClient{}, initialClient{};
        if (!::GetClientRect(ownerWindow.handle, &parentClient) || !::GetClientRect(video, &initialClient) ||
            (initialClient.right != parentClient.right) || (initialClient.bottom != parentClient.bottom))
        {
            std::puts("FAIL new video child does not initially fill its owner before being shown");
            std::exit(254);
        }
        std::puts("PASS new video child fills its owner before the first explicit placement");
        {
            // MPC-BE sizes its subtitle buffer right after SetWindowPosition and
            // only on size changes; it must have the device by then (issue 28).
            ComPtr<ISubRender11> subtitles;
            Check(renderer.As(&subtitles), "MPC-BE subtitle interface");
            ComPtr<SubtitleProbe> early;
            early.Attach(new SubtitleProbe);
            Check(subtitles->SetCallback11(early.Get()), "MPC-BE subtitle callback before playback");
            Check(window->SetWindowPosition(0, 0, 320, 240), "MPC-BE first window size");
            if (early->attached != 1U)
            {
                std::printf("FAIL subtitle device not attached before the first window size: attached=%u\n",
                            early->attached);
                std::exit(248);
            }
            Check(subtitles->SetCallback11(nullptr), "MPC-BE subtitle callback detach");
            std::puts("PASS MPC-BE subtitle device attached before the first window size");
        }
        for (const SIZE size : {SIZE{320, 240}, SIZE{960, 540}, SIZE{128, 128}})
        {
            Check(window->SetWindowPosition(0U, 0U, size.cx, size.cy), "MPC-BE video window resize");
            RECT client{};
            if (!::GetClientRect(video, &client) || (client.right != size.cx) || (client.bottom != size.cy))
            {
                std::exit(250);
            }
        }
        std::puts("PASS MPC-BE video identification, aspect ratio and repeated window resize");
        std::puts("PASS MPC-BE pre-connection owner retained; video embedded without showing a popup");
    }
    Check(window->put_AutoShow(OAFALSE), "disable autoshow");
    Check(window->put_Visible(OAFALSE), "hide test window");
    Check(window->SetWindowPosition(0, 0, 128, 128), "video size");
    if (measureTest || sparseTest)
    {
        Check(window->SetWindowPosition(40, 40, 640, 360), "measurement window size");
        Check(window->put_Visible(OATRUE), "show measurement test window");
    }
    ComPtr<IMediaControl> control;
    Check(graph.As(&control), "control");
    if (eosTest)
    {
        ComPtr<IMediaFilter> media;
        Check(graph.As(&media), "clock control");
        Check(media->SetSyncSource(nullptr), "unclocked exact-count test");
    }
    Check(control->Run(), "run");
    PlaceboStatus status;
    const DWORD start{::GetTickCount()};
    do
    {
        ::Sleep(20);
        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        Check(config->GetStatus(&status), "status");
    } while ((status.rendered < (stillTest    ? 1U
                                 : sparseTest ? 2U
                                              : 5U)) &&
             SUCCEEDED(sourceFailure.load()) && (::GetTickCount() - start < 10000U));
    if (stillTest)
    {
        // The loop above ends with the picture, or with nothing at the end of
        // the stream five seconds later.
        DWORD shown{::GetTickCount() - start};
        const bool ok{(status.rendered > 0U) && (shown < 2500U)};
        std::printf("%s a single picture without a following one: %llu shown after %lu ms\n",
                    ok ? "PASS" : "FAIL",
                    status.rendered,
                    shown);
        // Sent again after three seconds with its first time stamp: not late.
        const auto wait{[&](const DWORD until, const std::uint64_t more)
                        {
                            while ((::GetTickCount() - start < until) && (status.rendered < more))
                            {
                                ::Sleep(10);
                                MSG msg;
                                while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                                {
                                    ::TranslateMessage(&msg);
                                    ::DispatchMessageW(&msg);
                                }
                                Check(config->GetStatus(&status), "still status");
                            }
                        }};
        wait(2500, UINT64_MAX);
        const auto first{status.rendered};
        wait(6000, first + 1);
        const bool again{status.rendered > first};
        std::printf("%s the same picture sent again: %llu -> %llu shown after %lu ms\n",
                    again ? "PASS" : "FAIL",
                    first,
                    status.rendered,
                    ::GetTickCount() - start);
        control->Stop();
        return ok && again ? 0 : 70;
    }
    if (dvdTest)
    {
        // The Navigator finds buttons with the size in square pixels.
        ComPtr<IBasicVideo> video;
        Check(renderer.As(&video), "DVD video size");
        long width{0}, height{0U}, left{0U}, top{0U}, sourceWidth{0U}, sourceHeight{0U};
        Check(video->GetVideoSize(&width, &height), "DVD video size");
        Check(video->GetSourcePosition(&left, &top, &sourceWidth, &sourceHeight), "DVD source");
        const bool size{(width == 114U) && (height == 64U) && (sourceWidth == 114U) && (sourceHeight == 64U)};
        Check(video->SetSourcePosition(0, 0, 57, 64), "DVD half source");
        Check(video->GetSourcePosition(&left, &top, &sourceWidth, &sourceHeight), "DVD half source");
        const bool half{(left == 0) && (sourceWidth == 57) && (sourceHeight == 64)};
        Check(video->SetDefaultSourcePosition(), "DVD whole source");
        std::printf(
            "%s DVD size %ldx%ld, half the source %ld\n", size && half ? "PASS" : "FAIL", width, height, sourceWidth);
        // How far the source is ahead of the clock: the queues' length.
        const auto lead{[&](const DVD_DOMAIN domain)
                        {
                            dvdDomain = domain;
                            const DWORD from{::GetTickCount()};
                            while (::GetTickCount() - from < 2500U)
                            {
                                ::Sleep(10);
                                MSG msg;
                                while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                                {
                                    ::TranslateMessage(&msg);
                                    ::DispatchMessageW(&msg);
                                }
                            }
                            return static_cast<int>(dvdPictures * 1000U / 30U) -
                                   static_cast<int>(::GetTickCount() - start);
                        }};
        const int title{lead(DVD_DOMAIN_Title)}, menu{lead(DVD_DOMAIN_VideoTitleSetMenu)},
            after{lead(DVD_DOMAIN_Title)};
        const bool queues{(title - menu > 300) && (after - menu > 300)};
        std::printf("%s source ahead by %d ms in the title, %d ms in the menu, %d ms after it\n",
                    queues ? "PASS" : "FAIL",
                    title,
                    menu,
                    after);
        control->Stop();
        return size && half && queues ? 0U : 71U;
    }
    if (profileKeyTest)
    {
        // A profile's own key switches the playing video to it, pressed
        // again back to automatic. The key arrives as in the player: a
        // key press in the video window, looked up by the renderer.
        const auto pump{[](const DWORD ms)
                        {
                            const DWORD until{::GetTickCount() + ms};
                            do
                            {
                                MSG msg;
                                while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                                {
                                    ::TranslateMessage(&msg);
                                    ::DispatchMessageW(&msg);
                                }
                                ::Sleep(5);
                            } while (::GetTickCount() < until);
                        }};
        const auto profileRow{[&]
                              {
                                  void* data{nullptr};
                                  unsigned size{0U};
                                  if (FAILED(hostConfig->Flt_GetBin("statsText", &data, &size)) || !data)
                                  {
                                      return std::wstring();
                                  }
                                  const std::wstring text(static_cast<const wchar_t*>(data), size / sizeof(wchar_t));
                                  ::LocalFree(data);
                                  const auto at{text.find(L"Profile")};
                                  return at == std::wstring::npos ? std::wstring()
                                                                  : text.substr(at, text.find(L'\n', at) - at);
                              }};
        const HWND video{::FindWindowExW(ownerWindow.handle, nullptr, L"PlaceboRendererVideoWindow", nullptr)};
        Check(video ? S_OK : E_FAIL, "video window");
        Check(hostConfig->Flt_SetBool("statsEnable", true), "statistics on");
        ContentProfiles::Profile anime;
        anime.name = L"Anime";
        anime.folders = {L"Z:\\No Such Folder"};
        Check(ContentProfiles::Save(anime) && (Shortcuts::AssignProfile(L"Anime", VK_F7) < 0) ? S_OK : E_FAIL,
              "profile with its own key");
        pump(1100); // the renderer reads keys at most once a second
        const auto waitRow{[&](const auto& ready)
                           {
                               std::wstring row;
                               const DWORD until{::GetTickCount() + 2500U};
                               do
                               {
                                   pump(50);
                                   row = profileRow();
                               } while (!ready(row) && (::GetTickCount() < until));
                               return row;
                           }};
        const auto before{profileRow()};
        ::PostMessageW(video, WM_KEYDOWN, VK_F7, 1);
        auto chosen{
            waitRow([](const std::wstring& row) { return row.find(L"Anime (shortcut)") != std::wstring::npos; })};
        ::PostMessageW(video, WM_KEYDOWN, VK_F7, 1);
        auto back{waitRow([](const std::wstring& row) { return row.find(L"Anime") == std::wstring::npos; })};
        // Main's key: Main for this file, pressed again automatic.
        Check(Shortcuts::Assign(Shortcuts::Action::MainProfile, VK_F8) < 0 ? S_OK : E_FAIL, "Main's own key");
        pump(1100);
        ::PostMessageW(video, WM_KEYDOWN, VK_F8, 1);
        const auto mainRow{
            waitRow([](const std::wstring& row) { return row.find(L"Main (shortcut)") != std::wstring::npos; })};
        ::PostMessageW(video, WM_KEYDOWN, VK_F8, 1);
        auto automatic{waitRow([](const std::wstring& row) { return row.find(L"(shortcut)") == std::wstring::npos; })};
        const bool ok{
            (before.find(L"Anime") == std::wstring::npos) && (chosen.find(L"Anime (shortcut)") != std::wstring::npos) &&
            (back.find(L"Anime") == std::wstring::npos) && (mainRow.find(L"Main (shortcut)") != std::wstring::npos) &&
            (automatic.find(L"(shortcut)") == std::wstring::npos)};
        std::printf("%s profile key: \"%ls\" -> \"%ls\" -> \"%ls\"; Main key: \"%ls\" -> \"%ls\"\n",
                    ok ? "PASS" : "FAIL",
                    before.c_str(),
                    chosen.c_str(),
                    back.c_str(),
                    mainRow.c_str(),
                    automatic.c_str());
        control->Stop();
        return ok ? 0 : 68;
    }
    if (controlTest)
    {
        // A remote app finds the channel by class and process ID and talks to
        // it with WM_COPYDATA, as MPC-HC's slave mode does.
        WNDCLASSW type{};
        type.lpfnWndProc = [](const HWND h, const UINT msg, const WPARAM w, const LPARAM l) -> LRESULT
        {
            if (msg != WM_COPYDATA)
            {
                return DefWindowProcW(h, msg, w, l);
            }
            const auto* data{reinterpret_cast<const COPYDATASTRUCT*>(l)};
            controlReply.assign(static_cast<const char*>(data->lpData), data->cbData);
            if (data->dwData != 7)
            {
                controlReply = "wrong dwData";
            }
            return TRUE;
        };
        type.hInstance = ::GetModuleHandleW(nullptr);
        type.lpszClassName = L"FrankyControlTestClient";
        ::RegisterClassW(&type);
        const HWND client{::CreateWindowExW(
            0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr)};
        const HWND channel{::FindWindowExW(
            HWND_MESSAGE, nullptr, L"FrankyRendererControl", std::to_wstring(::GetCurrentProcessId()).c_str())};
        if (!client || !channel)
        {
            std::puts("FAIL control channel window not found");
            return 69;
        }
        const auto ask{
            [&](const std::string& command)
            {
                controlReply = "no reply";
                COPYDATASTRUCT data{7U, static_cast<DWORD>(command.size()), const_cast<char*>(command.data())};
                ::SendMessageW(channel, WM_COPYDATA, reinterpret_cast<WPARAM>(client), reinterpret_cast<LPARAM>(&data));
                return controlReply;
            }};
        auto has{[](const std::string& text, const char* const part) { return text.find(part) != std::string::npos; }};
        auto saturation{[&]
                        {
                            PlaceboSettings now;
                            Check(config->GetSettings(&now), "read settings");
                            return now.saturation;
                        }};
        std::vector<std::string> failures;
        const auto expect{[&](const bool ok, const std::string& what, const std::string& got)
                          {
                              if (!ok)
                              {
                                  failures.push_back(what + ": \"" + got + "\"");
                              }
                          }};
        // Status with Ctrl+J hidden still carries its rows.
        auto channelStatus{ask("status")};
        expect(has(channelStatus, "playing=1\n") && has(channelStatus, "state=running\n") &&
                   has(channelStatus, "editing=0\n") && has(channelStatus, "\nratio=") &&
                   has(channelStatus, "\nposition=") && has(channelStatus, "\nduration=") &&
                   has(channelStatus, "profile=Main\n") && has(channelStatus, "profileChoice=automatic\n") &&
                   has(channelStatus, "[Video]\n") && has(channelStatus, "\nSize="),
               "status",
               channelStatus);
        const float original{saturation()};
        const auto value{ask("get Renderer.saturation")};
        expect(value == "Renderer.saturation=" + std::to_string(static_cast<int>(original)) + "\n", "get", value);
        expect(has(ask("get"), "\nRenderer.saturation="), "get all", "");
        // set applies at once; revert puts the opening value back.
        auto reply{ask("set Renderer.saturation=0.5")};
        expect((reply == "ok") && (saturation() == 0.5f) && has(ask("status"), "editing=1\n"), "set", reply);
        reply = ask("revert");
        expect((reply == "ok") && (saturation() == original) && has(ask("status"), "editing=0\n"), "revert", reply);
        // commit keeps it.
        reply = ask("SET  Renderer.saturation = 0.75 ");
        ask("commit");
        expect((reply == "ok") && (saturation() == 0.75f) && has(ask("status"), "editing=0\n"), "commit", reply);
        ask("revert");
        expect(saturation() == 0.75f, "revert after commit", "");
        // Wrong requests change nothing.
        expect(ask("set Renderer.saturation=abc") == "error invalid value", "invalid value", controlReply);
        expect(ask("set Renderer.deband=2") == "error value out of range", "out of range", controlReply);
        expect(ask("set Renderer.nothing=1") == "error unknown setting", "unknown setting", controlReply);
        expect(ask("set Renderer.saturation") == "error expected Section.key=value", "missing value", controlReply);
        expect(ask("get Nothing.here") == "error unknown setting", "get unknown", controlReply);
        expect(ask("dance") == "error unknown command", "unknown command", controlReply);
        expect(ask("profile Nothing") == "error unknown profile", "unknown profile", controlReply);
        expect((saturation() == 0.75f) && has(ask("status"), "editing=0\n"), "unchanged after errors", "");
        // A chosen profile takes the edits; revert restores the profile too.
        ContentProfiles::Profile anime;
        anime.name = L"Anime";
        anime.folders = {L"Z:\\No Such Folder"};
        Check(ContentProfiles::Save(anime) ? S_OK : E_FAIL, "profile");
        reply = ask("profile anime");
        channelStatus = ask("status");
        expect((reply == "ok") && has(channelStatus, "profile=Anime\n") && has(channelStatus, "profileChoice=chosen\n"),
               "profile",
               channelStatus);
        reply = ask("set Renderer.saturation=1.25");
        const auto stored{[&]
                          {
                              const auto profiles{ContentProfiles::Load()};
                              const auto* const found{ContentProfiles::Find(profiles, L"Anime")};
                              const auto entry{found ? found->overrides.find({"Renderer", "saturation"})
                                                     : SettingsIni::Entries::const_iterator{}};
                              return (found && (entry != found->overrides.end())) ? entry->second : std::string("none");
                          }};
        expect((reply == "ok") && (stored() == "1.25") && (saturation() == 0.75f) &&
                   (ask("get Renderer.saturation") == "Renderer.saturation=1.25\n"),
               "set in profile",
               stored());
        ask("revert");
        expect(stored() == "none", "revert profile", stored());
        reply = ask("profile");
        channelStatus = ask("status");
        expect((reply == "ok") && has(channelStatus, "profile=Main\n") &&
                   has(channelStatus, "profileChoice=automatic\n"),
               "automatic",
               channelStatus);
        // The profiles a remote app can offer, and the shortcut actions.
        auto profileList{ask("profiles")};
        expect(profileList == "profile=Main\nprofile=Anime\n", "profiles", profileList);
        profileList = ask("shortcut");
        expect(has(profileList, "shortcut=Statistics\n") && has(profileList, "shortcut=ResetStatistics\n"),
               "shortcuts",
               profileList);
        expect(ask("shortcut Nothing") == "error unknown shortcut", "unknown shortcut", controlReply);
        reply = ask("shortcut statistics");
        bool shown{false};
        for (int i{0}; (i < 50) && !shown; ++i)
        {
            MSG msg;
            while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
            {
                ::DispatchMessageW(&msg);
            }
            ::Sleep(20);
            bool visible{false};
            shown = SUCCEEDED(hostConfig->Flt_GetBool("statsEnable", &visible)) && visible;
        }
        expect((reply == "ok") && shown, "shortcut runs", reply);
        // What a setting accepts, in Settings.ini form.
        auto choices{ask("choices Scaling.upscaler.filter")};
        expect(has(choices, "type=choice\n") && has(choices, "option=\"ewa_lanczos\"\t") &&
                   has(choices, "option=\"auto\"\t"),
               "choices of a list",
               choices);
        choices = ask("choices Renderer.saturation");
        expect(has(choices, "type=number\n") && has(choices, "minimum=") && has(choices, "maximum=") &&
                   has(choices, "step="),
               "choices of a number",
               choices);
        choices = ask("choices Renderer.deband");
        expect(has(choices, "type=switch\n") && has(choices, "option=0\tOff\n") && has(choices, "option=1\tOn\n"),
               "choices of a switch",
               choices);
        expect(has(ask("choices Renderer.iccPath"), "type=text\n"), "choices of a path", controlReply);
        expect(ask("choices Nothing.here") == "error unknown setting", "choices unknown", controlReply);
        for (const auto& failure : failures)
        {
            std::printf("FAIL control %s\n", failure.c_str());
        }
        if (failures.empty())
        {
            std::puts("PASS control channel: status, get, set, commit, revert, profile(s), choices, shortcut, errors");
        }
        ::DestroyWindow(client);
        control->Stop();
        return failures.empty() ? 0 : 69;
    }
    if (sparseTest)
    {
        // Issue 54: between frames seconds apart, a resize, Ctrl+J and the
        // statistics must not wait for the next frame.
        const auto pump{[](const DWORD ms)
                        {
                            const DWORD until{::GetTickCount() + ms};
                            do
                            {
                                MSG msg;
                                while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                                {
                                    ::TranslateMessage(&msg);
                                    ::DispatchMessageW(&msg);
                                }
                                ::Sleep(5);
                            } while (::GetTickCount() < until);
                        }};
        const auto presents{[&]
                            {
                                __int64 count{0};
                                Check(hostConfig->Flt_GetInt64("placeboStatsSubmissions", &count), "presents");
                                return count;
                            }};
        const HWND video{::FindWindowExW(ownerWindow.handle, nullptr, L"PlaceboRendererVideoWindow", nullptr)};
        if (!video || (status.rendered < 2))
        {
            std::puts("FAIL no first sparse frame or video window");
            return 66;
        }
        if (motionTest)
        {
            // Smooth Motion buffers pictures; a gap in the timeline must show
            // them, not discard them (MPC-BE stayed black, issue 54). Its
            // ticks keep counting after the last picture, so the redraw
            // counts below apply without Smooth Motion only.
            std::printf("PASS Smooth Motion shows pictures before a gap in the timeline: %llu shown\n",
                        status.rendered);
            control->Stop();
            return 0;
        }
        // Resize right after the frame, as in the report: the repaint is first
        // left to the next frame, which is 8 s away.
        const auto frames{status.rendered};
        auto before{presents()};
        Check(window->SetWindowPosition(40, 40, 800, 450), "resize between sparse frames");
        pump(700);
        const auto resized{presents() - before};
        before = presents();
        ::PostMessageW(video, StatisticsKey::ActionMessage, static_cast<WPARAM>(Shortcuts::Action::Statistics), 0);
        pump(700);
        const auto toggled{presents() - before};
        before = presents();
        pump(1500);
        const auto refreshed{presents() - before};
        ::PostMessageW(video, StatisticsKey::ActionMessage, static_cast<WPARAM>(Shortcuts::Action::Statistics), 0);
        pump(700);
        before = presents();
        pump(1000);
        auto hidden{presents() - before};
        Check(config->GetStatus(&status), "status between sparse frames");
        const bool noFrame{status.rendered == frames};
        const bool ok{noFrame && (resized > 0) && (toggled > 0) && (refreshed >= 2) && (hidden == 0)};
        std::printf("%s between frames 8 s apart: resize %lld, Ctrl+J %lld, statistics %lld in 1.5 s, hidden "
                    "%lld in 1 s redraws; frames %llu -> %llu\n",
                    ok ? "PASS" : "FAIL",
                    resized,
                    toggled,
                    refreshed,
                    hidden,
                    frames,
                    status.rendered);
        control->Stop();
        return ok ? 0 : 67;
    }
    if (frameStepTest)
    {
        // MPC-HC/BE step with the graph's IVideoFrameStep (Ctrl+Right): the
        // renderer must show exactly the next source frame and keep it while
        // paused, with fields and Smooth Motion ticks counted per frame.
        const auto pump{[](const DWORD ms)
                        {
                            const DWORD until{::GetTickCount() + ms};
                            do
                            {
                                MSG msg;
                                while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                                {
                                    ::TranslateMessage(&msg);
                                    ::DispatchMessageW(&msg);
                                }
                                ::Sleep(5);
                            } while (::GetTickCount() < until);
                        }};
        ComPtr<IVideoFrameStep> step;
        ComPtr<IMediaEvent> events;
        Check(graph.As(&step), "frame step interface");
        Check(graph.As(&events), "graph events");
        Check(control->Pause(), "pause before stepping");
        OAFilterState state{State_Running};
        Check(control->GetState(3000, &state), "paused state");
        pump(300);
        if ((step->CanStep(0, nullptr) != S_OK) || (step->CanStep(1, nullptr) != S_OK))
        {
            std::puts("FAIL the graph cannot step frames with this renderer");
            return 60;
        }
        const auto shown{[&]
                         {
                             __int64 at{0};
                             Check(hostConfig->Flt_GetInt64("placeboFrameStart", &at), "frame on screen");
                             return at;
                         }};
        const auto waitStep{[&]
                            {
                                const DWORD until{::GetTickCount() + 5000U};
                                while (::GetTickCount() < until)
                                {
                                    long code{0};
                                    LONG_PTR first{0}, second{0};
                                    if (events->GetEvent(&code, &first, &second, 10) == S_OK)
                                    {
                                        events->FreeEventParams(code, first, second);
                                        if (code == EC_STEP_COMPLETE)
                                        {
                                            return true;
                                        }
                                    }
                                    pump(0);
                                }
                                return false;
                            }};
        const REFERENCE_TIME frame{333333};
        for (int round{0}; round < 6; ++round)
        {
            const DWORD frames{round == 5U ? 2U : 1U};
            const auto before{shown()};
            Check(step->Step(frames, nullptr), "step");
            if (!waitStep())
            {
                std::printf("FAIL no EC_STEP_COMPLETE for step %d\n", round + 1);
                return 61;
            }
            Check(control->GetState(3000, &state), "state after step");
            const auto after{shown()};
            pump(400); // the next picture must not follow while paused
            auto later{shown()};
            const auto moved{after - before};
            // Smooth Motion shows ticks inside a frame: compare source frame numbers.
            const bool exact{((after / frame - before / frame) == static_cast<__int64>(frames)) && (moved > 0U)};
            std::printf("%s step %d (%lu frame%s): %.1f -> %.1f ms, still %.1f ms after 400 ms, state %ld\n",
                        exact && (later == after) && (state == State_Paused) ? "PASS" : "FAIL",
                        round + 1U,
                        static_cast<unsigned long>(frames),
                        frames > 1U ? "s" : "",
                        before / 1e4,
                        after / 1e4,
                        later / 1e4,
                        static_cast<long>(state));
            if (!exact || (later != after) || (state != State_Paused))
            {
                return 62;
            }
        }
        // Playing on after stepping starts at the held picture.
        const auto stepped{shown()};
        Check(control->Run(), "run after stepping");
        pump(300);
        if (shown() <= stepped)
        {
            std::puts("FAIL playback did not continue after stepping");
            return 63;
        }
        std::puts("PASS playback continues after frame stepping");
        control->Stop();
        return 0;
    }
    if (mixedFields)
    {
        // Pictures must keep coming although their flags change every frame.
        const auto first{status.rendered};
        ::Sleep(1500);
        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
        {
            ::DispatchMessageW(&msg);
        }
        Check(config->GetStatus(&status), "status after changing field flags");
        std::printf("%s %s with %s: %llu pictures shown (%llu more in 1.5 s), %llu fields, %llu mixed\n",
                    ((status.rendered >= 5) && (status.rendered > first)) ? "PASS" : "FAIL",
                    motionTest ? "Smooth Motion" : "playback",
                    (mixedFields == 1) ? "changing woven/field pictures"
                    : mixedFields == 2 ? "changing field order"
                                       : "one field's duration per frame",
                    status.rendered,
                    status.rendered - first,
                    status.deinterlacedFields,
                    status.mixedFrames);
        control->Stop();
        return (status.rendered >= 5) && (status.rendered > first) ? 0 : 50;
    }
    if (::GetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", nullptr, 0) && !eosTest)
    {
        // PotPlayer's Preferences > Video renderer opens the settings through a
        // second renderer without a video; its changes reach the playing one.
        ComPtr<IBaseFilter> settingsOnly;
        Check(factory->CreateInstance(nullptr, IID_PPV_ARGS(&settingsOnly)), "settings-only renderer");
        ComPtr<IPlaceboSettings> settingsConfig;
        Check(settingsOnly.As(&settingsConfig), "settings-only interface");
        PlaceboSettings shown{}, playing{}, after{};
        Check(settingsConfig->GetSettings(&shown), "settings-only read");
        Check(config->GetSettings(&playing), "playing read");
        if (std::wcscmp(shown.displayProfile.data(), playing.displayProfile.data()) ||
            (shown.brightness != playing.brightness))
        {
            std::puts("FAIL settings-only renderer shows the playing renderer's settings");
            ::ExitProcess(1);
        }
        shown.brightness = playing.brightness > .5f ? playing.brightness - .1f : playing.brightness + .1f;
        Check(settingsConfig->SetSettings(&shown), "settings-only change");
        Check(config->GetSettings(&after), "playing read after change");
        if (after.brightness != shown.brightness)
        {
            std::printf("FAIL settings-only change reaches the playing renderer: %.3f\n",
                        static_cast<double>(after.brightness));
            ::ExitProcess(1);
        }
        Check(settingsConfig->SetSettings(&playing), "settings-only restore");
        std::puts("PASS settings opened without a video apply live to the playing renderer");
    }
    if (rtxTest)
    {
        __int64 processed{0};
        Check(hostConfig->Flt_GetInt64("placeboStatsRtxFrames", &processed), "RTX processing counter");
        if (processed <= 0)
        {
            std::printf("FAIL RTX driver processing counter=%lld\n", processed);
            ::ExitProcess(1);
        }
        std::printf("PASS RTX DirectShow driver path: submitted=%lld\n", processed);
    }
    if (rtxHdrTest)
    {
        // SDR test video with Windows HDR on: the driver converts every frame.
        __int64 processed{0};
        Check(hostConfig->Flt_GetInt64("placeboStatsRtxFrames", &processed), "RTX HDR processing counter");
        if (processed <= 0)
        {
            std::printf("FAIL RTX Video HDR DirectShow path (needs Windows HDR on): counter=%lld\n", processed);
            ::ExitProcess(1);
        }
        std::printf("PASS RTX Video HDR DirectShow path: submitted=%lld\n", processed);
        control->Stop();
        return 0;
    }
    if (startupTest)
    {
        __int64 cached{0}, objects{0};
        Check(hostConfig->Flt_GetInt64("placeboShaderCacheLoaded", &cached), "cache loaded");
        Check(hostConfig->Flt_GetInt64("placeboShaderCacheObjects", &objects), "cache objects");
        std::printf("STARTUP shader cache loaded=%lld objects=%lld\n", cached, objects);
        int raw{0};
        __int64 sum{0}, confirmed{0};
        Check(startupQuality->get_FramesDroppedInRenderer(&raw), "startup raw drops");
        Check(hostConfig->Flt_GetInt64("placeboStatsDrops", &sum), "startup accumulated drops");
        Check(hostConfig->Flt_GetInt64("placeboStatsConfirmed", &confirmed), "startup display feedback");
        std::printf("STARTUP after %lu ms, video window intentionally hidden=%d: renderer outputs=%llu DXGI "
                    "confirmed=%lld raw drops=%d accumulated=%lld\n",
                    ::GetTickCount() - start,
                    !measureTest,
                    status.rendered,
                    confirmed,
                    raw,
                    sum);
        // Pause freezes the scheduler, making raw and accumulated snapshots
        // comparable without racing another output on the source thread.
        Check(control->Pause(), "startup freeze");
        OAFilterState frozen;
        Check(control->GetState(3000, &frozen), "startup frozen state");
        Check(startupQuality->get_FramesDroppedInRenderer(&raw), "frozen raw drops");
        Check(hostConfig->Flt_GetInt64("placeboStatsDrops", &sum), "frozen accumulated drops");
        double cpuMs{0}, gpuMs{0};
        Check(hostConfig->Flt_GetDouble("placeboStatsRenderCpuMs", &cpuMs), "startup CPU render time");
        const auto gpuResult{hostConfig->Flt_GetDouble("placeboStatsRenderGpuMs", &gpuMs)};
        std::printf("STARTUP frozen raw=%d accumulated=%lld difference=%lld render CPU average=%.3fms GPU "
                    "average=%.3fms GPU result=%08lX\n",
                    raw,
                    sum,
                    sum - raw,
                    cpuMs,
                    gpuMs,
                    static_cast<unsigned long>(gpuResult));
        if (sum > raw)
        {
            std::exit(109);
        }
        Check(control->Run(), "startup resume and capture final raw epoch");
        Check(hostConfig->Flt_GetInt64("placeboStatsDrops", &sum), "retained startup total");
        if (sum < raw)
        {
            std::exit(110);
        }
        std::printf("STARTUP prior raw=%d retained after restart=%lld\n", raw, sum);
    }
    if (status.rendered < 5)
    {
        ComPtr<IMediaEvent> events;
        if (SUCCEEDED(graph.As(&events)))
        {
            long code{0};
            LONG_PTR a{0}, b{0};
            while (events->GetEvent(&code, &a, &b, 0) == S_OK)
            {
                std::printf("Graph event %ld, parameter %08llX\n", code, static_cast<unsigned long long>(a));
                events->FreeEventParams(code, a, b);
            }
        }
        std::printf("FAIL no rendered frames, count=%llu fields=%llu result %08lX\n",
                    status.rendered,
                    status.deinterlacedFields,
                    static_cast<unsigned long>(status.lastResult));
        control->Stop();
        return 2;
    }
    if (hardware && (status.hardwareFrames < 5))
    {
        std::printf("FAIL D3D11 sample branch not used\n");
        control->Stop();
        return 8;
    }
    if (!eosTest && interlacedTest && (!weaveTest || forceBffTest) && (status.deinterlacedFields < 5))
    {
        std::printf("FAIL timed stream bypassed deinterlacing\n");
        return 19;
    }
    if ((!interlacedTest || (weaveTest && !forceBffTest)) && status.deinterlacedFields)
    {
        std::printf("FAIL progressive samples deinterlaced\n");
        return 20;
    }
    if (eosTest)
    {
        ComPtr<IMediaEvent> events;
        Check(graph.As(&events), "EOS events");
        long event{0};
        Check(events->WaitForCompletion(5000, &event), "complete deinterlaced stream");
        Check(config->GetStatus(&status), "EOS final count");
        PlaceboDiagnostics motion;
        Check(renderer.As(&filterDecoder), "renderer still valid");
        ComPtr<IPlaceboDiagnostics> motionInfo;
        Check(renderer.As(&motionInfo), "motion diagnostics");
        Check(motionInfo->GetDiagnostics(&motion), "final motion diagnostics");
        std::uint64_t expected{motionTest && (motion.displayHz > 0U)
                                   ? static_cast<std::uint64_t>(std::ceil(1999998. * motion.displayHz / 1e7 - 1e-5))
                               : interlacedTest && (!weaveTest || forceBffTest) ? 12U
                                                                                : 6U};
        if ((status.rendered != expected) ||
            (status.deinterlacedFields != ((interlacedTest && (!weaveTest || forceBffTest)) ? expected : 0U)) ||
            (motionTest && !status.mixedFrames))
        {
            std::printf("FAIL final fields lost/duplicated: frames=%llu fields=%llu expected=%llu\n",
                        status.rendered,
                        status.deinterlacedFields,
                        expected);
            return 18;
        }
        if (motionTest)
        {
            std::printf("PASS Smooth Motion %llu mixed outputs, display %.6f Hz, final timeline and EOS\n",
                        status.mixedFrames,
                        motion.displayHz);
        }
        Check(control->Stop(), "EOS stop");
        std::printf("PASS exact EOS drain: %llu outputs, fields=%llu, %s %s\n",
                    status.rendered,
                    status.deinterlacedFields,
                    bottomFirst ? "BFF" : "TFF",
                    yadifTest ? "Yadif" : "Bwdif");
        return 0;
    }
    // Every sample carries HDR values; an SDR video must ignore them (issue 90).
    if ((status.masteringMaxNits != (hdrSourceTest ? 1000 : 0)) ||
        (std::abs(status.masteringMinNits - (hdrSourceTest ? .0001f : 0)) > .000001f) ||
        (status.maxCLL != (hdrSourceTest ? 1200 : 0)) || (status.maxFALL != (hdrSourceTest ? 400 : 0)))
    {
        std::printf("FAIL HDR side data, expected only for HDR video: %.1f %.6f %.1f %.1f\n",
                    status.masteringMaxNits,
                    status.masteringMinNits,
                    status.maxCLL,
                    status.maxFALL);
        control->Stop();
        return 15;
    }
    ComPtr<IPlaceboDiagnostics> diagnosticConfig;
    if (snapshotTest)
    {
        ComPtr<IBasicVideo> video;
        Check(renderer.As(&video), "snapshot interface");
        long size{0};
        Check(video->GetCurrentImage(&size, nullptr), "snapshot size for P010 input");
        const long expected{sizeof(BITMAPINFOHEADER) + 64U * 64U * 4U};
        if (size != expected)
        {
            std::exit(254);
        }
        std::vector<long> image((size + sizeof(long) - 1U) / sizeof(long));
        long insufficient{size - 1};
        if ((video->GetCurrentImage(&insufficient, image.data()) != E_OUTOFMEMORY) || (insufficient != expected))
        {
            std::exit(255);
        }
        Check(video->GetCurrentImage(&size, image.data()), "snapshot while playing");
        const auto* const header{reinterpret_cast<const BITMAPINFOHEADER*>(image.data())};
        if ((header->biWidth != 64) || (header->biHeight != -64) || (header->biBitCount != 32) ||
            (header->biCompression != BI_RGB) || (header->biSizeImage != 64 * 64 * 4))
        {
            std::exit(256);
        }
        const auto* const pixels{reinterpret_cast<const BYTE*>(image.data()) + sizeof(BITMAPINFOHEADER)};
        bool nonblack{false};
        for (int i{0}; i < 64 * 64; ++i)
        {
            nonblack |= pixels[i * 4U] || pixels[i * 4U + 1U] || pixels[i * 4U + 2U];
            if (pixels[i * 4U + 3U] != 255U)
            {
                std::exit(257);
            }
        }
        if (!nonblack)
        {
            std::exit(258);
        }
        Check(control->Pause(), "pause for snapshot");
        OAFilterState paused;
        Check(control->GetState(5000, &paused), "snapshot paused state");
        if (paused != State_Paused)
        {
            std::exit(259);
        }
        Check(video->GetCurrentImage(&size, image.data()), "snapshot while paused");
        Check(control->Run(), "resume after snapshot");
        std::puts("PASS snapshot: P010 input to BGRA DIB, exact buffer size, playing and paused");
        Check(control->Stop(), "stop snapshot test");
        return 0;
    }
    Check(renderer.As(&diagnosticConfig), "diagnostics interface");
    PlaceboDiagnostics actual;
    Check(diagnosticConfig->GetDiagnostics(&actual), "diagnostics snapshot");
    if (sharpenTest && (actual.sharpenState != 1))
    {
        std::exit(53);
    }
    if (!actual.haveVideo || (actual.width != 64U) || (actual.height != 64U) || (!!actual.directGpu != hardware) ||
        (actual.frames == 0U) || (actual.sourcePeak != (hdrSourceTest ? 1000U : 0U)))
    {
        std::exit(30);
    }
    actual.size = 0U;
    if (SUCCEEDED(diagnosticConfig->GetDiagnostics(&actual)))
    {
        std::exit(31);
    }
    std::printf(
        "PASS diagnostics: actual input size, GPU/CPU path, source metadata, frame count and buffer size validation\n");
    std::printf("PASS allocator HDR metadata, recycled samples cleared: %s\n",
                hdrSourceTest ? "mastering 1000 nits and MaxCLL/MaxFALL reach the renderer"
                              : "ignored for an SDR video");
    if (hdrSourceTest)
    {
        Check(control->Stop(), "stop HDR source test");
        return 0;
    }
    if (hardware)
    {
        std::printf(
            "PASS decoder device negotiation, array texture slice 1 (bind %u), GPU sample branch (%llu frames)\n",
            textureBind,
            status.hardwareFrames);
    }
    if (sharpenTest)
    {
        for (const bool enabled : {false, true})
        {
            settings.adaptiveSharpen = enabled;
            Check(config->SetSettings(&settings), "live sharpen toggle");
            const DWORD deadline{::GetTickCount()};
            bool matched{false};
            do
            {
                ::Sleep(10);
                MSG msg;
                while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                {
                    ::TranslateMessage(&msg);
                    ::DispatchMessageW(&msg);
                }
                actual = {};
                Check(diagnosticConfig->GetDiagnostics(&actual), "live sharpen diagnostics");
                matched = (actual.sharpenState == (enabled ? 1 : 0)) && actual.haveVideo;
            } while (!matched && (::GetTickCount() - deadline < 5000U));
            if (!matched)
            {
                std::puts("FAIL live shader toggle stalled or not applied");
                return 54;
            }
        }
        std::puts("PASS live Adaptive Sharpen off/on without stopping playback");
    }
    if (motionTest)
    {
        for (const bool enabled : {false, true})
        {
            settings.smoothMotion = enabled;
            Check(config->SetSettings(&settings), "live smooth motion toggle");
            const DWORD deadline{::GetTickCount()};
            bool matched{false};
            do
            {
                ::Sleep(10);
                MSG msg;
                while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                {
                    ::TranslateMessage(&msg);
                    ::DispatchMessageW(&msg);
                }
                actual = {};
                Check(diagnosticConfig->GetDiagnostics(&actual), "live motion diagnostics");
                matched = (!!actual.smoothMotion == enabled) && actual.haveVideo;
            } while (!matched && (::GetTickCount() - deadline < 5000U));
            if (!matched)
            {
                std::puts("FAIL live smooth motion toggle stalled or not applied");
                return 40;
            }
        }
        std::puts("PASS live Smooth Motion off/on without stopping playback");
    }
    if (queueChangeTest)
    {
        // Larger queues, then back to the defaults, while playing.
        for (const auto [cpu, gpu] : {std::pair{32, 16}, std::pair{16, 8}, std::pair{32, 16}, std::pair{16, 8}})
        {
            settings.cpuQueue = cpu;
            settings.gpuQueue = gpu;
            Check(config->SetSettings(&settings), "live queue change");
            UINT64 before{0U};
            for (int step{0}; step < 150; ++step)
            {
                ::Sleep(10);
                MSG msg;
                while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                {
                    ::TranslateMessage(&msg);
                    ::DispatchMessageW(&msg);
                }
                if (step == 50)
                {
                    actual = {};
                    Check(diagnosticConfig->GetDiagnostics(&actual), "queue change diagnostics");
                    before = actual.frames;
                }
            }
            actual = {};
            Check(diagnosticConfig->GetDiagnostics(&actual), "queue change diagnostics");
            std::printf("queue change cpu=%d gpu=%d frames %llu -> %llu\n",
                        cpu,
                        gpu,
                        static_cast<unsigned long long>(before),
                        static_cast<unsigned long long>(actual.frames));
            if (actual.frames < before + 10U)
            {
                std::puts("FAIL live queue change stalled playback");
                return 57;
            }
            // A smaller GPU Queue gives up its extra pictures within a second
            // (one more while a new picture waits for the shown one).
            __int64 gpuQueued{0};
            Check(hostConfig->Flt_GetInt64("placeboStatsGpuQueued", &gpuQueued), "GPU Queue fill");
            std::printf("queue change gpu fill %lld\n", gpuQueued);
            if (motionTest && (gpuQueued > gpu + 1))
            {
                std::puts("FAIL smaller GPU Queue kept its extra pictures");
                return 58;
            }
        }
        std::puts("PASS live CPU/GPU Queue change without stalling playback");
    }
    if (measureTest)
    {
        // Windows confirms presents of a small background window only now and
        // then (often no valid sync time); give it time instead of failing.
        // A few confirmed presents prove the feedback reaches the measurement.
        constexpr __int64 wanted{10};
        const auto deadline{::GetTickCount64() + 15000U};
        __int64 confirmed{0};
        do
        {
            MSG msg;
            while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
            {
                ::TranslateMessage(&msg);
                ::DispatchMessageW(&msg);
            }
            ::Sleep(10);
            Check(hostConfig->Flt_GetInt64("placeboStatsConfirmed", &confirmed), "confirmed presentation feedback");
        } while ((confirmed < wanted) && (::GetTickCount64() < deadline));
        __int64 glitches{0}, repeats{0};
        double gpuMs{0};
        Check(hostConfig->Flt_GetInt64("placeboStatsGlitches", &glitches), "clocked DXGI glitch counter");
        Check(hostConfig->Flt_GetInt64("placeboStatsRepeats", &repeats), "clocked DXGI repeat counter");
        Check(hostConfig->Flt_GetDouble("placeboStatsRenderGpuMs", &gpuMs), "asynchronous render GPU measurement");
        if ((confirmed < wanted) || (gpuMs <= 0))
        {
            std::printf(
                "FAIL DXGI presentation feedback: %lld of %lld confirmed, GPU=%.3fms\n", confirmed, wanted, gpuMs);
            std::fflush(stdout);
            std::exit(107);
        }
        std::printf(
            "PASS actual DirectShow reference clock -> DXGI: %lld confirmed, repeats=%lld glitches=%lld GPU=%.3fms\n",
            confirmed,
            repeats,
            glitches,
            gpuMs);
        // Toggling the statistics overlay during playback must not present
        // extra frames: each one counted as a repeat, glitch or drop.
        ComPtr<IQualProp> quality;
        Check(renderer->QueryInterface(IID_IQualProp, reinterpret_cast<void**>(quality.GetAddressOf())),
              "toggle quality interface");
        int droppedBefore{0}, droppedAfter{0};
        __int64 repeatsAfter{0}, glitchesAfter{0};
        Check(quality->get_FramesDroppedInRenderer(&droppedBefore), "drops before statistics toggles");
        for (int toggle{0}; toggle < 10; ++toggle)
        {
            Check(hostConfig->Flt_SetBool("statsEnable", toggle % 2 == 0), "toggle statistics while playing");
            const auto until{::GetTickCount64() + 80U};
            while (::GetTickCount64() < until)
            {
                MSG msg;
                while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                {
                    ::TranslateMessage(&msg);
                    ::DispatchMessageW(&msg);
                }
                ::Sleep(5);
            }
        }
        Check(hostConfig->Flt_SetBool("statsEnable", false), "statistics off after toggles");
        Check(quality->get_FramesDroppedInRenderer(&droppedAfter), "drops after statistics toggles");
        Check(hostConfig->Flt_GetInt64("placeboStatsRepeats", &repeatsAfter), "repeats after statistics toggles");
        Check(hostConfig->Flt_GetInt64("placeboStatsGlitches", &glitchesAfter), "glitches after statistics toggles");
        std::printf("MEASURE 10 statistics toggles while playing: repeats +%lld glitches +%lld drops +%d\n",
                    repeatsAfter - repeats,
                    glitchesAfter - glitches,
                    droppedAfter - droppedBefore);
    }
    if (hiccupTest && measureTest)
    {
        // Twelve seconds of a decoder that stalls 250 ms every sixtieth picture.
        ComPtr<IQualProp> quality;
        Check(renderer->QueryInterface(IID_IQualProp, reinterpret_cast<void**>(quality.GetAddressOf())),
              "hiccup quality interface");
        const auto pumpFor{[](const DWORD ms)
                           {
                               const auto until{::GetTickCount64() + ms};
                               while (::GetTickCount64() < until)
                               {
                                   MSG msg;
                                   while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                                   {
                                       ::TranslateMessage(&msg);
                                       ::DispatchMessageW(&msg);
                                   }
                                   ::Sleep(5);
                               }
                           }};
        std::array<__int64, 2U> repeats{}, glitches{}, confirmed{}, leftOut{};
        std::array<int, 2U> drops{};
        pumpFor(1000);
        for (int i{0}; i < 2; ++i)
        {
            if (i)
            {
                pumpFor(12000);
            }
            Check(hostConfig->Flt_GetInt64("placeboStatsRepeats", &repeats[i]), "hiccup repeats");
            Check(hostConfig->Flt_GetInt64("placeboStatsGlitches", &glitches[i]), "hiccup glitches");
            Check(hostConfig->Flt_GetInt64("placeboStatsConfirmed", &confirmed[i]), "hiccup confirmed");
            Check(hostConfig->Flt_GetInt64("placeboStatsLeftOutTicks", &leftOut[i]), "hiccup left-out ticks");
            Check(quality->get_FramesDroppedInRenderer(&drops[i]), "hiccup drops");
        }
        std::printf("MEASURE hiccup decoder over 12 s: repeats +%lld late +%lld drops +%d left-out ticks +%lld "
                    "(confirmed presents +%lld)\n",
                    repeats[1] - repeats[0],
                    glitches[1] - glitches[0],
                    drops[1] - drops[0],
                    leftOut[1] - leftOut[0],
                    confirmed[1] - confirmed[0]);
    }
    double renderMs{0}, presentMs{0};
    Check(hostConfig->Flt_GetDouble("placeboStatsRenderCpuMs", &renderMs), "render CPU measurement");
    Check(hostConfig->Flt_GetDouble("placeboStatsPresentCpuMs", &presentMs), "present CPU measurement");
    if ((renderMs < 0) || (presentMs < 0))
    {
        std::exit(105);
    }
    // The paused picture lasts 33 or 34 ms (issue 83 check below): play on
    // until the queued pictures with even durations are shown.
    unevenDurations = true;
    for (DWORD until{::GetTickCount() + 1000U}; ::GetTickCount() < until;)
    {
        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        ::Sleep(5);
    }
    Check(control->Pause(), "pause");
    OAFilterState paused;
    Check(control->GetState(3000, &paused), "paused state");
    __int64 timingCount{0};
    Check(hostConfig->Flt_GetInt64("placeboStatsTimingActive", &timingCount), "paused timing state");
    if (timingCount)
    {
        std::exit(106);
    }
    if (measureTest)
    {
        Check(hostConfig->Flt_GetInt64("placeboStatsGlitches", &timingCount), "paused counters remain readable");
    }
    std::puts("PASS pause resets correlation while retaining measured error totals");
    Check(renderer.As(&hostConfig), "host statistics interface");
    bool statsEnabled{true};
    Check(hostConfig->Flt_GetBool("statsEnable", &statsEnabled), "stats default");
    if (statsEnabled)
    {
        std::exit(96);
    }
    Check(hostConfig->Flt_SetBool("statsEnable", true), "enable statistics");
    Check(hostConfig->Flt_GetBool("statsEnable", &statsEnabled), "stats enabled readback");
    if (!statsEnabled)
    {
        std::exit(97);
    }
    std::vector<BYTE> statsPixels(1280U * 1080U * 4U);
    Check(config->ReadPixels(1280U, 1080U, statsPixels.data(), statsPixels.size()), "statistics with host subtitles");
    Check(hostConfig->Flt_SetBool("statsEnable", false), "disable statistics");
    Check(hostConfig->Flt_GetBool("statsEnable", &statsEnabled), "stats disabled readback");
    if (statsEnabled)
    {
        std::exit(98);
    }
    std::puts("PASS host statsEnable toggle and statistics GPU composition with subtitle callback");
    std::vector<BYTE> color(64U * 64U * 4U), gray(color.size());
    Check(config->ReadPixels(64U, 64U, color.data(), color.size()), "filter color pixels");
    {
        auto profile{settings};
        profile.colorAdjustment = TRUE;
        profile.brightness = .125f;
        Check(config->SetSettings(&profile), "non-default renderer color profile");
        std::vector<BYTE> baseline(color.size());
        Check(config->ReadPixels(64U, 64U, baseline.data(), baseline.size()), "profile pixels before ProcAmp");
        ComPtr<IMFGetService> service;
        ComPtr<IMFVideoProcessor> videoMixer;
        Check(renderer.As(&service), "mixer service");
        Check(service->GetService(MR_VIDEO_MIXER_SERVICE, IID_PPV_ARGS(&videoMixer)), "video processor");
        for (auto& [flag, field] : {std::pair{DXVA2_ProcAmp_Brightness, &DXVA2_ProcAmpValues::Brightness},
                                    std::pair{DXVA2_ProcAmp_Contrast, &DXVA2_ProcAmpValues::Contrast},
                                    std::pair{DXVA2_ProcAmp_Hue, &DXVA2_ProcAmpValues::Hue},
                                    std::pair{DXVA2_ProcAmp_Saturation, &DXVA2_ProcAmpValues::Saturation}})
        {
            DXVA2_ValueRange range;
            DXVA2_ProcAmpValues values{}, readback{};
            Check(videoMixer->GetProcAmpRange(flag, &range), "ProcAmp range");
            values.*field = ::DXVA2FloatToFixed(
                (::DXVA2FixedToFloat(range.MinValue) + ::DXVA2FixedToFloat(range.DefaultValue)) / 2);
            Check(videoMixer->SetProcAmpValues(flag, &values), "set ProcAmp");
            Check(videoMixer->GetProcAmpValues(flag, &readback), "read ProcAmp");
            Check((readback.*field).ll == (values.*field).ll ? S_OK : E_FAIL, "ProcAmp readback");
            Check(config->ReadPixels(64U, 64U, gray.data(), gray.size()), "adjusted pixels");
            Check(gray != baseline ? S_OK : E_FAIL, "ProcAmp changes picture");
            values.*field = range.DefaultValue;
            Check(videoMixer->SetProcAmpValues(flag, &values), "reset ProcAmp");
            Check(config->ReadPixels(64U, 64U, gray.data(), gray.size()), "reset pixels");
            Check(gray == baseline ? S_OK : E_FAIL, "ProcAmp reset restores exact pixels");
        }
        Check(config->SetSettings(&settings), "restore test profile");
        std::puts(
            "PASS each of four ProcAmp controls changes the picture and restores the original profile byte-for-byte");
    }
    {
        auto shaderSettings{settings};
        shaderSettings.userShaders.shaders[0].enabled = 1;
        Check(config->SetSettings(&shaderSettings), "packaged AMD CAS enable");
        std::vector<BYTE> shaderPixels(color.size());
        // The shader is prepared in the background and switches on when ready.
        long long delta{0};
        for (int attempt{0}; (attempt < 100) && (delta < 10); ++attempt)
        {
            if (attempt)
            {
                ::Sleep(100);
            }
            Check(config->ReadPixels(64U, 64U, shaderPixels.data(), shaderPixels.size()),
                  "packaged custom shader pixels");
            delta = 0;
            for (std::size_t i{0U}; i < color.size(); ++i)
            {
                if (i % 4U != 3U)
                {
                    delta += std::abs(static_cast<int>(color[i]) - static_cast<int>(shaderPixels[i]));
                }
            }
        }
        if (delta < 10)
        {
            std::exit(211);
        }
        // Keep the packaged shader active: clearing the host shader must restore its output.
        constexpr std::string_view invert{
            "//!HOOK OUTPUT\n//!BIND HOOKED\n//!SAVE INVERTED\n"
            "vec4 hook(){vec4 c=HOOKED_tex(HOOKED_pos); return vec4(1.0-c.rgb,c.a);}\n"
            "//!HOOK OUTPUT\n//!BIND INVERTED\nvec4 hook(){return INVERTED_tex(INVERTED_pos);}\n"};
        constexpr std::string_view green{"//!HOOK OUTPUT\nvec4 hook(){return vec4(0.0,1.0,0.0,1.0);}\n"};
        std::vector<BYTE> inverted(color.size()), replaced(color.size());
        Check(hostConfig->Flt_SetBin(
                  "cmd_setHostGlsl", const_cast<char*>(invert.data()), static_cast<int>(invert.size())),
              "set host GLSL");
        Check(config->ReadPixels(64U, 64U, inverted.data(), inverted.size()), "host GLSL pixels");
        Check(inverted != shaderPixels ? S_OK : E_FAIL, "host GLSL changes picture");
        Check(
            hostConfig->Flt_SetBin("cmd_setHostGlsl", const_cast<char*>(green.data()), static_cast<int>(green.size())),
            "replace host GLSL");
        Check(config->ReadPixels(64U, 64U, replaced.data(), replaced.size()), "replacement pixels");
        Check((replaced != inverted) && (replaced != shaderPixels) ? S_OK : E_FAIL, "replacement changes picture");
        Check(hostConfig->Flt_SetBin("cmd_setHostGlsl", const_cast<char*>(green.data()), 4U) == E_INVALIDARG ? S_OK
                                                                                                             : E_FAIL,
              "reject malformed replacement");
        Check(config->ReadPixels(64U, 64U, gray.data(), gray.size()), "pixels after rejected replacement");
        Check(gray == replaced ? S_OK : E_FAIL, "failed parse preserves host shader");
        Check(hostConfig->Flt_SetBin("cmd_setHostGlsl", nullptr, 0), "clear host GLSL");
        Check(config->ReadPixels(64U, 64U, gray.data(), gray.size()), "cleared host GLSL pixels");
        Check(gray == shaderPixels ? S_OK : E_FAIL, "clear restores exact picture with packaged shader");
        std::puts(
            "PASS host GLSL set, replace, rejected replacement and clear; original pixels restored byte-for-byte");
        Check(config->SetSettings(&settings), "packaged custom shader disable");
        Check(config->ReadPixels(64U, 64U, shaderPixels.data(), shaderPixels.size()), "packaged all off pixels");
        long long restored{0};
        for (std::size_t i{0U}; i < color.size(); ++i)
        {
            restored += std::abs(static_cast<int>(color[i]) - static_cast<int>(shaderPixels[i]));
        }
        if (restored > 10)
        {
            std::printf("FAIL shader disable restoration: difference=%lld first RGB=%u,%u,%u restored=%u,%u,%u\n",
                        restored,
                        color[0U],
                        color[1U],
                        color[2U],
                        shaderPixels[0U],
                        shaderPixels[1U],
                        shaderPixels[2U]);
            std::exit(212);
        }
        std::printf("PASS packaged custom shader GPU effect %lld and disable restores pixels\n", delta);
    }
    settings.saturation = 0.f;
    Check(config->SetSettings(&settings), "live gray setting");
    Check(config->ReadPixels(64U, 64U, gray.data(), gray.size()), "filter gray pixels");
    std::printf("Filter GPU output: color spread %d, gray spread %d, frames %llu\n",
                Spread(color),
                Spread(gray),
                status.rendered);
    if ((Spread(color) < 40) || (Spread(gray) > 3))
    {
        control->Stop();
        return 3;
    }
    ComPtr<ISubRender11> sub;
    Check(renderer.As(&sub), "subtitle interface");
    ComPtr<SubtitleProbe> probe;
    probe.Attach(new SubtitleProbe);
    probe->empty = true;
    Check(sub->SetCallback11(probe.Get()), "attach subtitle callback");
    Check(config->ReadPixels(64U, 64U, color.data(), color.size()), "MPC-BE empty subtitle keeps video");
    if (color != gray)
    {
        std::puts("FAIL empty subtitle changed video pixels");
        return 254;
    }
    probe->empty = false;
    Check(config->ReadPixels(64U, 64U, color.data(), color.size()), "subtitle pixels");
    const std::size_t center{(32U * 64U + 32U) * 4U};
    if ((color[center] > 2U) || (color[center + 1U] < 253U) || (color[center + 2U] > 2U) || !probe->attached ||
        !probe->drawn)
    {
        std::printf("FAIL subtitle callback/output: RGB=%u/%u/%u attached=%u drawn=%u\n",
                    color[center],
                    color[center + 1U],
                    color[center + 2U],
                    probe->attached,
                    probe->drawn);
        return 5;
    }
    {
        // The paused picture lasts 33 or 34 ms (millisecond time stamps):
        // the player still gets the stream's frame duration, so MPC-HC shows
        // a steady frame rate (issue 83).
        std::printf("Subtitle frame duration: %lld..%lld\n", probe->shortest.load(), probe->longest.load());
        if ((probe->shortest.load() != 333333) || (probe->longest.load() != 333333))
        {
            std::puts("FAIL subtitle callback frame duration follows single pictures (issue 83)");
            return 11;
        }
        std::puts("PASS subtitle callback gets the stream's frame duration (MPC-HC status bar fps)");
        unevenDurations = false;
    }
    {
        // XySubFilter-style subtitle renderer together with the player's own subtitles.
        ComPtr<ISubRenderConsumer2> consumer;
        Check(renderer.As(&consumer), "subtitle consumer interface");
        ULONG merit{0U};
        LPWSTR name{nullptr};
        Check(consumer->GetMerit(&merit), "subtitle consumer merit");
        Check(consumer->GetString("name", &name, nullptr), "subtitle consumer name");
        const bool named{name && !std::wcscmp(name, L"FrankyRenderer")};
        ::LocalFree(name);
        ComPtr<FakeSubProvider> provider;
        provider.Attach(new FakeSubProvider);
        provider->consumer = consumer.Get();
        Check(consumer->Connect(provider.Get()), "connect subtitle renderer");
        Check(config->ReadPixels(64U, 64U, color.data(), color.size()), "subtitle renderer pixels");
        const std::size_t corner{(2U * 64U + 2U) * 4U};
        if ((merit != 0x00040000U) || !named || !provider->requests || (color[center] < 253U) ||
            (color[center + 1U] > 2U) || (color[center + 2U] > 2U) || (color[corner] > 2U) ||
            (color[corner + 1U] < 253U))
        {
            std::printf("FAIL subtitle renderer with player subtitles: center=%u/%u/%u corner=%u/%u/%u requests=%u\n",
                        color[center],
                        color[center + 1U],
                        color[center + 2U],
                        color[corner],
                        color[corner + 1U],
                        color[corner + 2U],
                        provider->requests);
            return 8;
        }
        provider->empty = true;
        probe->empty = true;
        Check(config->ReadPixels(64U, 64U, color.data(), color.size()), "empty subtitle renderer frame");
        if (color != gray)
        {
            std::puts("FAIL empty subtitle renderer frame changed video pixels");
            return 9;
        }
        provider->empty = false;
        Check(consumer->Disconnect(), "disconnect subtitle renderer");
        Check(config->ReadPixels(64U, 64U, color.data(), color.size()), "disconnected subtitle renderer");
        if (color != gray)
        {
            std::puts("FAIL subtitle renderer pixels remained after disconnect");
            return 10;
        }
        probe->empty = false;
        std::puts("PASS subtitle renderer (XySubFilter interface): bitmap placement, shared with player subtitles, "
                  "empty frame and disconnect");
    }
    probe->empty = true;
    Check(config->ReadPixels(64U, 64U, color.data(), color.size()), "MPC-BE expired subtitle keeps video");
    if (color != gray)
    {
        std::puts("FAIL expired subtitle remained over video");
        return 255;
    }
    std::puts("PASS MPC-BE empty/expired subtitle E_FAIL preserves video and clears previous subtitle");
    Check(sub->SetCallback11(nullptr), "detach subtitles");
    if (!probe->detached)
    {
        std::printf("FAIL subtitle device not released\n");
        return 6;
    }
    Check(config->ReadPixels(64U, 64U, color.data(), color.size()), "detached subtitle pixels");
    if (Spread(color) > 3)
    {
        std::printf("FAIL detached subtitles persisted\n");
        return 7;
    }
    std::printf("PASS DirectShow subtitle callback device, composed pixels and detach\n");
    {
        // Subtitle renderer alone, as with the player's own subtitles switched off.
        ComPtr<ISubRenderConsumer2> consumer;
        Check(renderer.As(&consumer), "subtitle consumer interface");
        ComPtr<FakeSubProvider> provider;
        provider.Attach(new FakeSubProvider);
        provider->consumer = consumer.Get();
        Check(consumer->Connect(provider.Get()), "reconnect subtitle renderer");
        Check(config->ReadPixels(64U, 64U, color.data(), color.size()), "subtitle renderer alone");
        const std::size_t middle{(32U * 64U + 32U) * 4U}, corner{(2U * 64U + 2U) * 4U};
        const bool red{(color[middle] > 252) && (color[middle + 1U] < 3) && (color[middle + 2U] < 3)};
        const bool video{(std::abs(static_cast<int>(color[corner]) - static_cast<int>(gray[corner])) < 3) &&
                         (std::abs(static_cast<int>(color[corner + 1U]) - static_cast<int>(gray[corner + 1U])) < 3)};
        Check(consumer->Disconnect(), "disconnect subtitle renderer");
        if (!red || !video)
        {
            std::printf("FAIL subtitle renderer alone: center=%u/%u/%u corner=%u/%u/%u\n",
                        color[middle],
                        color[middle + 1U],
                        color[middle + 2U],
                        color[corner],
                        color[corner + 1U],
                        color[corner + 2U]);
            return 11;
        }
        std::puts("PASS subtitle renderer alone draws its bitmap over the video");
    }
    {
        PlaceboSettings original;
        Check(config->GetSettings(&original), "analysis baseline settings");
        bool statsBefore{false};
        Check(hostConfig->Flt_GetBool("statsEnable", &statsBefore), "statistics before image analysis");
        std::vector<BYTE> baseline(640U * 360U * 4U), analyzed(baseline.size()), restored(baseline.size());
        Check(config->ReadPixels(640U, 360U, baseline.data(), baseline.size()), "analysis baseline pixels");
        auto enabled{original};
        enabled.imageAnalysis = TRUE;
        Check(config->SetSettings(&enabled), "enable complete image analysis");
        for (int i{0}; i < 35; ++i)
        {
            Check(config->ReadPixels(640U, 360U, analyzed.data(), analyzed.size()), "live image scopes");
            ::Sleep(20);
        }
        std::size_t changed{0U};
        for (int y{16}; y < 260; ++y)
        {
            for (int x{270}; x < 624; ++x)
            {
                const std::size_t offset{(y * 640U + x) * 4U};
                changed += std::memcmp(analyzed.data() + offset, baseline.data() + offset, 3U) != 0;
            }
        }
        Check(changed > 500U ? S_OK : E_FAIL, "all-scopes panel appears in GPU output");
        std::array<bool, 256U> shades{};
        for (int x{0}; x < 640; ++x)
        {
            shades[analyzed[(345 * 640 + x) * 4]] = true;
        }
        Check(std::count(std::begin(shades), std::end(shades), true) > 40 ? S_OK : E_FAIL,
              "test strip is an actual output gradient inside the fitted video");
        bool statsAfter{false};
        Check(hostConfig->Flt_GetBool("statsEnable", &statsAfter), "statistics during image analysis");
        Check(statsBefore == statsAfter ? S_OK : E_FAIL, "Ctrl+J state remains independent");
        Check(config->SetSettings(&original), "disable image analysis");
        Check(config->ReadPixels(640U, 360U, restored.data(), restored.size()), "original video after analysis");
        Check(restored == baseline ? S_OK : E_FAIL, "disabling scopes and ramp restores exact video pixels");
        std::puts("PASS four image scopes, output gray ramp, independent Ctrl+J and exact restoration when disabled");
    }
    if (flushRaceTest)
    {
        if (!hardware)
        {
            std::puts("FAIL flush race requires GPU sample wrapper");
            return 120;
        }
        sampleTimeEntered = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        sampleTimeRelease = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const HANDLE flushStarted{::CreateEventW(nullptr, TRUE, FALSE, nullptr)},
            flushDone{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        Check(control->Run(), "race resume");
        // Arm after Run: the base scheduler may read the paused sample on the
        // control thread during Run; we need the next streaming Receive.
        blockSampleTime = true;
        if (::WaitForSingleObject(sampleTimeEntered, 3000) != WAIT_OBJECT_0)
        {
            std::puts("FAIL no sample entered race gate");
            return 121;
        }
        HRESULT flushed{E_PENDING};
        std::thread flush(
            [&]
            {
                ::SetEvent(flushStarted);
                flushed = input->BeginFlush();
                ::SetEvent(flushDone);
            });
        ::WaitForSingleObject(flushStarted, 1000);
        const bool returnedEarly{::WaitForSingleObject(flushDone, 150) == WAIT_OBJECT_0};
        ::SetEvent(sampleTimeRelease);
        if (::WaitForSingleObject(flushDone, 5000) != WAIT_OBJECT_0)
        {
            std::puts("FAIL flush deadlocked with active input");
            ::ExitProcess(122);
        }
        flush.join();
        Check(flushed, "concurrent begin flush");
        actual = {};
        Check(diagnosticConfig->GetDiagnostics(&actual), "race flushed diagnostics");
        if (returnedEarly || actual.haveVideo)
        {
            std::printf(
                "FAIL flush returned before input completed=%d stale video=%d\n", returnedEarly, actual.haveVideo);
            return 123;
        }
        Check(input->EndFlush(), "race end flush");
        Check(input->NewSegment(0, 30000000, 1.), "race new segment");
        Check(control->Stop(), "race stop");
        for (const HANDLE event : {sampleTimeEntered, sampleTimeRelease, flushStarted, flushDone})
        {
            ::CloseHandle(event);
        }
        sampleTimeEntered = sampleTimeRelease = nullptr;
        std::puts("PASS concurrent flush waits for temporal input, clears stale frames and completes without deadlock");
    }
    Check(control->Stop(), "stop");
    Check(input->BeginFlush(), "begin flush");
    Check(input->NewSegment(420000000, 450000000, 1.), "new segment");
    Check(input->EndFlush(), "end flush");
    Check(control->Run(), "restart");
    ::Sleep(250);
    Check(control->Stop(), "final stop");
    actual = {};
    Check(diagnosticConfig->GetDiagnostics(&actual), "diagnostics after stop");
    if (actual.haveVideo)
    {
        std::exit(32);
    }
    // Reuse the same renderer, replacing decoder format and device rather than
    // constructing a fresh filter that could hide stale allocator/texture state.
    for (int phase{0}; phase < 3; ++phase)
    {
        Check(graph->Disconnect(rawSource->GetPin(0)), "disconnect decoder");
        Check(graph->Disconnect(input.Get()), "disconnect renderer");
        ComPtr<IMemInputPin> mem;
        Check(input.As(&mem), "input allocator interface");
        ComPtr<IMemAllocator> available;
        Check(mem->GetAllocator(&available), "CPU allocator restored after disconnect");
        available.Reset();
        hardware = phase != 0;
        textureFormat = phase == 1 ? DXGI_FORMAT_NV12 : DXGI_FORMAT_P010;
        Check(graph->ConnectDirect(rawSource->GetPin(0), input.Get(), nullptr), "reconnect changed decoder");
        Check(config->GetStatus(&status), "reconnect baseline");
        const auto beforeFrames{status.rendered}, beforeHardware{status.hardwareFrames};
        Check(control->Run(), "run reconnected decoder");
        const DWORD deadline{::GetTickCount()};
        do
        {
            ::Sleep(10);
            MSG msg;
            while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
            {
                ::TranslateMessage(&msg);
                ::DispatchMessageW(&msg);
            }
            Check(config->GetStatus(&status), "reconnect status");
            // The first GPU NV12 picture takes about 5 s with AddressSanitizer.
        } while ((status.rendered < beforeFrames + 5U) && (::GetTickCount() - deadline < 15000U));
        if (phase == 0)
        {
            // VapourSynth Filter reconnects while playing and stops the video
            // when the renderer refuses. The next picture brings the format.
            AM_MEDIA_TYPE connected{};
            Check(input->ConnectionMediaType(&connected), "reconnect current type");
            CMediaType p010(connected), nv12(connected);
            FreeMediaType(connected);
            const DWORD nv12Code{MAKEFOURCC('N', 'V', '1', '2')};
            nv12.subtype.Data1 = nv12Code;
            const auto nv12Info{reinterpret_cast<VIDEOINFOHEADER2*>(nv12.pbFormat)};
            nv12Info->bmiHeader.biCompression = nv12Code;
            nv12Info->bmiHeader.biBitCount = 12;
            nv12Info->bmiHeader.biSizeImage = 64 * 64 * 3 / 2;
            nv12.lSampleSize = 64 * 64 * 3 / 2;
            const auto waitForFormat{
                [&](const char* const name)
                {
                    const DWORD began{::GetTickCount()};
                    do
                    {
                        ::Sleep(10);
                        MSG msg;
                        while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
                        {
                            ::TranslateMessage(&msg);
                            ::DispatchMessageW(&msg);
                        }
                        actual = {};
                        Check(diagnosticConfig->GetDiagnostics(&actual), "reconnect diagnostics");
                    } while (std::strcmp(actual.pixelFormat.data(), name) && (::GetTickCount() - began < 3000U));
                    return !std::strcmp(actual.pixelFormat.data(), name);
                }};
            if (input->ReceiveConnection(input.Get(), &p010) != VFW_E_ALREADY_CONNECTED)
            {
                std::puts("FAIL reconnect accepted from a pin that is not connected");
                return 124;
            }
            Check(input->ReceiveConnection(rawSource->GetPin(0), &p010), "reconnect with the same type");
            Check(input->ReceiveConnection(rawSource->GetPin(0), &nv12), "reconnect with a new type");
            if (!waitForFormat("NV12"))
            {
                std::printf("FAIL reconnected type not applied: %s\n", actual.pixelFormat.data());
                return 125;
            }
            Check(input->ReceiveConnection(rawSource->GetPin(0), &p010), "reconnect back");
            if (!waitForFormat("P010"))
            {
                std::printf("FAIL reconnect back not applied: %s\n", actual.pixelFormat.data());
                return 126;
            }
            Check(config->GetStatus(&status), "status after playing reconnect");
            const auto afterReconnect{status.rendered};
            ::Sleep(250);
            Check(config->GetStatus(&status), "status after playing reconnect wait");
            if ((status.rendered <= afterReconnect) || FAILED(status.lastResult))
            {
                std::printf("FAIL playback stopped after reconnect, last result %08lX\n",
                            static_cast<unsigned long>(status.lastResult));
                return 127;
            }
            std::puts(
                "PASS filter reconnect during playback: same and new type, next picture uses it, playback continues");
        }
        Check(control->Pause(), "pause reconnected decoder");
        Check(control->GetState(3000, &paused), "reconnected paused state");
        if ((status.rendered < beforeFrames + 5) || FAILED(status.lastResult) ||
            (hardware ? status.hardwareFrames < beforeHardware + 5 : status.hardwareFrames != beforeHardware))
        {
            std::printf("FAIL reconnect did not use requested CPU/GPU path (phase %d, %s: frames %llu -> %llu, "
                        "hardware frames %llu -> %llu, last result %08lX)\n",
                        phase,
                        hardware ? "GPU" : "CPU",
                        static_cast<unsigned long long>(beforeFrames),
                        static_cast<unsigned long long>(status.rendered),
                        static_cast<unsigned long long>(beforeHardware),
                        static_cast<unsigned long long>(status.hardwareFrames),
                        static_cast<unsigned long>(status.lastResult));
            return 16;
        }
        Check(config->ReadPixels(64U, 64U, gray.data(), gray.size()), "reconnected image pixels");
        actual = {};
        Check(diagnosticConfig->GetDiagnostics(&actual), "diagnostics after decoder change");
        if ((Spread(gray) > 3) || (gray[0] < 30))
        {
            std::puts("FAIL stale/empty image after decoder change");
            return 17;
        }
        if (!actual.haveVideo || (!!actual.directGpu != hardware) ||
            (std::strcmp(actual.pixelFormat.data(), phase == 1 ? "NV12" : "P010")))
        {
            std::exit(33);
        }
        Check(control->Stop(), "stop reconnected decoder");
        if (phase == 0)
        {
            ComPtr<IMemAllocator> allocator;
            Check(mem->GetAllocator(&allocator), "reconnect allocator");
            Check(allocator->Commit(), "reconnect allocator commit");
            AM_MEDIA_TYPE connected{};
            Check(input->ConnectionMediaType(&connected), "reconnect larger type");
            CMediaType larger(connected);
            FreeMediaType(connected);
            const auto info{reinterpret_cast<VIDEOINFOHEADER2*>(larger.pbFormat)};
            const auto resize{[&](const int size)
                              {
                                  info->bmiHeader.biWidth = info->bmiHeader.biHeight = size;
                                  info->bmiHeader.biSizeImage = size * size * 3U;
                                  larger.lSampleSize = size * size * 3U;
                              }};
            resize(128);
            Check(input->ReceiveConnection(rawSource->GetPin(0), &larger), "reconnect with a larger picture");
            ComPtr<IMediaSample> held;
            Check(allocator->GetBuffer(&held, nullptr, nullptr, 0), "buffer after larger reconnect");
            if (held->GetSize() < 128 * 128 * 3)
            {
                std::printf("FAIL reconnect kept small buffers: %ld bytes\n", held->GetSize());
                return 128;
            }
            resize(256);
            if (input->ReceiveConnection(rawSource->GetPin(0), &larger) != VFW_E_BUFFERS_OUTSTANDING)
            {
                std::puts("FAIL reconnect resized buffers that are still in use");
                return 129;
            }
            held.Reset();
            Check(allocator->GetBuffer(&held, nullptr, nullptr, 0), "allocator usable after refused reconnect");
            held.Reset();
            Check(allocator->Decommit(), "reconnect allocator decommit");
            std::puts("PASS filter reconnect grows free buffers and refuses buffers in use");
        }
        std::printf("PASS same renderer reconnect: %s %s, new frames and pixels verified\n",
                    hardware ? "GPU" : "CPU",
                    textureFormat == DXGI_FORMAT_NV12 ? "NV12" : "P010");
    }
    PlaceboSettings persist;
    Check(config->GetSettings(&persist), "settings before persistence check");
    persist.allowDelayedPeak = TRUE;
    persist.kneeAdaptation = .7f;
    persist.splineContrast = .8f;
    persist.kneeMinimum = .2f;
    persist.kneeMaximum = .9f;
    persist.blackCutoff = 2;
    persist.perceptualStrength = .6f;
    persist.softclipKnee = .65f;
    persist.showClipping = TRUE;
    persist.imageAnalysis = TRUE;
    persist.cpuQueue = 7;
    persist.toneMapping = 2;
    persist.hdrNits = 600;
    persist.antiringing = .6f;
    persist.upscalerBlur = .9f;
    persist.downscalerBlur = 1.2f;
    persist.debandIterations = 3;
    persist.debandThreshold = 5;
    persist.debandRadius = 24;
    persist.debandGrain = 1;
    persist.ditherMethod = 2;
    persist.ditherTemporal = TRUE;
    persist.chromaScaler = 4;
    persist.adaptiveSharpen = TRUE;
    persist.sharpenStrength = .75f;
    persist.peakDetect = FALSE;
    persist.peakSmoothing = 35;
    persist.sceneLow = .5f;
    persist.sceneHigh = 4;
    persist.peakPercentile = 99.995f;
    persist.contrastRecovery = .4f;
    persist.contrastSmoothness = 5;
    persist.gamutMapping = 3;
    persist.outputLevels = 2;
    persist.displayDepth = 12;
    persist.outputFormat = 3;
    Check(config->SetSettings(&persist), "save advanced settings");
    ComPtr<IBaseFilter> second;
    ComPtr<IPlaceboSettings> secondConfig;
    Check(factory->CreateInstance(nullptr, IID_PPV_ARGS(&second)), "second renderer");
    Check(second.As(&secondConfig), "second settings");
    // An unconnected renderer reads the legacy root. Connect it so it selects
    // the output display profile, just as a player does before playback.
    ComPtr<IGraphBuilder> secondGraph;
    Check(::CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&secondGraph)),
          "second graph");
    Check(secondGraph->AddFilter(second.Get(), L"readback renderer"), "add second renderer");
    ComPtr<IVideoWindow> secondWindow;
    Check(second.As(&secondWindow), "second video window");
    Check(secondWindow->put_Owner(reinterpret_cast<OAHWND>(ownerWindow.handle)), "second owner");
    const auto secondRawSource{new PatternSource(&hr)};
    Check(hr, "second source create");
    ComPtr<IBaseFilter> secondSource;
    Check(secondRawSource->NonDelegatingQueryInterface(IID_PPV_ARGS(&secondSource)), "second source interface");
    Check(secondGraph->AddFilter(secondSource.Get(), L"readback source"), "add second source");
    ComPtr<IEnumPins> secondPins;
    ComPtr<IPin> secondInput;
    Check(second->EnumPins(&secondPins), "second input list");
    Check(secondPins->Next(1, &secondInput, nullptr), "second input");
    Check(secondGraph->ConnectDirect(secondRawSource->GetPin(0), secondInput.Get(), nullptr),
          "connect saved display profile");
    PlaceboSettings readback;
    Check(secondConfig->GetSettings(&readback), "saved readback");
    if (std::wcscmp(readback.displayProfile.data(), persist.displayProfile.data()) || !readback.allowDelayedPeak ||
        (readback.cpuQueue != 7) || (readback.kneeAdaptation != .7f) || (readback.splineContrast != .8f) ||
        (readback.kneeMinimum != .2f) || (readback.kneeMaximum != .9f) || (readback.blackCutoff != 2) ||
        (readback.perceptualStrength != .6f) || (readback.softclipKnee != .65f) || !readback.showClipping ||
        !readback.imageAnalysis || (readback.adaptiveSharpen != TRUE) || (readback.sharpenStrength != .75f) ||
        (readback.smoothMotion != persist.smoothMotion) || (readback.saturation != 0.f) ||
        (readback.toneMapping != 2) || (readback.hdrNits != 600) || (readback.antiringing != .6f) ||
        (readback.upscalerBlur != .9f) || (readback.downscalerBlur != 1.2f) || (readback.debandIterations != 3) ||
        (readback.debandThreshold != 5) || (readback.debandRadius != 24) || (readback.debandGrain != 1) ||
        (readback.ditherMethod != 2) || !readback.ditherTemporal || (readback.chromaScaler != 4) ||
        (readback.outputFormat != 3) || (readback.outputLevels != 2) || (readback.displayDepth != 12) ||
        readback.peakDetect || (readback.peakSmoothing != 35) || (readback.sceneLow != .5f) ||
        (readback.sceneHigh != 4) || (readback.peakPercentile != 99.995f) || (readback.contrastRecovery != .4f) ||
        (readback.contrastSmoothness != 5) || (readback.gamutMapping != 3))
    {
        std::printf("FAIL saved advanced settings not read\n");
        return 4;
    }
    std::printf("PASS DirectShow %s, clocked playback, pause, measured live setting, flush/new segment, restart, stop, "
                "saved settings\n",
                textureFormat == DXGI_FORMAT_NV12   ? "NV12"
                : textureFormat == DXGI_FORMAT_P016 ? "P016"
                                                    : "P010");
    return 0;
}
