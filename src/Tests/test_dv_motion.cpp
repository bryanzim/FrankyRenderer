#define OutputDebugStringA(message) fputs(message, stderr)
#undef OutputDebugStringA

#include "DolbyVision/Transport.h"
#include "Renderer/Backend.cpp"
#include "Renderer/Backend.h"

#ifdef _WIN32
#include <Windows.h>
#include <wrl/client.h>
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <stdexcept>

using Microsoft::WRL::ComPtr;

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        throw std::runtime_error(message);
    }
}

class LayerSample final : public IDvLayerSample
{
    ULONG refs{1U};
    DvFrameInfo info{};
    std::array<std::array<ComPtr<ID3D11Texture2D>, 3U>, 2U> planes{};

  public:
    LayerSample(ID3D11Device* const device,
                const unsigned w,
                const unsigned h,
                const unsigned ew,
                const unsigned eh,
                const unsigned residual)
    {
        info.version = DvTransportVersion;
        info.placeboApi = PL_API_VER;
        info.bytes = sizeof(info);
        info.width[0U] = w;
        info.height[0U] = h;
        info.width[1U] = ew;
        info.height[1U] = eh;
        info.color = pl_color_space_hdr10;
        info.dovi.nlq_active = ew != 0U;
        for (int p{0}; p < 3; ++p)
        {
            info.dovi.nonlinear.m[p][p] = info.dovi.linear.m[p][p] = 1U;
            info.dovi.comp[p].num_pivots = 2U;
            info.dovi.comp[p].pivots[1U] = 1U;
            info.dovi.comp[p].poly_coeffs[0U][1U] = 1U;
            info.dovi.nlq[p] = {512, .001f, 0, 1};
        }
        for (unsigned l{0U}; l < (ew ? 2U : 1U); ++l)
        {
            for (int p{0}; p < 3; ++p)
            {
                const unsigned width{p ? (info.width[l] + 1U) / 2U : info.width[l]};
                const unsigned height{p ? (info.height[l] + 1U) / 2U : info.height[l]};
                const std::vector<std::uint16_t> data(static_cast<std::size_t>(width) * height,
                                                      static_cast<std::uint16_t>(l ? residual : 400U));
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = width;
                desc.Height = height;
                desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
                desc.Format = DXGI_FORMAT_R16_UNORM;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA initial{data.data(), width * 2U, 0U};
                Require(SUCCEEDED(device->CreateTexture2D(&desc, &initial, planes[l][p].GetAddressOf())),
                        "sample plane allocation");
            }
        }
    }

    [[nodiscard]] VideoFrame Description() const
    {
        VideoFrame frame;
        frame.width = info.width[0U];
        frame.height = info.height[0U];
        frame.stride = frame.width * 2U;
        frame.format = PixelFormat::P010;
        frame.color = info.color;
        frame.dovi = std::make_shared<pl_dovi_metadata>(info.dovi);
        return frame;
    }

    STDMETHODIMP QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if ((id != IID_IUnknown) && (id != __uuidof(IDvLayerSample)))
        {
            return E_NOINTERFACE;
        }
        *out = this;
        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++refs;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        auto count{--refs};
        if (!count)
        {
            delete this;
        }
        return count;
    }

    STDMETHODIMP GetInfo(const UINT version, const UINT bytes, DvFrameInfo* out) override
    {
        if ((version != info.version) || (bytes != sizeof(info)) || !out)
        {
            return E_INVALIDARG;
        }
        *out = info;
        return S_OK;
    }

    STDMETHODIMP GetPlane(const UINT l, const UINT p, ID3D11Texture2D** out) override
    {
        if (!out || (l >= 2U) || (p >= 3U))
        {
            return E_INVALIDARG;
        }
        return planes[l][p].CopyTo(out);
    }
};

static std::vector<std::uint8_t> Pixels(PlaceboBackend& backend)
{
    std::vector<std::uint8_t> pixels;
    const auto result{backend.RenderOffscreen(128U, 72U, pixels)};
    if (FAILED(result))
    {
        std::printf("Render failed %08lx: %s\n", result, backend.LastError().c_str());
    }
    Require(SUCCEEDED(result), "render actual DV/mixed GPU pixels");
    return pixels;
}

static void Run(const unsigned w, const unsigned h, const unsigned ew, const unsigned eh)
{
    ComPtr<ID3D11Device> device;
    const std::array<D3D_FEATURE_LEVEL, 2U> levels{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    Require(SUCCEEDED(::D3D11CreateDevice(nullptr,
                                          D3D_DRIVER_TYPE_HARDWARE,
                                          nullptr,
                                          0U,
                                          levels.data(),
                                          static_cast<UINT>(std::size(levels)),
                                          D3D11_SDK_VERSION,
                                          &device,
                                          nullptr,
                                          nullptr)),
            "D3D11 device");
    PlaceboBackend backend;
    Require(SUCCEEDED(backend.SetDevice(device.Get())), "backend device");
    RenderSettings settings;
    settings.smoothMotion = true;
    settings.peakDetect = false;
    settings.ditherMethod = 3;
    Require(SUCCEEDED(backend.SetSettings(settings)), "motion settings");
    std::array<std::uint64_t, 2U> ids{};
    std::array<std::vector<std::uint8_t>, 2U> expected;
    for (int i{0}; i < 2; ++i)
    {
        ComPtr<LayerSample> sample;
        sample.Attach(new LayerSample(device.Get(), w, h, ew, eh, i ? 600U : 512U));
        const auto frame{sample->Description()};
        Require(SUCCEEDED(backend.ImportDolbyVision(frame, sample.Get())), "direct DV import");
        expected[i] = Pixels(backend);
        Require(SUCCEEDED(backend.CaptureDolbyVision(frame, sample.Get(), ids[i])),
                "capture BL/EL into temporal history");
        sample.Reset();
        Require(Pixels(backend) == expected[i], "capture preserves directly displayed BL/EL ownership");
    }
    if (ew)
    {
        Require(expected[0U] != expected[1U], "actual FEL residual changes rendered pixels");
    }
    for (int i{0}; i < 2; ++i)
    {
        Require(SUCCEEDED(backend.SelectField(ids[i], 0U, 0U, PL_FIELD_NONE, PL_FIELD_NONE)), "select stored DV frame");
        Require(Pixels(backend) == expected[i], "stored frame keeps its own EL and metadata after sample release");
    }
    Require(SUCCEEDED(backend.SelectMix(ids[0U], 0U, ids[1U], PL_FIELD_NONE, PL_FIELD_NONE, PL_FIELD_NONE, .95f, .25f)),
            "select layered oversample mix");
    const auto mixed{Pixels(backend)};
    if (ew)
    {
        Require((mixed != expected[0U]) && (mixed != expected[1U]), "oversample blends actual FEL pictures");
    }
    for (int i{0}; i < 20; ++i)
    {
        ComPtr<LayerSample> sample;
        sample.Attach(new LayerSample(device.Get(), w, h, ew, eh, 550U));
        std::uint64_t id{0U};
        Require(SUCCEEDED(backend.CaptureDolbyVision(sample->Description(), sample.Get(), id)),
                "capture while displaying mix");
        sample.Reset();
        Require(Pixels(backend) == mixed, "history eviction/capture must preserve both displayed FEL frames");
    }
    const std::vector<TemporalFrame> temporal{{ids[0U], 0U, 400000U, PL_FIELD_NONE},
                                              {ids[1U], 400000U, 800000U, PL_FIELD_NONE}};
    settings.scaling.emplace();
    ::strcpy_s(settings.scaling->filters[4].filter.data(), settings.scaling->filters[4].filter.size(), "mitchell");
    Require(SUCCEEDED(backend.SetSettings(settings)), "temporal filter settings");
    Pixels(backend); // Apply the selected filter and its temporal radius.
    Require(SUCCEEDED(
                backend.SelectTemporalMix(temporal, ids[0U], 0U, ids[1U], PL_FIELD_NONE, PL_FIELD_NONE, 380000U, .25f)),
            "select temporal DV mixer");
    const auto temporalPixels{Pixels(backend)};
    if (ew)
    {
        Require((temporalPixels != expected[0U]) && (temporalPixels != expected[1U]),
                "temporal filter blends actual FEL pictures");
    }
    backend.Flush();
    std::printf("PASS DV temporal GPU ownership and pixels: BL %ux%u EL %ux%u\n", w, h, ew, eh);
}

int main()
{
    try
    {
        Run(128, 72, 64, 36);
        Run(64, 64, 64, 64);
        Run(66, 34, 33, 17);
        Run(128, 72, 0, 0);
        return 0;
    }
    catch (std::exception& error)
    {
        std::puts(error.what());
        return 1;
    }
}
