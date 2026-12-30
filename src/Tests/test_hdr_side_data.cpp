// HDR and Dolby Vision side data on a media sample, without a decoder.

#include "Renderer/MediaFormat.h"

#ifdef _WIN32
#include <Windows.h>
#include <initguid.h>
#include <wrl/client.h>
#endif

#include "DirectShow/Include/IMediaSideData.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

using Microsoft::WRL::ComPtr;

class SideSample final : public IMediaSample, public IMediaSideData
{
    ULONG refs{1U};
    std::map<GUID, std::vector<BYTE>, bool (*)(const GUID&, const GUID&)> side{
        [](const GUID& left, const GUID& right) { return std::memcmp(&left, &right, sizeof(GUID)) < 0; }};

  public:
    STDMETHODIMP QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if (id == IID_IUnknown)
        {
            *out = static_cast<IMediaSample*>(this);
        }
        else if (id == IID_IMediaSample)
        {
            *out = static_cast<IMediaSample*>(this);
        }
        else if (id == __uuidof(IMediaSideData))
        {
            *out = static_cast<IMediaSideData*>(this);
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
        const ULONG count{--refs};
        if (!count)
        {
            delete this;
        }
        return count;
    }

    STDMETHODIMP SetSideData(GUID type, const BYTE* data, const size_t size) noexcept override
    try
    {
        if (!data && size)
        {
            return E_POINTER;
        }
        side[type].assign(data, data + size);
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    STDMETHODIMP GetSideData(GUID type, const BYTE** data, size_t* size) noexcept override
    {
        const auto found{side.find(type)};
        if (found == side.end())
        {
            return E_FAIL;
        }
        *data = found->second.data();
        *size = found->second.size();
        return S_OK;
    }

    STDMETHODIMP GetPointer(BYTE**) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP_(long) GetSize() override
    {
        return 0;
    }

    STDMETHODIMP GetTime(REFERENCE_TIME*, REFERENCE_TIME*) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetTime(REFERENCE_TIME*, REFERENCE_TIME*) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP IsSyncPoint() override
    {
        return S_OK;
    }

    STDMETHODIMP SetSyncPoint(BOOL) override
    {
        return S_OK;
    }

    STDMETHODIMP IsPreroll() override
    {
        return S_FALSE;
    }

    STDMETHODIMP SetPreroll(BOOL) override
    {
        return S_OK;
    }

    STDMETHODIMP_(long) GetActualDataLength() override
    {
        return 0;
    }

    STDMETHODIMP SetActualDataLength(long) override
    {
        return S_OK;
    }

    STDMETHODIMP GetMediaType(AM_MEDIA_TYPE**) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetMediaType(AM_MEDIA_TYPE*) override
    {
        return S_OK;
    }

    STDMETHODIMP IsDiscontinuity() override
    {
        return S_FALSE;
    }

    STDMETHODIMP SetDiscontinuity(BOOL) override
    {
        return S_OK;
    }

    STDMETHODIMP GetMediaTime(LONGLONG*, LONGLONG*) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetMediaTime(LONGLONG*, LONGLONG*) override
    {
        return S_OK;
    }
};

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

int main()
{
    auto* const raw{new SideSample()};
    ComPtr<IMediaSample> sample;
    sample.Attach(raw);
    ComPtr<IMediaSideData> side;
    Require(SUCCEEDED(sample.As(&side)), "side data interface");

    VideoFrame empty;
    empty.format = PixelFormat::P010;
    const auto none{ReadHdrSideData(sample.Get(), empty)};
    Require(!none.mastering && !none.light && !none.dynamic && !none.dovi && !HasDoviSideData(sample.Get()),
            "a sample without side data stays empty");

    MediaSideDataHDR hdr{};
    hdr.display_primaries_x[0] = .265;
    hdr.display_primaries_y[0] = .69;
    hdr.display_primaries_x[1] = .15;
    hdr.display_primaries_y[1] = .06;
    hdr.display_primaries_x[2] = .68;
    hdr.display_primaries_y[2] = .32;
    hdr.white_point_x = .3127;
    hdr.white_point_y = .329;
    hdr.max_display_mastering_luminance = 1000;
    hdr.min_display_mastering_luminance = .0001;
    MediaSideDataHDRContentLightLevel light{1200, 400};
    Require(SUCCEEDED(side->SetSideData(IID_MediaSideDataHDR, reinterpret_cast<const BYTE*>(&hdr), sizeof(hdr))) &&
                SUCCEEDED(side->SetSideData(
                    IID_MediaSideDataHDRContentLightLevel, reinterpret_cast<const BYTE*>(&light), sizeof(light))),
            "attach HDR10 metadata");
    VideoFrame hdrFrame;
    hdrFrame.format = PixelFormat::P010;
    const auto hdrStatus{ReadHdrSideData(sample.Get(), hdrFrame)};
    Require(hdrStatus.mastering && hdrStatus.light && (hdrFrame.color.hdr.max_luma == 1000.f) &&
                (hdrFrame.color.hdr.max_cll == 1200.f) && (hdrFrame.color.hdr.max_fall == 400.f),
            "HDR10 mastering and content light reach the frame");

    MediaSideDataHDR10Plus plus{};
    plus.itu_t_t35_country_code = 0xb5U;
    plus.num_windows = 1U;
    plus.windows[0].average_maxrgb = .4;
    plus.windows[0].maxscl[0] = plus.windows[0].maxscl[1] = plus.windows[0].maxscl[2] = .5;
    Require(
        SUCCEEDED(side->SetSideData(IID_MediaSideDataHDR10Plus, reinterpret_cast<const BYTE*>(&plus), sizeof(plus))),
        "attach HDR10+");
    VideoFrame plusFrame;
    plusFrame.format = PixelFormat::P010;
    const auto plusStatus{ReadHdrSideData(sample.Get(), plusFrame)};
    Require(plusStatus.dynamic && plusFrame.hdr10Plus, "HDR10+ side data is used");

    MediaSideDataDOVIMetadata metadata{};
    metadata.Header.disable_residual_flag = 1U;
    metadata.Header.bl_bit_depth = 10U;
    metadata.Header.coef_log2_denom = 20U;
    metadata.ColorMetadata.source_max_pq = 3079U;
    for (int i{0}; i < 3; ++i)
    {
        metadata.ColorMetadata.ycc_to_rgb_matrix[i * 3 + i] = 1U;
        metadata.ColorMetadata.rgb_to_lms_matrix[i * 3 + i] = 1U;
        auto& curve{metadata.Mapping.curves[i]};
        curve.num_pivots = 3;
        curve.pivots[1] = 512;
        curve.pivots[2] = 1023;
        curve.poly_order[0] = curve.poly_order[1] = 1;
        curve.poly_coef[0][1] = curve.poly_coef[1][1] = 1 << 20;
    }
    Require(SUCCEEDED(side->SetSideData(
                IID_MediaSideDataDOVIMetadataV2, reinterpret_cast<const BYTE*>(&metadata), sizeof(metadata))),
            "attach Dolby Vision");
    Require(HasDoviSideData(sample.Get()), "Dolby Vision side data is present");
    VideoFrame doviFrame;
    doviFrame.format = PixelFormat::P010;
    const auto doviStatus{ReadHdrSideData(sample.Get(), doviFrame)};
    Require(doviStatus.dovi && doviFrame.dovi, "Dolby Vision metadata maps onto the frame");
    VideoFrame ignored;
    ignored.format = PixelFormat::P010;
    const auto skipped{ReadHdrSideData(sample.Get(), ignored, false)};
    Require(!skipped.dovi && !ignored.dovi, "Dolby Vision can be left unused");

    std::puts("PASS HDR side data: empty sample, HDR10, HDR10+, Dolby Vision present and left unused");
    return 0;
}
