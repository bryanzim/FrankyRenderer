#include "DolbyVision/BaseLayerMetadataReader.h"
#include "DolbyVision/Processor.h"
#include "DolbyVision/Sample.h"
#include "Renderer/MediaFormat.h"
#include "Renderer/MotionTiming.h"
#include "Renderer/PixelLayout.h"

#ifdef _WIN32
#include <Windows.h>
#include <d3d11.h>
#endif

#include "DirectShow/external/BaseClasses/streams.h"
#include "DirectShow/Include/ID3DVideoMemoryConfiguration.h"
#include "DirectShow/Include/IMediaSideData.h"

extern "C"
{
#include <libavformat/avformat.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>
}
#include <libplacebo/colorspace.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// The reader's helpers from DolbyVision/Runtime.h; Processor.cpp defines its
// libplacebo mapping.
void pl_map_dovi_metadata(pl_dovi_metadata* out, AVDOVIMetadata* data);

using Microsoft::WRL::ComPtr;
HINSTANCE g_hInst{nullptr};
static bool scriptExecuted{false};

static void
CaptureLog([[maybe_unused]] void* const context, const int level, const char* const format, const va_list args)
{
    if (level > av_log_get_level())
    {
        return;
    }
    std::array<char, 4096U> text{};
    std::vsnprintf(text.data(), text.size(), format, args);
    if (std::strstr(text.data(), "FRANKY_PROBE_EXECUTED_SCRIPT"))
    {
        scriptExecuted = true;
    }
    std::fputs(text.data(), stderr);
}

static void Check(const HRESULT result, const char* const message)
{
    if (FAILED(result))
    {
        std::printf("FAIL %s: %08lx\n", message, result);
        throw std::runtime_error(message);
    }
}

class FileSource final : public CBaseFilter, public IFileSourceFilter
{
    CCritSec lock;
    std::wstring path;

  public:
    explicit FileSource(const wchar_t* const file)
        : CBaseFilter(NAME("DV probe test source"), nullptr, &lock, CLSID_NULL), path{file}
    {
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        return GetOwner()->QueryInterface(riid, ppv);
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return GetOwner()->AddRef();
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        return GetOwner()->Release();
    }
    STDMETHODIMP NonDelegatingQueryInterface(REFIID id, void** out) override
    {
        if (id == IID_IFileSourceFilter)
        {
            return ::GetInterface(static_cast<IFileSourceFilter*>(this), out);
        }
        return CBaseFilter::NonDelegatingQueryInterface(id, out);
    }

    [[nodiscard]] int GetPinCount() override
    {
        return 0;
    }

    [[nodiscard]] CBasePin* GetPin([[maybe_unused]] const int index) override
    {
        return nullptr;
    }

    STDMETHODIMP Load([[maybe_unused]] const LPCOLESTR file, [[maybe_unused]] const AM_MEDIA_TYPE* const type) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP GetCurFile(LPOLESTR* out, AM_MEDIA_TYPE* type) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = static_cast<LPOLESTR>(::CoTaskMemAlloc((path.size() + 1U) * sizeof(wchar_t)));
        if (!*out)
        {
            return E_OUTOFMEMORY;
        }
        ::wcscpy_s(*out, path.size() + 1, path.c_str());
        if (type)
        {
            *type = {};
        }
        return S_OK;
    }
};

[[nodiscard]] static ComPtr<IFilterGraph> Graph(const std::filesystem::path& path)
{
    ComPtr<IFilterGraph> graph;
    Check(::CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph)), "test graph");
    ComPtr<IBaseFilter> source;
    const auto file{new FileSource(path.c_str())};
    Check(file->QueryInterface(IID_PPV_ARGS(&source)), "source interface");
    Check(graph->AddFilter(source.Get(), L"Source"), "add file source");
    return graph;
}

// Playback walks the connected video pin. These filters stand in for a file
// source, a decoder, and the renderer input.
class OutPin final : public CBaseOutputPin
{
    HRESULT phr{S_OK};

  public:
    OutPin(CBaseFilter* const filter, CCritSec* const lock, const wchar_t* const name)
        : CBaseOutputPin(NAME("DV probe output"), filter, lock, &phr, name)
    {
    }

    HRESULT GetMediaType([[maybe_unused]] const int position, CMediaType* const type) override
    {
        if (position != 0)
        {
            return VFW_S_NO_MORE_ITEMS;
        }
        type->SetType(&MEDIATYPE_Video);
        type->SetSubtype(&MEDIASUBTYPE_NULL);
        return S_OK;
    }

    HRESULT CheckMediaType([[maybe_unused]] const CMediaType* const type) override
    {
        return S_OK;
    }

    HRESULT DecideBufferSize([[maybe_unused]] IMemAllocator* const allocator,
                             ALLOCATOR_PROPERTIES* const props) override
    {
        props->cBuffers = 1;
        props->cbBuffer = 1;
        return S_OK;
    }
};

class InPin final : public CBaseInputPin
{
    HRESULT phr{S_OK};

  public:
    InPin(CBaseFilter* const filter, CCritSec* const lock, const wchar_t* const name)
        : CBaseInputPin(NAME("DV probe input"), filter, lock, &phr, name)
    {
    }

    HRESULT CheckMediaType([[maybe_unused]] const CMediaType* const type) override
    {
        return S_OK;
    }

    STDMETHODIMP Receive([[maybe_unused]] IMediaSample* const sample) override
    {
        return S_OK;
    }
};

class PinnedFileSource final : public CBaseFilter, public IFileSourceFilter
{
    CCritSec lock;
    std::wstring path;
    OutPin pin;

  public:
    explicit PinnedFileSource(const wchar_t* const file)
        : CBaseFilter(NAME("DV probe pinned source"), nullptr, &lock, CLSID_NULL), path{file}, pin{this, &lock, L"Out"}
    {
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        return GetOwner()->QueryInterface(riid, ppv);
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return GetOwner()->AddRef();
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        return GetOwner()->Release();
    }
    STDMETHODIMP NonDelegatingQueryInterface(REFIID id, void** out) override
    {
        if (id == IID_IFileSourceFilter)
        {
            return ::GetInterface(static_cast<IFileSourceFilter*>(this), out);
        }
        return CBaseFilter::NonDelegatingQueryInterface(id, out);
    }

    [[nodiscard]] int GetPinCount() override
    {
        return 1;
    }

    [[nodiscard]] CBasePin* GetPin(const int index) override
    {
        return index == 0 ? &pin : nullptr;
    }

    STDMETHODIMP Load([[maybe_unused]] const LPCOLESTR file, [[maybe_unused]] const AM_MEDIA_TYPE* const type) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP GetCurFile(LPOLESTR* out, AM_MEDIA_TYPE* type) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = static_cast<LPOLESTR>(::CoTaskMemAlloc((path.size() + 1U) * sizeof(wchar_t)));
        if (!*out)
        {
            return E_OUTOFMEMORY;
        }
        ::wcscpy_s(*out, path.size() + 1U, path.c_str());
        if (type)
        {
            *type = {};
        }
        return S_OK;
    }

    [[nodiscard]] IPin* Output()
    {
        return &pin;
    }
};

class Hop final : public CBaseFilter
{
    CCritSec lock;
    InPin in;
    OutPin out;

  public:
    Hop()
        : CBaseFilter(NAME("DV probe hop"), nullptr, &lock, CLSID_NULL), in{this, &lock, L"In"},
          out{this, &lock, L"Out"}
    {
    }

    [[nodiscard]] int GetPinCount() override
    {
        return 2;
    }

    [[nodiscard]] CBasePin* GetPin(const int index) override
    {
        if (index == 0)
        {
            return &in;
        }
        return index == 1 ? &out : nullptr;
    }

    [[nodiscard]] IPin* Input()
    {
        return &in;
    }

    [[nodiscard]] IPin* Output()
    {
        return &out;
    }
};

class Sink final : public CBaseFilter
{
    CCritSec lock;
    InPin pin;

  public:
    Sink() : CBaseFilter(NAME("DV probe sink"), nullptr, &lock, CLSID_NULL), pin{this, &lock, L"In"} {}

    [[nodiscard]] int GetPinCount() override
    {
        return 1;
    }

    [[nodiscard]] CBasePin* GetPin(const int index) override
    {
        return index == 0 ? &pin : nullptr;
    }

    [[nodiscard]] IPin* Input()
    {
        return &pin;
    }
};

struct ConnectedGraph
{
    ComPtr<IFilterGraph> graph;
    IPin* hop{nullptr};
    IPin* other{nullptr};
};

[[nodiscard]] static ConnectedGraph ConnectPlayback(const std::filesystem::path& played,
                                                    const std::filesystem::path& other)
{
    ConnectedGraph connected;
    Check(::CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&connected.graph)),
          "connected graph");
    const auto playedPath{std::filesystem::absolute(played).wstring()};
    const auto otherPath{std::filesystem::absolute(other).wstring()};
    auto* const sourceA{new PinnedFileSource(playedPath.c_str())};
    auto* const sourceB{new PinnedFileSource(otherPath.c_str())};
    auto* const hop{new Hop()};
    auto* const sink{new Sink()};
    ComPtr<IBaseFilter> a;
    ComPtr<IBaseFilter> b;
    ComPtr<IBaseFilter> decoder;
    ComPtr<IBaseFilter> renderer;
    Check(sourceA->QueryInterface(IID_PPV_ARGS(&a)), "played source");
    Check(sourceB->QueryInterface(IID_PPV_ARGS(&b)), "other source");
    Check(hop->QueryInterface(IID_PPV_ARGS(&decoder)), "decoder hop");
    Check(sink->QueryInterface(IID_PPV_ARGS(&renderer)), "renderer sink");
    Check(connected.graph->AddFilter(a.Get(), L"Played"), "add played source");
    Check(connected.graph->AddFilter(b.Get(), L"Other"), "add other source");
    Check(connected.graph->AddFilter(decoder.Get(), L"Hop"), "add decoder hop");
    Check(connected.graph->AddFilter(renderer.Get(), L"Sink"), "add renderer sink");
    Check(connected.graph->ConnectDirect(sourceA->Output(), hop->Input(), nullptr), "connect played source");
    Check(connected.graph->ConnectDirect(hop->Output(), sink->Input(), nullptr), "connect decoder hop");
    connected.hop = hop->Output();
    connected.other = sourceB->Output();
    return connected;
}

// 10-bit pictures make the processor read the source file.
static void Probe(const std::filesystem::path& path, const bool profile7 = false)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = profile7 ? 3840 : 1280;
    format.frame.height = profile7 ? 2160 : 720;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "optional probe must not reject decoded input");
    if ((processor.Active() != profile7) || (processor.ShouldProcess() != profile7))
    {
        throw std::runtime_error("Incorrect DV mode after probe");
    }
    // Repeated negotiation must use the cached result rather than retrying a script.
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "cached format check");
    std::printf("PASS source probe: %ls, profile7=%d\n", path.filename().c_str(), profile7);
}

// 8-bit SDR pictures carry neither Dolby Vision nor HDR: the source file stays
// untouched and the mode stays unknown until a deeper picture arrives.
static void ProbeEightBit(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 1280;
    format.frame.height = 720;
    format.frame.format = PixelFormat::BGR24;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "8-bit format check");
    if (processor.Active() || !processor.ShouldProcess())
    {
        throw std::runtime_error("8-bit SDR picture decided the DV mode");
    }
    std::printf("PASS 8-bit SDR leaves the source alone: %ls\n", path.filename().c_str());
}

// A later P010 picture inspects the file that 8-bit SDR left unread.
static void ProbeEightThenTen(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat eight;
    eight.frame.width = 64;
    eight.frame.height = 64;
    eight.frame.format = PixelFormat::BGR24;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, eight), "8-bit format check");
    if (processor.Active() || !processor.ShouldProcess() || processor.SourceInfo().present)
    {
        throw std::runtime_error("8-bit SDR picture decided the DV mode");
    }
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "P010 after 8-bit");
    const auto info{processor.SourceInfo()};
    std::vector<BYTE> dovi, plus;
    if (!info.present || (info.profile != 5) || processor.Active() ||
        (processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("P010 after 8-bit did not read Profile 5");
    }
    processor.Disconnect();
    std::printf("PASS 8-bit SDR then P010 selects Profile 5: %ls\n", path.filename().c_str());
}

// An 8-bit picture a decoder still marks as HDR still inspects the file.
static void ProbePqEight(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat eight;
    eight.frame.width = 64;
    eight.frame.height = 64;
    eight.frame.format = PixelFormat::NV12;
    eight.frame.stride = MinimumStride(PixelFormat::NV12, eight.frame.width);
    eight.frame.color.transfer = PL_COLOR_TRC_PQ;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, eight), "NV12 PQ format check");
    const auto info{processor.SourceInfo()};
    std::vector<BYTE> dovi, plus;
    if (!info.present || (info.profile != 5) || processor.Active() ||
        (processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("NV12 PQ did not read Profile 5");
    }
    processor.Disconnect();
    std::printf("PASS NV12 PQ selects Profile 5: %ls\n", path.filename().c_str());
}

// A rate change at the file's own size is enough to hold the previous picture:
// Profile 7 turns the enhancement layer off and converts the RPU; Profile 5
// keeps the file RPU; HDR10+ keeps its values.
static void ProbeRateChanged(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.basic.AvgTimePerFrame = 400000;
    DvProcessor unchanged;
    Check(unchanged.CheckFormat(graph.Get(), nullptr, format), "25 fps pictures");
    const bool profile7{unchanged.SourceInfo().profile == 7};
    if (profile7 && !unchanged.Active())
    {
        throw std::runtime_error("Profile 7 not processed with the file rate");
    }
    std::vector<BYTE> dovi, plus;
    if (unchanged.FileMetadata(graph.Get(), nullptr, 20000000U, &dovi, &plus) != S_FALSE)
    {
        throw std::runtime_error("unchanged 25 fps pictures matched 2.0 s");
    }
    unchanged.Disconnect();
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "25 fps before the rate change");
    if (profile7 && !processor.Active())
    {
        throw std::runtime_error("Profile 7 not processed before the rate change");
    }
    format.basic.AvgTimePerFrame = 166833;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "60 fps at the file size");
    if (processor.Active() || processor.ShouldProcess())
    {
        throw std::runtime_error("enhancement layer still used after a rate-only change");
    }
    dovi.clear();
    plus.clear();
    processor.FileMetadata(graph.Get(), nullptr, 20000000U, &dovi, &plus);
    if (profile7)
    {
        if ((dovi.size() != sizeof(MediaSideDataDOVIMetadata)) || !processor.SourceInfo().baseOnly)
        {
            throw std::runtime_error("no base-layer RPU after a rate-only Profile 7 change");
        }
        const auto& rpu{*reinterpret_cast<const MediaSideDataDOVIMetadata*>(dovi.data())};
        for (const auto& curve : rpu.Mapping.curves)
        {
            if ((curve.num_pivots != 2) || (curve.pivots[1] != (1 << rpu.Header.bl_bit_depth) - 1) ||
                (curve.poly_coef[0][0] != 0) ||
                (curve.poly_coef[0][1] != static_cast<std::int64_t>(1) << rpu.Header.coef_log2_denom))
            {
                throw std::runtime_error("Profile 7 curves not unchanged after a rate-only change");
            }
        }
        if (!rpu.Header.disable_residual_flag || !rpu.Extensions[0].level)
        {
            throw std::runtime_error("residual kept or scene values lost after a rate-only change");
        }
        VideoFrame frame{};
        frame.format = PixelFormat::P010;
        if (!ApplyDoviSideData(dovi, frame) || !frame.dovi)
        {
            throw std::runtime_error("renderer refuses the rate-only Profile 7 RPU");
        }
        std::printf("PASS rate-only Profile 7 pictures: base-layer RPU, scene max %u: %ls\n",
                    static_cast<unsigned>(rpu.Extensions[0U].Level1.max_pq),
                    path.filename().c_str());
    }
    else if ((processor.SourceInfo().profile == 5) || (processor.SourceInfo().profile == 8))
    {
        if (dovi.size() != sizeof(MediaSideDataDOVIMetadata))
        {
            throw std::runtime_error("no file RPU after a rate-only change");
        }
        VideoFrame frame{};
        frame.format = PixelFormat::P010;
        if (!ApplyDoviSideData(dovi, frame) || !frame.dovi)
        {
            throw std::runtime_error("renderer refuses the rate-only RPU");
        }
        std::printf("PASS rate-only change keeps the file RPU: %ls\n", path.filename().c_str());
    }
    else if (plus.size() != sizeof(MediaSideDataHDR10Plus))
    {
        throw std::runtime_error("no HDR10+ after a rate-only change");
    }
    else
    {
        std::printf("PASS rate-only change keeps HDR10+: %ls\n", path.filename().c_str());
    }
    processor.Disconnect();
}

// A seek keeps the source and reads the same picture again.
static void ProbeResetTimeline(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "reset format check");
    std::vector<BYTE> dovi, plus;
    if ((processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("Profile 5 RPU before the seek");
    }
    processor.ResetTimeline();
    dovi.clear();
    const auto after{processor.SourceInfo()};
    if (!after.present || (after.profile != 5) ||
        (processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("ResetTimeline lost the Profile 5 RPU");
    }
    processor.Disconnect();
    std::printf("PASS ResetTimeline keeps FileMetadata: %ls\n", path.filename().c_str());
}

// A filter between decoder and renderer that scales and adds pictures (SVP)
// delivers pictures that match none of the file: Profile 7 takes any format
// without its enhancement layer, with the RPU of the nearest original picture
// converted for the base layer alone; Profile 5 and 8 keep the file RPU;
// HDR10+ keeps its values too.
static void ChangedUpstream(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.format = PixelFormat::P010;
    {
        // The file's own size and rate first.
        AVFormatContext* context{nullptr};
        avcheck(avformat_open_input(&context, reinterpret_cast<const char*>(path.u8string().c_str()), nullptr, nullptr),
                "open file");
        avcheck(avformat_find_stream_info(context, nullptr), "file streams");
        const int video{av_find_best_stream(context, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0)};
        avcheck(video, "video stream");
        format.frame.width = context->streams[video]->codecpar->width;
        format.frame.height = context->streams[video]->codecpar->height;
        const auto rate{context->streams[video]->avg_frame_rate};
        format.basic.AvgTimePerFrame =
            ((rate.num > 0) && (rate.den > 0)) ? (10000000LL * rate.den / rate.num) : 0;
        avformat_close_input(&context);
    }
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "decoder pictures");
    const bool profile7{processor.SourceInfo().profile == 7};
    if (profile7 && !processor.Active())
    {
        throw std::runtime_error("Profile 7 not processed with unchanged pictures");
    }
    format.frame.width = 2560;
    format.frame.height = 1440;
    format.basic.AvgTimePerFrame = 166833;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "scaled 60 fps pictures");
    if (processor.Active() || processor.ShouldProcess())
    {
        throw std::runtime_error("enhancement layer still used for changed pictures");
    }
    format.frame.width = 3432;
    format.frame.format = PixelFormat::NV12;
    if (processor.CheckFormat(graph.Get(), nullptr, format) != S_OK)
    {
        throw std::runtime_error("8-bit pictures from the filter rejected");
    }
    // 2.0 s lies between two of the file's pictures.
    std::vector<BYTE> dovi, plus;
    processor.FileMetadata(graph.Get(), nullptr, 20000000U, &dovi, &plus);
    if (profile7)
    {
        if ((dovi.size() != sizeof(MediaSideDataDOVIMetadata)) || !processor.SourceInfo().baseOnly)
        {
            throw std::runtime_error("no base-layer RPU for changed Profile 7 pictures");
        }
        const auto& rpu{*reinterpret_cast<const MediaSideDataDOVIMetadata*>(dovi.data())};
        for (const auto& curve : rpu.Mapping.curves)
        {
            if ((curve.num_pivots != 2) || (curve.pivots[1] != (1 << rpu.Header.bl_bit_depth) - 1) ||
                (curve.poly_coef[0][0] != 0) ||
                (curve.poly_coef[0][1] != static_cast<std::int64_t>(1) << rpu.Header.coef_log2_denom))
            {
                throw std::runtime_error("Profile 7 curves not unchanged for the base layer");
            }
        }
        if (!rpu.Header.disable_residual_flag || !rpu.Extensions[0].level)
        {
            throw std::runtime_error("residual kept or scene values lost");
        }
        VideoFrame frame{};
        frame.format = PixelFormat::P010;
        if (!ApplyDoviSideData(dovi, frame) || !frame.dovi)
        {
            throw std::runtime_error("renderer refuses the converted RPU");
        }
        std::printf("PASS changed Profile 7 pictures: base-layer RPU, scene max %u: %ls\n",
                    static_cast<unsigned>(rpu.Extensions[0U].Level1.max_pq),
                    path.filename().c_str());
    }
    else if ((processor.SourceInfo().profile == 5) || (processor.SourceInfo().profile == 8))
    {
        if (dovi.size() != sizeof(MediaSideDataDOVIMetadata))
        {
            throw std::runtime_error("no file RPU for changed Profile 5 or 8 pictures");
        }
        VideoFrame frame{};
        frame.format = PixelFormat::P010;
        if (!ApplyDoviSideData(dovi, frame) || !frame.dovi)
        {
            throw std::runtime_error("renderer refuses the held Profile 5 or 8 RPU");
        }
        std::printf("PASS changed Profile %d pictures keep the file RPU: %ls\n",
                    processor.SourceInfo().profile,
                    path.filename().c_str());
    }
    else if (plus.empty())
    {
        throw std::runtime_error("no HDR10+ for changed pictures");
    }
    else
    {
        std::printf("PASS changed pictures keep HDR10+: %ls\n", path.filename().c_str());
    }
    processor.Disconnect();
    if (processor.SourceInfo().baseOnly)
    {
        throw std::runtime_error("base-layer state kept after the video");
    }
}

static void Put16(std::vector<std::uint8_t>& data, const unsigned value)
{
    data.push_back(static_cast<std::uint8_t>(value >> 8U));
    data.push_back(static_cast<std::uint8_t>(value));
}

static void Put32(std::vector<std::uint8_t>& data, const std::uint32_t value)
{
    Put16(data, value >> 16U);
    Put16(data, value & 0xFFFFU);
}

// MPEG-2 CRC-32 used by PAT and PMT sections.
[[nodiscard]] static std::uint32_t Crc32(const std::uint8_t* const data, const std::size_t size)
{
    std::uint32_t crc{0xFFFFFFFFU};
    for (std::size_t i{0U}; i < size; ++i)
    {
        crc ^= static_cast<std::uint32_t>(data[i]) << 24U;
        for (int bit{0}; bit < 8; ++bit)
        {
            crc = ((crc & 0x80000000U) != 0U) ? ((crc << 1U) ^ 0x04C11DB7U) : (crc << 1U);
        }
    }
    return crc;
}

static void PutTs(std::vector<std::uint8_t>& file,
                  const unsigned pid,
                  std::uint8_t& counter,
                  const std::vector<std::uint8_t>& payload)
{
    std::size_t at{0U};
    bool start{true};
    while ((at < payload.size()) || start)
    {
        std::vector<std::uint8_t> packet(188U, 0xFFU);
        packet[0] = 0x47U;
        packet[1] = static_cast<std::uint8_t>((start ? 0x40U : 0x00U) | ((pid >> 8U) & 0x1FU));
        packet[2] = static_cast<std::uint8_t>(pid);
        const std::size_t left{payload.size() - at};
        if (left < 184U)
        {
            packet[3] = static_cast<std::uint8_t>(0x30U | (counter & 0x0FU));
            const std::size_t stuffing{184U - left};
            packet[4] = static_cast<std::uint8_t>(stuffing - 1U);
            if (stuffing > 1U)
            {
                packet[5] = 0x00U;
            }
            std::copy(payload.begin() + static_cast<std::ptrdiff_t>(at),
                      payload.end(),
                      packet.begin() + 4U + static_cast<std::ptrdiff_t>(stuffing));
            at = payload.size();
        }
        else
        {
            packet[3] = static_cast<std::uint8_t>(0x10U | (counter & 0x0FU));
            std::copy(payload.begin() + static_cast<std::ptrdiff_t>(at),
                      payload.begin() + static_cast<std::ptrdiff_t>(at + 184U),
                      packet.begin() + 4U);
            at += 184U;
        }
        counter = static_cast<std::uint8_t>(counter + 1U);
        file.insert(file.end(), packet.begin(), packet.end());
        start = false;
        if (payload.empty())
        {
            break;
        }
    }
}

[[nodiscard]] static std::vector<std::uint8_t> Section(std::vector<std::uint8_t> body)
{
    const std::uint32_t crc{Crc32(body.data(), body.size())};
    body.push_back(static_cast<std::uint8_t>(crc >> 24U));
    body.push_back(static_cast<std::uint8_t>(crc >> 16U));
    body.push_back(static_cast<std::uint8_t>(crc >> 8U));
    body.push_back(static_cast<std::uint8_t>(crc));
    std::vector<std::uint8_t> payload{0x00U};
    payload.insert(payload.end(), body.begin(), body.end());
    return payload;
}

static void PutPes(std::vector<std::uint8_t>& file,
                   const unsigned pid,
                   std::uint8_t& counter,
                   const unsigned pts,
                   const std::vector<std::uint8_t>& annex)
{
    std::vector<std::uint8_t> payload{0x00U, 0x00U, 0x01U, 0xE0U, 0x00U, 0x00U, 0x80U, 0x80U, 0x05U};
    payload.push_back(static_cast<std::uint8_t>(0x21U | ((pts >> 29U) & 0x0EU)));
    payload.push_back(static_cast<std::uint8_t>(pts >> 22U));
    payload.push_back(static_cast<std::uint8_t>(0x01U | ((pts >> 14U) & 0xFEU)));
    payload.push_back(static_cast<std::uint8_t>(pts >> 7U));
    payload.push_back(static_cast<std::uint8_t>(0x01U | ((pts << 1U) & 0xFEU)));
    payload.insert(payload.end(), annex.begin(), annex.end());
    PutTs(file, pid, counter, payload);
}

// UHD Blu-ray signals Profile 7 by PID. Dummy HEVC headers make the demuxer
// name both streams HEVC and report the 1920x1080 size in those headers.
static void WriteBlurayTs(const std::filesystem::path& path)
{
    static constexpr auto Headers{std::to_array<std::uint8_t>(
        {0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0c, 0x01, 0xff, 0xff, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0x90,
         0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x78, 0x99, 0x98, 0x09, 0x00, 0x00, 0x00, 0x01, 0x42, 0x01,
         0x01, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0x90, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x78, 0xa0,
         0x03, 0xc0, 0x80, 0x10, 0xe5, 0x96, 0x56, 0x69, 0x24, 0xca, 0xe0, 0x10, 0x00, 0x00, 0x03, 0x00, 0x10,
         0x00, 0x00, 0x03, 0x01, 0xe0, 0x80, 0x00, 0x00, 0x00, 0x01, 0x44, 0x01, 0xc1, 0x72, 0xb4, 0x62, 0x40})};
    static constexpr auto Idr{std::to_array<std::uint8_t>(
        {0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xaf, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x80})};

    std::vector<std::uint8_t> picture(Headers.begin(), Headers.end());
    picture.insert(picture.end(), Idr.begin(), Idr.end());

    std::vector<std::uint8_t> file;
    std::uint8_t patCount{0U}, pmtCount{0U}, baseCount{0U}, enhancementCount{0U};
    PutTs(file, 0U, patCount, Section({0x00U, 0xB0U, 0x0DU, 0x00U, 0x01U, 0xC1U, 0x00U, 0x00U, 0x00U, 0x01U, 0xF0U, 0x00U}));
    PutTs(file,
          0x1000U,
          pmtCount,
          Section({0x02U, 0xB0U, 0x17U, 0x00U, 0x01U, 0xC1U, 0x00U, 0x00U, 0xE0U, 0x00U, 0xF0U, 0x00U, 0x24U, 0xF0U,
                   0x11U, 0xF0U, 0x00U, 0x24U, 0xF0U, 0x15U, 0xF0U, 0x00U}));
    for (unsigned i{0U}; i < 3U; ++i)
    {
        const unsigned pts{i * 3600U};
        PutPes(file, 0x1011U, baseCount, pts, picture);
        PutPes(file, 0x1015U, enhancementCount, pts, picture);
    }

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        throw std::runtime_error("transport stream file");
    }
    output.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    if (!output)
    {
        throw std::runtime_error("transport stream bytes");
    }
}

using PlaylistItem = std::pair<std::string, std::pair<std::uint32_t, std::uint32_t>>;

[[nodiscard]] static std::vector<std::uint8_t> Playlist(const std::vector<PlaylistItem>& items)
{
    std::vector<std::uint8_t> data{'M', 'P', 'L', 'S', '0', '2', '0', '0'};
    Put32(data, 20U);
    data.resize(20U);
    Put32(data, 0U);
    Put16(data, 0U);
    Put16(data, static_cast<unsigned>(items.size()));
    Put16(data, 0U);
    for (const auto& item : items)
    {
        Put16(data, 20U);
        for (std::size_t i{0U}; i < 5U; ++i)
        {
            data.push_back(static_cast<std::uint8_t>(item.first[i]));
        }
        data.resize(data.size() + 7U);
        Put32(data, item.second.first);
        Put32(data, item.second.second);
    }
    return data;
}

// A Blu-ray clip has no Dolby Vision configuration in the transport stream.
// The probe takes PIDs 0x1011 and 0x1015 as the layered source.
static void ProbeBluray(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 1920;
    format.frame.height = 1080;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "Blu-ray probe must accept decoded input");
    const auto info{processor.SourceInfo()};
    if (!processor.Active() || !processor.ShouldProcess() || !info.present || (info.profile != 7) || !info.hdr10Base ||
        info.baseOnly)
    {
        throw std::runtime_error("Blu-ray PIDs did not select Profile 7");
    }
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "cached Blu-ray format check");
    std::printf("PASS Blu-ray source probe: %ls\n", path.filename().c_str());
}

// Profile 5 keeps its RPU behind such a filter: a picture between two of the
// file's gets the RPU of the earlier one.
static void HeldMetadata(const std::filesystem::path& path)
{
    const auto utf8{path.u8string()};
    std::atomic<bool> cancelled{false};
    const auto free{[](AVFrame* f) { av_frame_free(&f); }};
    // 2.0 s lies between two pictures of a 23.976 fps file.
    BaseLayerMetadataReader exact(reinterpret_cast<const char*>(utf8.c_str()), &cancelled);
    std::unique_ptr<AVFrame, decltype(free)> none(exact.ForTime(20000000U).dovi, free);
    BaseLayerMetadataReader held(reinterpret_cast<const char*>(utf8.c_str()), &cancelled);
    std::unique_ptr<AVFrame, decltype(free)> previous(held.ForTime(20000000U, true).dovi, free);
    if (none || !previous)
    {
        throw std::runtime_error("RPU not held for a picture between the file's");
    }
    std::printf("PASS RPU held between pictures: %ls\n", path.filename().c_str());
}

static void PutSize(std::vector<std::uint8_t>& out, const std::uint64_t size)
{
    out.push_back(0x01U);
    for (int shift{48}; shift >= 0; shift -= 8)
    {
        out.push_back(static_cast<std::uint8_t>(size >> shift));
    }
}

static void PutElement(std::vector<std::uint8_t>& out,
                       const std::initializer_list<std::uint8_t> id,
                       const std::vector<std::uint8_t>& payload)
{
    out.insert(out.end(), id);
    PutSize(out, payload.size());
    out.insert(out.end(), payload.begin(), payload.end());
}

static void EscapeRbsp(const std::vector<std::uint8_t>& rbsp, std::vector<std::uint8_t>& nal)
{
    int zeros{0};
    for (const std::uint8_t value : rbsp)
    {
        if ((zeros >= 2) && (value <= 3U))
        {
            nal.push_back(3U);
            zeros = 0;
        }
        nal.push_back(value);
        zeros = (value == 0U) ? (zeros + 1) : 0;
    }
}

static void PutFloat(std::vector<std::uint8_t>& data, const float value)
{
    std::uint32_t bits{0U};
    std::memcpy(&bits, &value, sizeof(bits));
    data.push_back(static_cast<std::uint8_t>(bits >> 24U));
    data.push_back(static_cast<std::uint8_t>(bits >> 16U));
    data.push_back(static_cast<std::uint8_t>(bits >> 8U));
    data.push_back(static_cast<std::uint8_t>(bits));
}

static void WriteHevcMkv(const std::filesystem::path& path,
                         const std::vector<std::uint8_t>& packet,
                         const std::vector<std::uint8_t>* const dvcC,
                         const std::vector<std::uint8_t>* const colour = nullptr)
{
    std::vector<std::uint8_t> video;
    PutElement(video, {0xB0U}, {0x40U});
    PutElement(video, {0xBAU}, {0x40U});
    if (colour)
    {
        PutElement(video, {0x55U, 0xB0U}, *colour);
    }
    std::vector<std::uint8_t> hvcc(23U);
    hvcc[0] = 1U;
    hvcc[21] = 3U;
    std::vector<std::uint8_t> track;
    PutElement(track, {0xD7U}, {0x01U});
    PutElement(track, {0x73U, 0xC5U}, {0x01U});
    PutElement(track, {0x83U}, {0x01U});
    PutElement(track, {0x86U}, {'V', '_', 'M', 'P', 'E', 'G', 'H', '/', 'I', 'S', 'O', '/', 'H', 'E', 'V', 'C'});
    // 25 fps in nanoseconds, so a later rate change is visible to the probe.
    PutElement(track, {0x23U, 0xE3U, 0x83U}, {0x00U, 0x00U, 0x00U, 0x00U, 0x02U, 0x62U, 0x5AU, 0x00U});
    PutElement(track, {0xE0U}, video);
    PutElement(track, {0x63U, 0xA2U}, hvcc);
    if (dvcC)
    {
        std::vector<std::uint8_t> mapping;
        PutElement(mapping, {0x41U, 0xE7U}, {0x64U, 0x76U, 0x63U, 0x43U});
        PutElement(mapping, {0x41U, 0xEDU}, *dvcC);
        PutElement(track, {0x41U, 0xE4U}, mapping);
    }

    std::vector<std::uint8_t> ebml;
    PutElement(ebml, {0x42U, 0x86U}, {0x01U});
    PutElement(ebml, {0x42U, 0xF7U}, {0x01U});
    PutElement(ebml, {0x42U, 0xF2U}, {0x04U});
    PutElement(ebml, {0x42U, 0xF3U}, {0x08U});
    PutElement(ebml, {0x42U, 0x82U}, {'m', 'a', 't', 'r', 'o', 's', 'k', 'a'});
    PutElement(ebml, {0x42U, 0x87U}, {0x04U});
    PutElement(ebml, {0x42U, 0x85U}, {0x02U});
    std::vector<std::uint8_t> info;
    PutElement(info, {0x2AU, 0xD7U, 0xB1U}, {0x0FU, 0x42U, 0x40U});
    std::vector<std::uint8_t> tracks;
    PutElement(tracks, {0xAEU}, track);
    std::vector<std::uint8_t> cluster;
    PutElement(cluster, {0xE7U}, {0x00U});
    std::vector<std::uint8_t> block{0x81U, 0x00U, 0x00U, 0x80U};
    block.insert(block.end(), packet.begin(), packet.end());
    PutElement(cluster, {0xA3U}, block);
    std::vector<std::uint8_t> segment;
    PutElement(segment, {0x15U, 0x49U, 0xA9U, 0x66U}, info);
    PutElement(segment, {0x16U, 0x54U, 0xAEU, 0x6BU}, tracks);
    PutElement(segment, {0x1FU, 0x43U, 0xB6U, 0x75U}, cluster);
    std::vector<std::uint8_t> file;
    PutElement(file, {0x1AU, 0x45U, 0xDFU, 0xA3U}, ebml);
    file.insert(file.end(), {0x18U, 0x53U, 0x80U, 0x67U, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU});
    file.insert(file.end(), segment.begin(), segment.end());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        throw std::runtime_error("matroska file");
    }
    output.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    if (!output)
    {
        throw std::runtime_error("matroska bytes");
    }
}

static void WriteProfile5(const std::filesystem::path& path)
{
    static constexpr auto Nal{std::to_array<std::uint8_t>({
        0x7c, 0x01, 0x19, 0x08, 0x09, 0x00, 0x40, 0x61, 0xb6, 0x50, 0x6f, 0x00, 0x3f, 0xf8, 0x01, 0xff, 0xc0, 0x0f,
        0xff, 0xd0, 0x00, 0x00, 0x10, 0x00, 0x00, 0x1b, 0x00, 0x00, 0x03, 0x02, 0x00, 0x00, 0x03, 0x03, 0x60, 0x00,
        0x00, 0x40, 0x00, 0x00, 0x68, 0x80, 0x00, 0x0c, 0x7c, 0x1a, 0x44, 0x80, 0x03, 0xf1, 0x6c, 0x11, 0x0c, 0x80,
        0x00, 0x04, 0x2f, 0xa9, 0x5c, 0x00, 0x00, 0x03, 0x00, 0x00, 0x20, 0x00, 0x00, 0x03, 0x00, 0x20, 0x00, 0x00,
        0x03, 0x01, 0x0a, 0xe7, 0xfa, 0x8f, 0xfa, 0x8f, 0xfa, 0x8d, 0x0a, 0xe7, 0xfa, 0x8f, 0xfa, 0x8f, 0xfa, 0x8d,
        0x0a, 0xe7, 0xff, 0xfc, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x01, 0x90, 0x81, 0xf7,
        0x38, 0x05, 0x46, 0x30, 0x08, 0x01, 0x69, 0xb9, 0x99, 0x80, 0xc0, 0x28, 0x21, 0x80, 0x08, 0x00, 0x80, 0x05,
        0xb6, 0x85, 0x41, 0x00, 0x02, 0x02, 0x00, 0x00, 0x03, 0x00, 0x08, 0x05, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03,
        0x00, 0x00, 0x03, 0x00, 0x12, 0x0c, 0x1f, 0x40, 0x00, 0x64, 0x00, 0x00, 0x03, 0x00, 0x00, 0x7b, 0x68, 0xc4,
        0x84, 0x80})};
    std::vector<std::uint8_t> packet;
    Put32(packet, static_cast<std::uint32_t>(Nal.size()));
    packet.insert(packet.end(), Nal.begin(), Nal.end());
    std::vector<std::uint8_t> dv(24U);
    dv[0] = 1U;
    dv[2] = 10U;
    dv[3] = 53U;
    WriteHevcMkv(path, packet, &dv);
}

static void WriteHdr10Plus(const std::filesystem::path& path)
{
    std::vector<std::uint8_t> mastering;
    Put16(mastering, 8500U);
    Put16(mastering, 39850U);
    Put16(mastering, 6550U);
    Put16(mastering, 2300U);
    Put16(mastering, 35400U);
    Put16(mastering, 14600U);
    Put16(mastering, 15635U);
    Put16(mastering, 16450U);
    Put32(mastering, 10000000U);
    Put32(mastering, 50U);
    std::vector<std::uint8_t> light;
    Put16(light, 1000U);
    Put16(light, 400U);

    AVDynamicHDRPlus* const plus{av_dynamic_hdr_plus_alloc(nullptr)};
    if (!plus)
    {
        throw std::runtime_error("HDR10+ allocation");
    }
    plus->itu_t_t35_country_code = 0xb5U;
    plus->application_version = 1U;
    plus->num_windows = 1U;
    auto& window{plus->params[0]};
    window.window_upper_left_corner_x = {0, 1};
    window.window_upper_left_corner_y = {0, 1};
    window.window_lower_right_corner_x = {1, 1};
    window.window_lower_right_corner_y = {1, 1};
    window.semimajor_axis_internal_ellipse = 1U;
    window.semimajor_axis_external_ellipse = 1U;
    window.semiminor_axis_external_ellipse = 1U;
    window.maxscl[0] = {1, 10};
    window.maxscl[1] = {1, 10};
    window.maxscl[2] = {1, 10};
    window.average_maxrgb = {5, 100};
    window.num_distribution_maxrgb_percentiles = 1U;
    window.distribution_maxrgb[0].percentage = 99U;
    window.distribution_maxrgb[0].percentile = {1, 10};
    window.fraction_bright_pixels = {0, 1};
    window.color_saturation_weight = {1, 1};
    plus->targeted_system_display_maximum_luminance = {400, 1};
    std::uint8_t* encoded{nullptr};
    std::size_t size{0U};
    if (av_dynamic_hdr_plus_to_t35(plus, &encoded, &size) < 0)
    {
        av_free(plus);
        throw std::runtime_error("HDR10+ T.35 encode");
    }
    av_free(plus);
    std::vector<std::uint8_t> t35{0xb5U, 0x00U, 0x3cU, 0x00U, 0x01U, 0x04U};
    t35.insert(t35.end(), encoded, encoded + size);
    av_free(encoded);

    std::vector<std::uint8_t> rbsp;
    rbsp.push_back(137U);
    rbsp.push_back(static_cast<std::uint8_t>(mastering.size()));
    rbsp.insert(rbsp.end(), mastering.begin(), mastering.end());
    rbsp.push_back(144U);
    rbsp.push_back(static_cast<std::uint8_t>(light.size()));
    rbsp.insert(rbsp.end(), light.begin(), light.end());
    rbsp.push_back(4U);
    rbsp.push_back(static_cast<std::uint8_t>(t35.size()));
    rbsp.insert(rbsp.end(), t35.begin(), t35.end());
    rbsp.push_back(0x80U);
    std::vector<std::uint8_t> sei{0x4eU, 0x01U};
    EscapeRbsp(rbsp, sei);

    std::vector<std::uint8_t> packet;
    Put32(packet, static_cast<std::uint32_t>(sei.size()));
    packet.insert(packet.end(), sei.begin(), sei.end());
    const std::vector<std::uint8_t> slice{0x02U, 0x01U, 0x00U};
    Put32(packet, static_cast<std::uint32_t>(slice.size()));
    packet.insert(packet.end(), slice.begin(), slice.end());
    WriteHevcMkv(path, packet, nullptr);
}

// Decoders that attach no picture metadata take Profile 5 RPU from the file.
static void ProbeProfile5(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "Profile 5 format check");
    const auto info{processor.SourceInfo()};
    if (!info.present || (info.profile != 5) || processor.Active())
    {
        throw std::runtime_error("Profile 5 configuration was not selected");
    }
    std::vector<BYTE> dovi, plus;
    if ((processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)) || !plus.empty())
    {
        throw std::runtime_error("no Profile 5 RPU from the file");
    }
    const auto& rpu{*reinterpret_cast<const MediaSideDataDOVIMetadata*>(dovi.data())};
    VideoFrame frame{};
    frame.format = PixelFormat::P010;
    if (!rpu.Header.disable_residual_flag || !ApplyDoviSideData(dovi, frame) || !frame.dovi)
    {
        throw std::runtime_error("renderer refuses the Profile 5 RPU");
    }
    processor.Disconnect();
    std::printf("PASS Profile 5 file metadata: %ls\n", path.filename().c_str());
}

// The same pass also supplies HDR10+ and stream mastering values.
static void ProbeHdr10Plus(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "HDR10+ format check");
    if (processor.SourceInfo().present || processor.Active())
    {
        throw std::runtime_error("HDR10+ file selected Dolby Vision");
    }
    std::vector<BYTE> plus;
    if ((processor.FileMetadata(graph.Get(), nullptr, 0, nullptr, &plus) != S_OK) ||
        (plus.size() != sizeof(MediaSideDataHDR10Plus)))
    {
        throw std::runtime_error("no HDR10+ from the file");
    }
    const auto& metadata{*reinterpret_cast<const MediaSideDataHDR10Plus*>(plus.data())};
    const auto hdr{processor.StaticHdrInfo()};
    if ((metadata.itu_t_t35_country_code != 0xb5U) || (metadata.num_windows != 1U) ||
        (std::abs(metadata.windows[0].average_maxrgb - 0.05) >= 0.0001) || !hdr.mastering || !hdr.light ||
        (std::abs(hdr.hdr.max_luma - 1000.f) >= 0.01f) || (std::abs(hdr.hdr.max_cll - 1000.f) >= 0.01f))
    {
        throw std::runtime_error("HDR10+ or stream mastering values from the file");
    }
    processor.Disconnect();
    std::printf("PASS HDR10+ file metadata: %ls\n", path.filename().c_str());
}

static void WriteProfile8(const std::filesystem::path& path)
{
    static constexpr auto Nal{std::to_array<std::uint8_t>({
        0x7c, 0x01, 0x19, 0x08, 0x09, 0x08, 0x40, 0x61, 0x36, 0x50, 0x6f, 0x00, 0x3f, 0xf8, 0x01, 0xff, 0xc0, 0x0f,
        0xff, 0xd0, 0x00, 0x00, 0x08, 0x00, 0x00, 0x06, 0x80, 0x00, 0x00, 0x40, 0x00, 0x00, 0x34, 0x00, 0x00, 0x03,
        0x02, 0x00, 0x00, 0x03, 0x01, 0xa2, 0x56, 0x60, 0x00, 0x03, 0x5e, 0xa2, 0x56, 0x6f, 0x9f, 0xce, 0xb1, 0xc2,
        0x56, 0x64, 0x4c, 0xa0, 0x00, 0x00, 0x10, 0x00, 0x00, 0x03, 0x00, 0x80, 0x00, 0x00, 0x03, 0x00, 0x80, 0x00,
        0x00, 0x03, 0x01, 0xc3, 0x62, 0x24, 0x30, 0x18, 0x60, 0xa5, 0xe3, 0x08, 0xe0, 0x51, 0x40, 0x00, 0x00, 0x1a,
        0x63, 0xe5, 0xaf, 0xff, 0xf0, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x06, 0x02, 0x07,
        0xdc, 0xe0, 0x15, 0x18, 0x30, 0x08, 0x01, 0x69, 0xb9, 0x99, 0x80, 0xc0, 0x28, 0x21, 0x80, 0x08, 0x00, 0x80,
        0x05, 0xb6, 0x85, 0x41, 0x00, 0x02, 0x02, 0x00, 0x00, 0x03, 0x00, 0x08, 0x05, 0x00, 0x00, 0x03, 0x00, 0x00,
        0x03, 0x00, 0x00, 0x03, 0x00, 0x12, 0x0c, 0x1f, 0x40, 0x00, 0x64, 0x00, 0x00, 0x03, 0x00, 0x00, 0xd2, 0xd3,
        0xf7, 0x22, 0x80})};
    std::vector<std::uint8_t> packet;
    Put32(packet, static_cast<std::uint32_t>(Nal.size()));
    packet.insert(packet.end(), Nal.begin(), Nal.end());
    std::vector<std::uint8_t> dv(24U);
    dv[0] = 1U;
    dv[2] = 16U;
    dv[3] = 53U;
    WriteHevcMkv(path, packet, &dv);
}

static void ProbeProfile8(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "Profile 8 format check");
    const auto info{processor.SourceInfo()};
    if (!info.present || (info.profile != 8) || processor.Active())
    {
        throw std::runtime_error("Profile 8 configuration was not selected");
    }
    std::vector<BYTE> dovi, plus;
    if ((processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)) || !plus.empty())
    {
        throw std::runtime_error("no Profile 8 RPU from the file");
    }
    VideoFrame frame{};
    frame.format = PixelFormat::P010;
    if (!ApplyDoviSideData(dovi, frame) || !frame.dovi)
    {
        throw std::runtime_error("renderer refuses the Profile 8 RPU");
    }
    processor.Disconnect();
    std::printf("PASS Profile 8 file metadata: %ls\n", path.filename().c_str());
}

// Container Colour is authoritative; this file has no mastering SEI.
static void WriteContainerHdr(const std::filesystem::path& path)
{
    std::vector<std::uint8_t> mastering;
    const auto put{[&](const std::uint8_t first, const std::uint8_t second, const float value)
                   {
                       std::vector<std::uint8_t> bytes;
                       PutFloat(bytes, value);
                       PutElement(mastering, {first, second}, bytes);
                   }};
    put(0x55U, 0xD1U, 0.708f);
    put(0x55U, 0xD2U, 0.292f);
    put(0x55U, 0xD3U, 0.170f);
    put(0x55U, 0xD4U, 0.797f);
    put(0x55U, 0xD5U, 0.131f);
    put(0x55U, 0xD6U, 0.046f);
    put(0x55U, 0xD7U, 0.3127f);
    put(0x55U, 0xD8U, 0.3290f);
    put(0x55U, 0xD9U, 1000.f);
    put(0x55U, 0xDAU, 0.005f);
    std::vector<std::uint8_t> colour;
    PutElement(colour, {0x55U, 0xD0U}, mastering);
    colour.push_back(0x55U);
    colour.push_back(0xBCU);
    PutSize(colour, 2U);
    colour.push_back(0x03U);
    colour.push_back(0xE8U);
    colour.push_back(0x55U);
    colour.push_back(0xBDU);
    PutSize(colour, 2U);
    colour.push_back(0x01U);
    colour.push_back(0x90U);
    std::vector<std::uint8_t> packet;
    Put32(packet, 3U);
    packet.insert(packet.end(), {0x02U, 0x01U, 0x00U});
    WriteHevcMkv(path, packet, nullptr, &colour);
}

static void ProbeContainerHdr(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "container HDR format check");
    const auto hdr{processor.StaticHdrInfo()};
    if (!hdr.mastering || !hdr.light || (std::abs(hdr.hdr.max_luma - 1000.f) >= 0.01f) ||
        (std::abs(hdr.hdr.min_luma - 0.005f) >= 0.0001f) || (std::abs(hdr.hdr.max_cll - 1000.f) >= 0.01f) ||
        (std::abs(hdr.hdr.max_fall - 400.f) >= 0.01f))
    {
        throw std::runtime_error("container mastering or light from the header");
    }
    processor.Disconnect();
    std::printf("PASS container HDR: %ls\n", path.filename().c_str());
}

// The header stays authoritative after the metadata reader sees a different SEI.
static void WriteHeaderOverSei(const std::filesystem::path& path)
{
    std::vector<std::uint8_t> mastering;
    const auto put{[&](const std::uint8_t first, const std::uint8_t second, const float value)
                   {
                       std::vector<std::uint8_t> bytes;
                       PutFloat(bytes, value);
                       PutElement(mastering, {first, second}, bytes);
                   }};
    put(0x55U, 0xD1U, 0.708f);
    put(0x55U, 0xD2U, 0.292f);
    put(0x55U, 0xD3U, 0.170f);
    put(0x55U, 0xD4U, 0.797f);
    put(0x55U, 0xD5U, 0.131f);
    put(0x55U, 0xD6U, 0.046f);
    put(0x55U, 0xD7U, 0.3127f);
    put(0x55U, 0xD8U, 0.3290f);
    put(0x55U, 0xD9U, 1000.f);
    put(0x55U, 0xDAU, 0.005f);
    std::vector<std::uint8_t> colour;
    PutElement(colour, {0x55U, 0xD0U}, mastering);
    colour.push_back(0x55U);
    colour.push_back(0xBCU);
    PutSize(colour, 2U);
    colour.push_back(0x03U);
    colour.push_back(0xE8U);
    colour.push_back(0x55U);
    colour.push_back(0xBDU);
    PutSize(colour, 2U);
    colour.push_back(0x01U);
    colour.push_back(0x90U);

    std::vector<std::uint8_t> seiMastering;
    Put16(seiMastering, 8500U);
    Put16(seiMastering, 39850U);
    Put16(seiMastering, 6550U);
    Put16(seiMastering, 2300U);
    Put16(seiMastering, 35400U);
    Put16(seiMastering, 14600U);
    Put16(seiMastering, 15635U);
    Put16(seiMastering, 16450U);
    Put32(seiMastering, 40000000U);
    Put32(seiMastering, 50U);
    std::vector<std::uint8_t> light;
    Put16(light, 4000U);
    Put16(light, 400U);
    std::vector<std::uint8_t> rbsp;
    rbsp.push_back(137U);
    rbsp.push_back(static_cast<std::uint8_t>(seiMastering.size()));
    rbsp.insert(rbsp.end(), seiMastering.begin(), seiMastering.end());
    rbsp.push_back(144U);
    rbsp.push_back(static_cast<std::uint8_t>(light.size()));
    rbsp.insert(rbsp.end(), light.begin(), light.end());
    rbsp.push_back(0x80U);
    std::vector<std::uint8_t> sei{0x4eU, 0x01U};
    EscapeRbsp(rbsp, sei);
    std::vector<std::uint8_t> packet;
    Put32(packet, static_cast<std::uint32_t>(sei.size()));
    packet.insert(packet.end(), sei.begin(), sei.end());
    const std::vector<std::uint8_t> slice{0x02U, 0x01U, 0x00U};
    Put32(packet, static_cast<std::uint32_t>(slice.size()));
    packet.insert(packet.end(), slice.begin(), slice.end());
    WriteHevcMkv(path, packet, nullptr, &colour);
}

static void ProbeHeaderOverSei(const std::filesystem::path& path)
{
    const auto utf8{path.u8string()};
    std::atomic<bool> cancelled{false};
    BaseLayerMetadataReader reader(reinterpret_cast<const char*>(utf8.c_str()), &cancelled);
    auto picture{reader.ForTime(0)};
    const auto stream{reader.StreamStaticHdr()};
    av_frame_free(&picture.dovi);
    av_frame_free(&picture.hdr10Plus);
    if (!stream.mastering || (std::abs(stream.hdr.max_luma - 4000.f) >= 0.01f) ||
        (std::abs(stream.hdr.max_cll - 4000.f) >= 0.01f))
    {
        throw std::runtime_error("4000-nit mastering SEI");
    }
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "header-over-SEI format check");
    std::vector<BYTE> plus;
    processor.FileMetadata(graph.Get(), nullptr, 0, nullptr, &plus);
    const auto hdr{processor.StaticHdrInfo()};
    if (!hdr.mastering || !hdr.light || (std::abs(hdr.hdr.max_luma - 1000.f) >= 0.01f) ||
        (std::abs(hdr.hdr.max_cll - 1000.f) >= 0.01f) || (std::abs(hdr.hdr.max_fall - 400.f) >= 0.01f))
    {
        throw std::runtime_error("container mastering lost to the stream SEI");
    }
    processor.Disconnect();
    std::printf("PASS header over SEI: %ls\n", path.filename().c_str());
}

static void PutBox32(std::vector<std::uint8_t>& out, const std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value >> 24U));
    out.push_back(static_cast<std::uint8_t>(value >> 16U));
    out.push_back(static_cast<std::uint8_t>(value >> 8U));
    out.push_back(static_cast<std::uint8_t>(value));
}

static void PutBox(std::vector<std::uint8_t>& out, const char* const type, const std::vector<std::uint8_t>& payload)
{
    PutBox32(out, static_cast<std::uint32_t>(payload.size() + 8U));
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), payload.begin(), payload.end());
}

// MP4 stores mastering and light in mdcv and clli, which FFmpeg exposes as
// codec side data. The restored FFmpeg has no MP4 muxer.
static void WriteMp4Hdr(const std::filesystem::path& path)
{
    const std::vector<std::uint8_t> sample{0x00U, 0x00U, 0x00U, 0x03U, 0x02U, 0x01U, 0x00U};
    std::vector<std::uint8_t> hvcc(23U);
    hvcc[0] = 1U;
    hvcc[21] = 3U;
    std::vector<std::uint8_t> hvccBox;
    PutBox(hvccBox, "hvcC", hvcc);

    std::vector<std::uint8_t> mdcv;
    Put16(mdcv, 8500U);
    Put16(mdcv, 39850U);
    Put16(mdcv, 6550U);
    Put16(mdcv, 2300U);
    Put16(mdcv, 35400U);
    Put16(mdcv, 14600U);
    Put16(mdcv, 15635U);
    Put16(mdcv, 16450U);
    PutBox32(mdcv, 10000000U);
    PutBox32(mdcv, 50U);
    std::vector<std::uint8_t> mdcvBox;
    PutBox(mdcvBox, "mdcv", mdcv);

    std::vector<std::uint8_t> clli;
    Put16(clli, 1000U);
    Put16(clli, 400U);
    std::vector<std::uint8_t> clliBox;
    PutBox(clliBox, "clli", clli);

    std::vector<std::uint8_t> visual(78U);
    visual[7] = 1U;
    visual[25] = 64U;
    visual[27] = 64U;
    visual[29] = 0x48U;
    visual[33] = 0x48U;
    visual[41] = 1U;
    visual[75] = 24U;
    visual[76] = 0xFFU;
    visual[77] = 0xFFU;
    visual.insert(visual.end(), hvccBox.begin(), hvccBox.end());
    visual.insert(visual.end(), mdcvBox.begin(), mdcvBox.end());
    visual.insert(visual.end(), clliBox.begin(), clliBox.end());
    std::vector<std::uint8_t> hvc1;
    PutBox(hvc1, "hvc1", visual);

    std::vector<std::uint8_t> stsd{0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U};
    stsd.insert(stsd.end(), hvc1.begin(), hvc1.end());
    std::vector<std::uint8_t> stsdBox;
    PutBox(stsdBox, "stsd", stsd);
    std::vector<std::uint8_t> stts{0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 1U};
    std::vector<std::uint8_t> sttsBox;
    PutBox(sttsBox, "stts", stts);
    std::vector<std::uint8_t> stsc{0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 1U};
    std::vector<std::uint8_t> stscBox;
    PutBox(stscBox, "stsc", stsc);
    std::vector<std::uint8_t> stsz{0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U};
    PutBox32(stsz, static_cast<std::uint32_t>(sample.size()));
    std::vector<std::uint8_t> stszBox;
    PutBox(stszBox, "stsz", stsz);
    std::vector<std::uint8_t> stco{0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 0U};
    std::vector<std::uint8_t> stcoBox;
    PutBox(stcoBox, "stco", stco);

    std::vector<std::uint8_t> stbl;
    stbl.insert(stbl.end(), stsdBox.begin(), stsdBox.end());
    stbl.insert(stbl.end(), sttsBox.begin(), sttsBox.end());
    stbl.insert(stbl.end(), stscBox.begin(), stscBox.end());
    stbl.insert(stbl.end(), stszBox.begin(), stszBox.end());
    stbl.insert(stbl.end(), stcoBox.begin(), stcoBox.end());
    std::vector<std::uint8_t> stblBox;
    PutBox(stblBox, "stbl", stbl);

    std::vector<std::uint8_t> url{0U, 0U, 0U, 1U};
    std::vector<std::uint8_t> urlBox;
    PutBox(urlBox, "url ", url);
    std::vector<std::uint8_t> dref{0U, 0U, 0U, 0U, 0U, 0U, 0U, 1U};
    dref.insert(dref.end(), urlBox.begin(), urlBox.end());
    std::vector<std::uint8_t> drefBox;
    PutBox(drefBox, "dref", dref);
    std::vector<std::uint8_t> dinfBox;
    PutBox(dinfBox, "dinf", drefBox);
    std::vector<std::uint8_t> vmhd{0U, 0U, 0U, 1U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    std::vector<std::uint8_t> vmhdBox;
    PutBox(vmhdBox, "vmhd", vmhd);

    std::vector<std::uint8_t> minf;
    minf.insert(minf.end(), vmhdBox.begin(), vmhdBox.end());
    minf.insert(minf.end(), dinfBox.begin(), dinfBox.end());
    minf.insert(minf.end(), stblBox.begin(), stblBox.end());
    std::vector<std::uint8_t> minfBox;
    PutBox(minfBox, "minf", minf);

    std::vector<std::uint8_t> hdlr(24U);
    hdlr[8] = 'v';
    hdlr[9] = 'i';
    hdlr[10] = 'd';
    hdlr[11] = 'e';
    std::vector<std::uint8_t> hdlrBox;
    PutBox(hdlrBox, "hdlr", hdlr);
    std::vector<std::uint8_t> mdhd(24U);
    mdhd[15] = 25U;
    mdhd[19] = 1U;
    mdhd[20] = 0x55U;
    mdhd[21] = 0xC4U;
    std::vector<std::uint8_t> mdhdBox;
    PutBox(mdhdBox, "mdhd", mdhd);

    std::vector<std::uint8_t> mdia;
    mdia.insert(mdia.end(), mdhdBox.begin(), mdhdBox.end());
    mdia.insert(mdia.end(), hdlrBox.begin(), hdlrBox.end());
    mdia.insert(mdia.end(), minfBox.begin(), minfBox.end());
    std::vector<std::uint8_t> mdiaBox;
    PutBox(mdiaBox, "mdia", mdia);

    std::vector<std::uint8_t> tkhd(84U);
    tkhd[3] = 7U;
    tkhd[15] = 1U;
    tkhd[23] = 1U;
    tkhd[42] = 1U;
    tkhd[58] = 1U;
    tkhd[72] = 0x40U;
    tkhd[78] = 64U;
    tkhd[82] = 64U;
    std::vector<std::uint8_t> tkhdBox;
    PutBox(tkhdBox, "tkhd", tkhd);

    std::vector<std::uint8_t> trak;
    trak.insert(trak.end(), tkhdBox.begin(), tkhdBox.end());
    trak.insert(trak.end(), mdiaBox.begin(), mdiaBox.end());
    std::vector<std::uint8_t> trakBox;
    PutBox(trakBox, "trak", trak);

    std::vector<std::uint8_t> mvhd(100U);
    mvhd[15] = 25U;
    mvhd[19] = 1U;
    mvhd[21] = 1U;
    mvhd[33] = 1U;
    mvhd[99] = 2U;
    std::vector<std::uint8_t> mvhdBox;
    PutBox(mvhdBox, "mvhd", mvhd);

    std::vector<std::uint8_t> moov;
    moov.insert(moov.end(), mvhdBox.begin(), mvhdBox.end());
    moov.insert(moov.end(), trakBox.begin(), trakBox.end());
    std::vector<std::uint8_t> moovBox;
    PutBox(moovBox, "moov", moov);

    std::vector<std::uint8_t> ftyp{'i', 's', 'o', 'm', 0U, 0U, 0U, 1U, 'i', 's', 'o', 'm', 'i', 's', 'o', '2', 'm',
                                   'p', '4', '1'};
    std::vector<std::uint8_t> ftypBox;
    PutBox(ftypBox, "ftyp", ftyp);

    const std::uint32_t chunk{static_cast<std::uint32_t>(ftypBox.size() + moovBox.size() + 8U)};
    for (std::size_t i{0U}; (i + 16U) < moovBox.size(); ++i)
    {
        if ((moovBox[i] == 's') && (moovBox[i + 1U] == 't') && (moovBox[i + 2U] == 'c') && (moovBox[i + 3U] == 'o'))
        {
            moovBox[i + 8U] = static_cast<std::uint8_t>(chunk >> 24U);
            moovBox[i + 9U] = static_cast<std::uint8_t>(chunk >> 16U);
            moovBox[i + 10U] = static_cast<std::uint8_t>(chunk >> 8U);
            moovBox[i + 11U] = static_cast<std::uint8_t>(chunk);
            break;
        }
    }

    std::vector<std::uint8_t> mdatBox;
    PutBox(mdatBox, "mdat", sample);
    std::vector<std::uint8_t> file;
    file.insert(file.end(), ftypBox.begin(), ftypBox.end());
    file.insert(file.end(), moovBox.begin(), moovBox.end());
    file.insert(file.end(), mdatBox.begin(), mdatBox.end());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        throw std::runtime_error("MP4 file");
    }
    output.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    if (!output)
    {
        throw std::runtime_error("MP4 bytes");
    }
}

static void ProbeMp4Hdr(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "MP4 HDR format check");
    const auto hdr{processor.StaticHdrInfo()};
    if (!hdr.mastering || !hdr.light || (std::abs(hdr.hdr.max_luma - 1000.f) >= 0.01f) ||
        (std::abs(hdr.hdr.min_luma - 0.005f) >= 0.0001f) || (std::abs(hdr.hdr.max_cll - 1000.f) >= 0.01f) ||
        (std::abs(hdr.hdr.max_fall - 400.f) >= 0.01f))
    {
        throw std::runtime_error("MP4 mastering or light from the header");
    }
    processor.Disconnect();
    std::printf("PASS MP4 container HDR: %ls\n", path.filename().c_str());
}

static void ProbeConnected(const std::filesystem::path& played, const std::filesystem::path& other)
{
    const auto connected{ConnectPlayback(played, other)};
    const auto walked{SourcePath(connected.graph.Get(), connected.hop)};
    const auto fallback{SourcePath(connected.graph.Get(), nullptr)};
    const auto playedPath{std::filesystem::absolute(played).wstring()};
    if ((walked != playedPath) || !fallback.empty())
    {
        throw std::runtime_error("connected pin path");
    }
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(connected.graph.Get(), connected.hop, format), "connected format check");
    const auto info{processor.SourceInfo()};
    std::vector<BYTE> dovi, plus;
    if (!info.present || (info.profile != 5) ||
        (processor.FileMetadata(connected.graph.Get(), connected.hop, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("connected pin did not read Profile 5");
    }
    processor.RefreshSource(connected.graph.Get(), connected.other);
    Check(processor.CheckFormat(connected.graph.Get(), connected.other, format), "refreshed format check");
    if (processor.SourceInfo().present || processor.SourceInfo().profile == 5)
    {
        throw std::runtime_error("RefreshSource kept the previous file");
    }
    processor.Disconnect();
    std::printf("PASS connected source path: %ls\n", played.filename().c_str());
}

// Before a pin is connected, two file sources in the graph are ambiguous:
// the probe must not pick either file.
static void ProbeTwoFiles(const std::filesystem::path& first, const std::filesystem::path& second)
{
    ComPtr<IFilterGraph> graph;
    Check(::CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph)), "two-file graph");
    ComPtr<IBaseFilter> a, b;
    Check((new FileSource(first.c_str()))->QueryInterface(IID_PPV_ARGS(&a)), "first source");
    Check((new FileSource(second.c_str()))->QueryInterface(IID_PPV_ARGS(&b)), "second source");
    Check(graph->AddFilter(a.Get(), L"SourceA"), "add first source");
    Check(graph->AddFilter(b.Get(), L"SourceB"), "add second source");
    if (!SourcePath(graph.Get(), nullptr).empty())
    {
        throw std::runtime_error("two file sources still named a path");
    }
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "two-file format check");
    std::vector<BYTE> dovi, plus;
    if (processor.SourceInfo().present ||
        (processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_FALSE))
    {
        throw std::runtime_error("two file sources selected a file");
    }
    processor.Disconnect();
    std::printf("PASS two file sources stay undecided: %ls, %ls\n", first.filename().c_str(), second.filename().c_str());
}

static void WriteMel(const std::filesystem::path& path)
{
    static constexpr auto MelBody{std::to_array<std::uint8_t>({
        0x19, 0x08, 0x09, 0x08, 0x40, 0x61, 0x36, 0x50, 0xaf, 0x00, 0x3f, 0xf8, 0x01, 0xff, 0xc0, 0x0f, 0xfc, 0x00,
        0x1f, 0xff, 0xa0, 0x00, 0x00, 0x10, 0x00, 0x00, 0x0d, 0x00, 0x00, 0x03, 0x00, 0x80, 0x00, 0x00, 0x68, 0x00,
        0x00, 0x04, 0x00, 0x00, 0x03, 0x00, 0x00, 0x40, 0x00, 0x00, 0x20, 0x00, 0x00, 0x20, 0x00, 0x00, 0x03, 0x00,
        0x04, 0x00, 0x00, 0x03, 0x02, 0x00, 0x00, 0x03, 0x02, 0x00, 0x00, 0x03, 0x00, 0x00, 0x40, 0x00, 0x00, 0x20,
        0x00, 0x00, 0x20, 0x00, 0x00, 0x39, 0x2b, 0x30, 0x00, 0x01, 0xaf, 0x51, 0x2b, 0x37, 0xcf, 0xe7, 0x58, 0xe1,
        0x2b, 0x32, 0x26, 0x50, 0x00, 0x00, 0x08, 0x00, 0x00, 0x03, 0x00, 0x40, 0x00, 0x00, 0x03, 0x00, 0x40, 0x00,
        0x00, 0x03, 0x00, 0xe1, 0xb1, 0x12, 0x18, 0x0c, 0x30, 0x52, 0xf1, 0x84, 0x70, 0x28, 0xa0, 0x00, 0x00, 0x0d,
        0x31, 0xf2, 0xd7, 0xff, 0xf8, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x03, 0x01, 0x00,
        0x7c, 0x07, 0x0a, 0x8c, 0x30, 0x08, 0x00, 0x41, 0x0a, 0x9e, 0x00, 0xc0, 0x28, 0x21, 0x58, 0x58, 0x00, 0x4a,
        0xf8, 0x00, 0x6c, 0xb0, 0x00, 0x02, 0x02, 0x1a, 0x89, 0x59, 0x88, 0x05, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03,
        0x00, 0x00, 0x03, 0x00, 0x12, 0x0c, 0x07, 0xd0, 0x00, 0x02, 0x05, 0xd2, 0x00, 0x5e, 0x25, 0x8d, 0xd4, 0xa6,
        0x80})};
    std::vector<std::uint8_t> video;
    PutElement(video, {0xB0U}, {0x40U});
    PutElement(video, {0xBAU}, {0x40U});
    std::vector<std::uint8_t> hvcc(23U);
    hvcc[0] = 1U;
    hvcc[21] = 3U;
    std::vector<std::uint8_t> dv(24U);
    dv[0] = 1U;
    dv[2] = 14U;
    dv[3] = 55U;
    dv[4] = 0x60U;
    std::vector<std::uint8_t> mapping;
    PutElement(mapping, {0x41U, 0xE7U}, {0x64U, 0x76U, 0x63U, 0x43U});
    PutElement(mapping, {0x41U, 0xEDU}, dv);
    std::vector<std::uint8_t> track;
    PutElement(track, {0xD7U}, {0x01U});
    PutElement(track, {0x73U, 0xC5U}, {0x01U});
    PutElement(track, {0x83U}, {0x01U});
    PutElement(track, {0x86U}, {'V', '_', 'M', 'P', 'E', 'G', 'H', '/', 'I', 'S', 'O', '/', 'H', 'E', 'V', 'C'});
    // 25 fps in nanoseconds, so a later rate change is visible to the probe.
    PutElement(track, {0x23U, 0xE3U, 0x83U}, {0x00U, 0x00U, 0x00U, 0x00U, 0x02U, 0x62U, 0x5AU, 0x00U});
    PutElement(track, {0xE0U}, video);
    PutElement(track, {0x63U, 0xA2U}, hvcc);
    PutElement(track, {0x41U, 0xE4U}, mapping);
    std::vector<std::uint8_t> nal{0x7cU, 0x01U};
    nal.insert(nal.end(), MelBody.begin(), MelBody.end());
    std::vector<std::uint8_t> packet;
    Put32(packet, static_cast<std::uint32_t>(nal.size()));
    packet.insert(packet.end(), nal.begin(), nal.end());
    std::vector<std::uint8_t> ebml;
    PutElement(ebml, {0x42U, 0x86U}, {0x01U});
    PutElement(ebml, {0x42U, 0xF7U}, {0x01U});
    PutElement(ebml, {0x42U, 0xF2U}, {0x04U});
    PutElement(ebml, {0x42U, 0xF3U}, {0x08U});
    PutElement(ebml, {0x42U, 0x82U}, {'m', 'a', 't', 'r', 'o', 's', 'k', 'a'});
    PutElement(ebml, {0x42U, 0x87U}, {0x04U});
    PutElement(ebml, {0x42U, 0x85U}, {0x02U});
    std::vector<std::uint8_t> info;
    PutElement(info, {0x2AU, 0xD7U, 0xB1U}, {0x0FU, 0x42U, 0x40U});
    std::vector<std::uint8_t> tracks;
    PutElement(tracks, {0xAEU}, track);
    std::vector<std::uint8_t> cluster;
    PutElement(cluster, {0xE7U}, {0x00U});
    for (unsigned i{0U}; i < 2U; ++i)
    {
        std::vector<std::uint8_t> block{0x81U, 0x00U, static_cast<std::uint8_t>(i * 40U), 0x80U};
        block.insert(block.end(), packet.begin(), packet.end());
        PutElement(cluster, {0xA3U}, block);
    }
    std::vector<std::uint8_t> segment;
    PutElement(segment, {0x15U, 0x49U, 0xA9U, 0x66U}, info);
    PutElement(segment, {0x16U, 0x54U, 0xAEU, 0x6BU}, tracks);
    PutElement(segment, {0x1FU, 0x43U, 0xB6U, 0x75U}, cluster);
    std::vector<std::uint8_t> file;
    PutElement(file, {0x1AU, 0x45U, 0xDFU, 0xA3U}, ebml);
    file.insert(file.end(), {0x18U, 0x53U, 0x80U, 0x67U, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU});
    file.insert(file.end(), segment.begin(), segment.end());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        throw std::runtime_error("MEL matroska file");
    }
    output.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    if (!output)
    {
        throw std::runtime_error("MEL matroska bytes");
    }
}

static void ProbePrepare(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "MEL format check");
    if (!processor.Active() || (processor.SourceInfo().profile != 7))
    {
        throw std::runtime_error("MEL file did not select Profile 7");
    }
    MediaFormat nv12{format};
    nv12.frame.format = PixelFormat::NV12;
    if ((processor.CheckFormat(graph.Get(), nullptr, nv12) != VFW_E_TYPE_NOT_ACCEPTED) || !processor.Active())
    {
        throw std::runtime_error("Profile 7 accepted NV12");
    }
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV probe samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "sample properties");
    Check(allocator->Commit(), "sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "sample time");
    Check(sample->SetActualDataLength(request.cbBuffer), "sample length");
    ComPtr<IMediaSample> result;
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, result), "MEL Prepare");
    ComPtr<IDvLayerSample> layer;
    DvFrameInfo info{};
    if (!result || FAILED(result.As(&layer)) || !layer ||
        FAILED(layer->GetInfo(DvTransportVersion, static_cast<UINT>(sizeof(DvFrameInfo)), &info)) || (info.pts != 0) ||
        (processor.SourceInfo().layer != DolbyVisionSource::Layer::MEL))
    {
        throw std::runtime_error("Prepare did not attach the MEL picture");
    }
    layer.Reset();
    result.Reset();
    processor.Cancel();
    ComPtr<IMediaSample> cancelled;
    if ((processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, cancelled) != S_OK) || cancelled)
    {
        throw std::runtime_error("cancelled Prepare still attached a sample");
    }
    processor.Resume();
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, result), "resumed MEL Prepare");
    if (!result)
    {
        throw std::runtime_error("Resume did not restore MEL Prepare");
    }
    result.Reset();
    Check(sample->SetPreroll(TRUE), "set preroll");
    ComPtr<IMediaSample> preroll;
    if ((processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, preroll) != S_OK) || preroll)
    {
        throw std::runtime_error("preroll Prepare still attached a sample");
    }
    Check(sample->SetPreroll(FALSE), "clear preroll");
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, result), "Prepare after preroll");
    if (!result)
    {
        throw std::runtime_error("Prepare after preroll attached no sample");
    }
    result.Reset();
    sample.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "sample decommit");
    std::printf("PASS MEL Prepare: %ls\n", path.filename().c_str());
    std::printf("PASS Profile 7 NV12 rejected: %ls\n", path.filename().c_str());
    std::printf("PASS cancel and resume Prepare: %ls\n", path.filename().c_str());
    std::printf("PASS preroll Prepare: %ls\n", path.filename().c_str());
}

// MPC advertises a field-capable type for progressive HEVC. A field sample is
// rejected; a WEAVE-marked sample is the progressive picture.
static void ProbeInterlacedMel(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    format.interlaced = true;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "interlaced MEL format check");
    if (!processor.Active() || (processor.SourceInfo().profile != 7))
    {
        throw std::runtime_error("interlaced MEL file did not select Profile 7");
    }
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV interlaced samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "interlaced sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "interlaced allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "interlaced sample properties");
    Check(allocator->Commit(), "interlaced sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "interlaced sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "interlaced sample time");
    Check(sample->SetActualDataLength(request.cbBuffer), "interlaced sample length");
    ComPtr<IMediaSample> field;
    if (processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, field) !=
        VFW_E_TYPE_NOT_ACCEPTED)
    {
        throw std::runtime_error("field MEL sample was accepted");
    }
    ComPtr<IMediaSample2> properties;
    AM_SAMPLE2_PROPERTIES value{};
    Check(sample.As(&properties), "interlaced sample properties interface");
    Check(properties->GetProperties(sizeof(value), reinterpret_cast<BYTE*>(&value)), "interlaced sample flags");
    value.dwTypeSpecificFlags |= AM_VIDEO_FLAG_WEAVE;
    Check(properties->SetProperties(sizeof(value), reinterpret_cast<BYTE*>(&value)), "WEAVE sample flags");
    ComPtr<IMediaSample> woven;
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, woven), "WEAVE MEL Prepare");
    ComPtr<IDvLayerSample> layer;
    DvFrameInfo info{};
    if (!woven || FAILED(woven.As(&layer)) || !layer ||
        FAILED(layer->GetInfo(DvTransportVersion, static_cast<UINT>(sizeof(DvFrameInfo)), &info)) || (info.pts != 0) ||
        (processor.SourceInfo().layer != DolbyVisionSource::Layer::MEL))
    {
        throw std::runtime_error("WEAVE Prepare did not attach the MEL picture");
    }
    layer.Reset();
    woven.Reset();
    sample.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "interlaced sample decommit");
    std::printf("PASS interlaced MEL Prepare: %ls\n", path.filename().c_str());
}

// While Profile 7 is layered, FileMetadata stays empty: the enhancement
// reader supplies the RPU with the MEL picture.
static void ProbeLayeredMetadata(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "layered format check");
    std::vector<BYTE> dovi, plus;
    if (!processor.Active() || (processor.SourceInfo().profile != 7) ||
        (processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_FALSE) || !dovi.empty())
    {
        throw std::runtime_error("layered Profile 7 still returned a file RPU");
    }
    processor.Disconnect();
    std::printf("PASS layered FileMetadata stays empty: %ls\n", path.filename().c_str());
}

// Prepare maps the sample time through the segment start and the playback rate
// back to the picture in the file.
static void ProbePrepareTime(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "timed MEL format check");
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV timed samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "timed sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "timed allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "timed sample properties");
    Check(allocator->Commit(), "timed sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "timed sample buffer");
    Check(sample->SetActualDataLength(request.cbBuffer), "timed sample length");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "segment sample time");
    ComPtr<IMediaSample> segmented;
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 400000, 1.0, nullptr, segmented),
          "segment MEL Prepare");
    ComPtr<IDvLayerSample> layer;
    DvFrameInfo info{};
    if (!segmented || FAILED(segmented.As(&layer)) || !layer ||
        FAILED(layer->GetInfo(DvTransportVersion, static_cast<UINT>(sizeof(DvFrameInfo)), &info)) ||
        (info.pts != FileTime(0, 400000, 1.0)))
    {
        throw std::runtime_error("Prepare did not map the segment start");
    }
    layer.Reset();
    segmented.Reset();
    start = 266667;
    stop = 533334;
    Check(sample->SetTime(&start, &stop), "rate sample time");
    ComPtr<IMediaSample> sped;
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.5, nullptr, sped), "1.5x MEL Prepare");
    if (!sped || FAILED(sped.As(&layer)) || !layer ||
        FAILED(layer->GetInfo(DvTransportVersion, static_cast<UINT>(sizeof(DvFrameInfo)), &info)) ||
        (info.pts != FileTime(266667, 0, 1.5)))
    {
        throw std::runtime_error("Prepare did not map the 1.5x sample time");
    }
    layer.Reset();
    sped.Reset();
    sample.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "timed sample decommit");
    std::printf("PASS Prepare maps segment and playback rate: %ls\n", path.filename().c_str());
}

// A decoder GPU makes Prepare require a native sample. With no decoder device,
// the software P010 sample still attaches the MEL picture.
static void ProbeSetDevice(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    ComPtr<ID3D11Device> device;
    D3D_FEATURE_LEVEL level{};
    Check(::D3D11CreateDevice(nullptr,
                              D3D_DRIVER_TYPE_HARDWARE,
                              nullptr,
                              0,
                              nullptr,
                              0,
                              D3D11_SDK_VERSION,
                              &device,
                              &level,
                              nullptr),
          "decoder device");
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV device samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "device sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "device allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "device sample properties");
    Check(allocator->Commit(), "device sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "device sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "device sample time");
    Check(sample->SetActualDataLength(request.cbBuffer), "device sample length");
    DvProcessor native;
    Check(native.SetDevice(device.Get(), nullptr), "SetDevice GPU");
    Check(native.CheckFormat(graph.Get(), nullptr, format), "MEL format after GPU SetDevice");
    ComPtr<IMediaSample> rejected;
    if (SUCCEEDED(native.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, rejected)) || rejected)
    {
        throw std::runtime_error("GPU SetDevice accepted a CPU sample");
    }
    native.Disconnect();
    DvProcessor software;
    Check(software.SetDevice(nullptr, nullptr), "SetDevice software");
    Check(software.CheckFormat(graph.Get(), nullptr, format), "MEL format after software SetDevice");
    ComPtr<IMediaSample> attached;
    Check(software.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, attached),
          "MEL Prepare after software SetDevice");
    if (!attached)
    {
        throw std::runtime_error("software SetDevice attached no MEL sample");
    }
    attached.Reset();
    sample.Reset();
    software.Disconnect();
    Check(allocator->Decommit(), "device sample decommit");
    std::printf("PASS SetDevice GPU rejects a CPU sample: %ls\n", path.filename().c_str());
    std::printf("PASS SetDevice software still prepares MEL: %ls\n", path.filename().c_str());
}

class TextureSample final : public IMediaSample, public IMediaSampleD3D11
{
    std::atomic<ULONG> refs{1U};
    ComPtr<IMediaSample> sample;
    ComPtr<ID3D11Texture2D> texture;
    UINT slice{0U};

  public:
    TextureSample(IMediaSample* const source, ID3D11Texture2D* const tex, const UINT index = 0U)
        : sample{source}, texture{tex}, slice{index}
    {
    }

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
        else
        {
            return sample->QueryInterface(id, out);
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

    STDMETHODIMP GetPointer(BYTE** out) override
    {
        return sample->GetPointer(out);
    }
    STDMETHODIMP_(LONG) GetSize() override
    {
        return sample->GetSize();
    }
    STDMETHODIMP GetTime(REFERENCE_TIME* start, REFERENCE_TIME* stop) override
    {
        return sample->GetTime(start, stop);
    }
    STDMETHODIMP SetTime(REFERENCE_TIME* start, REFERENCE_TIME* stop) override
    {
        return sample->SetTime(start, stop);
    }
    STDMETHODIMP IsSyncPoint() override
    {
        return sample->IsSyncPoint();
    }
    STDMETHODIMP SetSyncPoint(BOOL sync) override
    {
        return sample->SetSyncPoint(sync);
    }
    STDMETHODIMP IsPreroll() override
    {
        return sample->IsPreroll();
    }
    STDMETHODIMP SetPreroll(BOOL preroll) override
    {
        return sample->SetPreroll(preroll);
    }
    STDMETHODIMP_(LONG) GetActualDataLength() override
    {
        return sample->GetActualDataLength();
    }
    STDMETHODIMP SetActualDataLength(LONG length) override
    {
        return sample->SetActualDataLength(length);
    }
    STDMETHODIMP GetMediaType(AM_MEDIA_TYPE** type) override
    {
        return sample->GetMediaType(type);
    }
    STDMETHODIMP SetMediaType(AM_MEDIA_TYPE* type) override
    {
        return sample->SetMediaType(type);
    }
    STDMETHODIMP IsDiscontinuity() override
    {
        return sample->IsDiscontinuity();
    }
    STDMETHODIMP SetDiscontinuity(BOOL discontinuity) override
    {
        return sample->SetDiscontinuity(discontinuity);
    }
    STDMETHODIMP GetMediaTime(LONGLONG* start, LONGLONG* stop) override
    {
        return sample->GetMediaTime(start, stop);
    }
    STDMETHODIMP SetMediaTime(LONGLONG* start, LONGLONG* stop) override
    {
        return sample->SetMediaTime(start, stop);
    }

    STDMETHODIMP GetD3D11Texture(const int view, ID3D11Texture2D** out, UINT* outSlice) override
    {
        if (!out || !outSlice)
        {
            return E_POINTER;
        }
        if (view)
        {
            return E_INVALIDARG;
        }
        *out = texture.Get();
        (*out)->AddRef();
        *outSlice = slice;
        return S_OK;
    }
};

// After SetDevice with a decoder GPU, Prepare uploads the native P010 texture.
static void ProbeNativePrepare(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    ComPtr<ID3D11Device> device;
    D3D_FEATURE_LEVEL level{};
    Check(::D3D11CreateDevice(nullptr,
                              D3D_DRIVER_TYPE_HARDWARE,
                              nullptr,
                              0,
                              nullptr,
                              0,
                              D3D11_SDK_VERSION,
                              &device,
                              &level,
                              nullptr),
          "native decoder device");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 64;
    desc.Height = 64;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_P010;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DECODER;
    ComPtr<ID3D11Texture2D> texture;
    Check(device->CreateTexture2D(&desc, nullptr, &texture), "native P010 texture");
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV native samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "native sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "native allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "native sample properties");
    Check(allocator->Commit(), "native sample commit");
    ComPtr<IMediaSample> cpu;
    Check(allocator->GetBuffer(cpu.GetAddressOf(), nullptr, nullptr, 0), "native sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(cpu->SetTime(&start, &stop), "native sample time");
    Check(cpu->SetActualDataLength(request.cbBuffer), "native sample length");
    auto* const wrapped{new TextureSample(cpu.Get(), texture.Get())};
    ComPtr<IMediaSample> sample;
    Check(wrapped->QueryInterface(IID_PPV_ARGS(&sample)), "native sample interface");
    wrapped->Release();
    DvProcessor processor;
    Check(processor.SetDevice(device.Get(), nullptr), "native SetDevice");
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "native MEL format check");
    ComPtr<IMediaSample> result;
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, result), "native MEL Prepare");
    ComPtr<IDvLayerSample> layer;
    DvFrameInfo info{};
    if (!result || FAILED(result.As(&layer)) || !layer ||
        FAILED(layer->GetInfo(DvTransportVersion, static_cast<UINT>(sizeof(DvFrameInfo)), &info)) || (info.pts != 0) ||
        (processor.SourceInfo().layer != DolbyVisionSource::Layer::MEL))
    {
        throw std::runtime_error("native Prepare did not attach the MEL picture");
    }
    layer.Reset();
    result.Reset();
    sample.Reset();
    cpu.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "native sample decommit");
    std::printf("PASS native MEL Prepare: %ls\n", path.filename().c_str());
}

// Native Prepare requires a P010 texture on the decoder device, at least as large as the picture.
static void ProbeNativeRejects(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    ComPtr<ID3D11Device> hardware, warp;
    D3D_FEATURE_LEVEL level{};
    Check(::D3D11CreateDevice(nullptr,
                              D3D_DRIVER_TYPE_HARDWARE,
                              nullptr,
                              0,
                              nullptr,
                              0,
                              D3D11_SDK_VERSION,
                              &hardware,
                              &level,
                              nullptr),
          "native reject hardware device");
    Check(::D3D11CreateDevice(
              nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &warp, &level, nullptr),
          "native reject WARP device");
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 64;
    desc.Height = 64;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_P010;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> other, tiny, nv12;
    Check(warp->CreateTexture2D(&desc, nullptr, &other), "other-device texture");
    desc.Width = 32;
    desc.Height = 32;
    Check(hardware->CreateTexture2D(&desc, nullptr, &tiny), "undersized texture");
    desc.Width = 64;
    desc.Height = 64;
    desc.Format = DXGI_FORMAT_NV12;
    Check(hardware->CreateTexture2D(&desc, nullptr, &nv12), "NV12 texture");
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV native reject samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "native reject sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "native reject allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "native reject sample properties");
    Check(allocator->Commit(), "native reject sample commit");
    ComPtr<IMediaSample> cpu;
    Check(allocator->GetBuffer(cpu.GetAddressOf(), nullptr, nullptr, 0), "native reject sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(cpu->SetTime(&start, &stop), "native reject sample time");
    Check(cpu->SetActualDataLength(request.cbBuffer), "native reject sample length");
    const auto wrap{[&](ID3D11Texture2D* const texture)
                    {
                        auto* const wrapped{new TextureSample(cpu.Get(), texture)};
                        ComPtr<IMediaSample> sample;
                        Check(wrapped->QueryInterface(IID_PPV_ARGS(&sample)), "native reject sample interface");
                        wrapped->Release();
                        return sample;
                    }};
    DvProcessor processor;
    Check(processor.SetDevice(hardware.Get(), nullptr), "native reject SetDevice");
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "native reject MEL format check");
    ComPtr<IMediaSample> rejected;
    if (SUCCEEDED(processor.Prepare(graph.Get(), nullptr, wrap(other.Get()).Get(), format, 0, 1.0, nullptr, rejected)) ||
        rejected)
    {
        throw std::runtime_error("native Prepare accepted a texture from another device");
    }
    rejected.Reset();
    if (SUCCEEDED(processor.Prepare(graph.Get(), nullptr, wrap(tiny.Get()).Get(), format, 0, 1.0, nullptr, rejected)) ||
        rejected)
    {
        throw std::runtime_error("native Prepare accepted an undersized texture");
    }
    rejected.Reset();
    if (SUCCEEDED(processor.Prepare(graph.Get(), nullptr, wrap(nv12.Get()).Get(), format, 0, 1.0, nullptr, rejected)) ||
        rejected)
    {
        throw std::runtime_error("native Prepare accepted an NV12 texture");
    }
    rejected.Reset();
    D3D11_TEXTURE2D_DESC arrayDesc{};
    arrayDesc.Width = 64;
    arrayDesc.Height = 64;
    arrayDesc.MipLevels = 1;
    arrayDesc.ArraySize = 1;
    arrayDesc.Format = DXGI_FORMAT_P010;
    arrayDesc.SampleDesc.Count = 1;
    arrayDesc.Usage = D3D11_USAGE_DEFAULT;
    arrayDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> arrayTexture;
    Check(hardware->CreateTexture2D(&arrayDesc, nullptr, &arrayTexture), "slice texture");
    auto* const sliced{new TextureSample(cpu.Get(), arrayTexture.Get(), 1U)};
    ComPtr<IMediaSample> sliceSample;
    Check(sliced->QueryInterface(IID_PPV_ARGS(&sliceSample)), "slice sample interface");
    sliced->Release();
    if (SUCCEEDED(processor.Prepare(graph.Get(), nullptr, sliceSample.Get(), format, 0, 1.0, nullptr, rejected)) ||
        rejected)
    {
        throw std::runtime_error("native Prepare accepted texture slice 1");
    }
    sliceSample.Reset();
    cpu.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "native reject sample decommit");
    std::printf("PASS native Prepare rejects another device, an undersized texture, NV12, and slice 1: %ls\n",
                path.filename().c_str());
}

// A decoder mutex is held while Prepare reads the enhancement picture.
static void ProbeDeviceMutex(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    const HANDLE mutex{::CreateMutexW(nullptr, FALSE, nullptr)};
    if (!mutex)
    {
        throw std::runtime_error("decoder mutex");
    }
    DvProcessor processor;
    Check(processor.SetDevice(nullptr, mutex), "SetDevice mutex");
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "MEL format after mutex SetDevice");
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV mutex samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "mutex sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "mutex allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "mutex sample properties");
    Check(allocator->Commit(), "mutex sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "mutex sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "mutex sample time");
    Check(sample->SetActualDataLength(request.cbBuffer), "mutex sample length");
    ComPtr<IMediaSample> result;
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, result), "mutex MEL Prepare");
    if (!result)
    {
        throw std::runtime_error("mutex SetDevice attached no MEL sample");
    }
    result.Reset();
    sample.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "mutex sample decommit");
    ::CloseHandle(mutex);
    DvProcessor invalid;
    if (SUCCEEDED(invalid.SetDevice(nullptr, reinterpret_cast<HANDLE>(1))))
    {
        throw std::runtime_error("SetDevice accepted an invalid mutex");
    }
    std::printf("PASS SetDevice mutex still prepares MEL: %ls\n", path.filename().c_str());
    std::printf("PASS SetDevice rejects an invalid mutex: %ls\n", path.filename().c_str());
}

static void ProbeCancelMetadata(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "cancel format check");
    std::vector<BYTE> dovi, plus;
    if ((processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("Profile 5 RPU before cancel");
    }
    processor.Cancel();
    dovi.clear();
    if (processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_FALSE)
    {
        throw std::runtime_error("cancelled FileMetadata still read the file");
    }
    processor.Resume();
    dovi.clear();
    if ((processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("Resume did not restore FileMetadata");
    }
    processor.Disconnect();
    std::printf("PASS cancel and resume FileMetadata: %ls\n", path.filename().c_str());
}

static void ProbeNegativeMetadata(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "negative metadata format check");
    std::vector<BYTE> dovi, plus;
    if ((processor.FileMetadata(graph.Get(), nullptr, -1, &dovi, &plus) != S_FALSE) || !dovi.empty())
    {
        throw std::runtime_error("FileMetadata accepted a negative time");
    }
    if (processor.FileMetadata(graph.Get(), nullptr, 0, nullptr, nullptr) != S_FALSE)
    {
        throw std::runtime_error("FileMetadata with no outputs still read the file");
    }
    dovi.clear();
    if ((processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, nullptr) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("FileMetadata with only the Dolby Vision output missed the RPU");
    }
    dovi.clear();
    plus.clear();
    if ((processor.FileMetadata(graph.Get(), nullptr, 20000000, &dovi, &plus) != S_FALSE) || !dovi.empty())
    {
        throw std::runtime_error("FileMetadata past the last picture still returned an RPU");
    }
    processor.Disconnect();
    std::printf("PASS FileMetadata rejects a negative time: %ls\n", path.filename().c_str());
    std::printf("PASS FileMetadata with no outputs: %ls\n", path.filename().c_str());
    std::printf("PASS FileMetadata with only the Dolby Vision output: %ls\n", path.filename().c_str());
    std::printf("PASS FileMetadata past the last picture: %ls\n", path.filename().c_str());
}

// Prepare needs sample times, a complete P010 buffer, and a nonnegative file time.
static void ProbePrepareRejects(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "reject Prepare format check");
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV reject samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "reject sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "reject allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "reject sample properties");
    Check(allocator->Commit(), "reject sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "reject sample buffer");
    Check(sample->SetActualDataLength(request.cbBuffer), "reject sample length");
    Check(sample->SetTime(nullptr, nullptr), "clear reject sample time");
    ComPtr<IMediaSample> untimed;
    if (SUCCEEDED(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, untimed)) || untimed)
    {
        throw std::runtime_error("Prepare accepted a sample without timestamps");
    }
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "restore reject sample time");
    Check(sample->SetActualDataLength(request.cbBuffer / 2), "short reject sample");
    ComPtr<IMediaSample> truncated;
    if (SUCCEEDED(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, truncated)) || truncated)
    {
        throw std::runtime_error("Prepare accepted a truncated P010 buffer");
    }
    Check(sample->SetActualDataLength(request.cbBuffer), "restore reject sample length");
    start = -400000;
    stop = 0;
    Check(sample->SetTime(&start, &stop), "negative reject sample time");
    ComPtr<IMediaSample> negative;
    if ((processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, negative) != S_OK) || negative)
    {
        throw std::runtime_error("Prepare with a negative file time still attached a sample");
    }
    sample.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "reject sample decommit");
    std::printf("PASS Prepare rejects missing timestamps and a truncated buffer: %ls\n", path.filename().c_str());
    std::printf("PASS Prepare with a negative file time: %ls\n", path.filename().c_str());
}

// After a size change the enhancement layer is off, so Prepare returns no sample.
static void ProbeChangedPrepare(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "changed Prepare format check");
    MediaFormat changed{format};
    changed.frame.width = 128;
    changed.frame.height = 128;
    changed.frame.stride = MinimumStride(PixelFormat::P010, changed.frame.width);
    Check(processor.CheckFormat(graph.Get(), nullptr, changed), "changed Prepare size");
    if (processor.Active() || !processor.SourceInfo().baseOnly)
    {
        throw std::runtime_error("size change left Profile 7 layered");
    }
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV changed samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "changed sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "changed allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, changed.frame.stride, changed.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "changed sample properties");
    Check(allocator->Commit(), "changed sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "changed sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "changed sample time");
    Check(sample->SetActualDataLength(request.cbBuffer), "changed sample length");
    ComPtr<IMediaSample> result;
    if ((processor.Prepare(graph.Get(), nullptr, sample.Get(), changed, 0, 1.0, nullptr, result) != S_FALSE) || result)
    {
        throw std::runtime_error("Prepare after a size change still attached a sample");
    }
    sample.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "changed sample decommit");
    std::printf("PASS Prepare after a Profile 7 size change: %ls\n", path.filename().c_str());
}

// Single-layer Dolby Vision keeps the decoded sample: Prepare returns S_FALSE.
static void ProbeSingleLayerPrepare(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "single-layer Prepare format check");
    if (processor.Active() || processor.ShouldProcess())
    {
        throw std::runtime_error("single-layer file selected the enhancement layer");
    }
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV single-layer samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "single-layer sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "single-layer allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "single-layer sample properties");
    Check(allocator->Commit(), "single-layer sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "single-layer sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "single-layer sample time");
    Check(sample->SetActualDataLength(request.cbBuffer), "single-layer sample length");
    ComPtr<IMediaSample> result;
    if ((processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, result) != S_FALSE) || result)
    {
        throw std::runtime_error("single-layer Prepare attached a sample");
    }
    sample.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "single-layer sample decommit");
    std::printf("PASS single-layer Prepare: %ls\n", path.filename().c_str());
}

// 8-bit pictures leave the Dolby Vision mode unknown, so Prepare returns no sample.
static void ProbeUnknownPrepare(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::NV12;
    format.frame.stride = MinimumStride(PixelFormat::NV12, format.frame.width);
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "unknown Prepare format check");
    if (processor.Active() || !processor.ShouldProcess())
    {
        throw std::runtime_error("NV12 picture decided the DV mode");
    }
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV unknown samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "unknown sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "unknown allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::NV12, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "unknown sample properties");
    Check(allocator->Commit(), "unknown sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "unknown sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "unknown sample time");
    Check(sample->SetActualDataLength(request.cbBuffer), "unknown sample length");
    ComPtr<IMediaSample> result;
    if ((processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, result) != S_FALSE) || result)
    {
        throw std::runtime_error("NV12 Prepare while the mode is unknown attached a sample");
    }
    sample.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "unknown sample decommit");
    std::printf("PASS Prepare of NV12 while the mode is unknown: %ls\n", path.filename().c_str());
}

// Disconnect clears the source, so the next CheckFormat inspects the file again.
static void ProbeDisconnectFormat(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "MEL format before Disconnect");
    if (!processor.Active() || (processor.SourceInfo().profile != 7))
    {
        throw std::runtime_error("MEL file did not select Profile 7");
    }
    processor.Disconnect();
    if (processor.Active() || processor.SourceInfo().present)
    {
        throw std::runtime_error("Disconnect kept the Profile 7 source");
    }
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "MEL format after Disconnect");
    if (!processor.Active() || (processor.SourceInfo().profile != 7))
    {
        throw std::runtime_error("CheckFormat after Disconnect did not select Profile 7");
    }
    processor.Disconnect();
    std::printf("PASS CheckFormat after Disconnect: %ls\n", path.filename().c_str());
}

// Disconnect clears the source, so the next Prepare inspects the file again.
static void ProbeDisconnectPrepare(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    format.frame.stride = MinimumStride(PixelFormat::P010, format.frame.width);
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "MEL format before Prepare Disconnect");
    HRESULT allocatorHr{S_OK};
    auto* const rawAllocator{new CMemAllocator(NAME("DV disconnect samples"), nullptr, &allocatorHr)};
    Check(allocatorHr, "disconnect sample allocator");
    ComPtr<IMemAllocator> allocator;
    Check(rawAllocator->QueryInterface(IID_PPV_ARGS(&allocator)), "disconnect allocator interface");
    ALLOCATOR_PROPERTIES request{};
    request.cBuffers = 1;
    request.cbBuffer = static_cast<LONG>(ImageBytes(PixelFormat::P010, format.frame.stride, format.frame.height));
    request.cbAlign = 1;
    ALLOCATOR_PROPERTIES actual{};
    Check(allocator->SetProperties(&request, &actual), "disconnect sample properties");
    Check(allocator->Commit(), "disconnect sample commit");
    ComPtr<IMediaSample> sample;
    Check(allocator->GetBuffer(sample.GetAddressOf(), nullptr, nullptr, 0), "disconnect sample buffer");
    REFERENCE_TIME start{0};
    REFERENCE_TIME stop{400000};
    Check(sample->SetTime(&start, &stop), "disconnect sample time");
    Check(sample->SetActualDataLength(request.cbBuffer), "disconnect sample length");
    ComPtr<IMediaSample> first;
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, first),
          "MEL Prepare before Disconnect");
    if (!first)
    {
        throw std::runtime_error("Prepare before Disconnect attached no sample");
    }
    first.Reset();
    processor.Disconnect();
    ComPtr<IMediaSample> after;
    Check(processor.Prepare(graph.Get(), nullptr, sample.Get(), format, 0, 1.0, nullptr, after),
          "MEL Prepare after Disconnect");
    if (!after || !processor.Active() || (processor.SourceInfo().profile != 7))
    {
        throw std::runtime_error("Prepare after Disconnect did not attach the MEL picture");
    }
    after.Reset();
    sample.Reset();
    processor.Disconnect();
    Check(allocator->Decommit(), "disconnect sample decommit");
    std::printf("PASS Prepare after Disconnect: %ls\n", path.filename().c_str());
}

// Disconnect clears the source, so the next FileMetadata inspects the file again.
static void ProbeDisconnectMetadata(const std::filesystem::path& path)
{
    const auto graph{Graph(path)};
    MediaFormat format;
    format.frame.width = 64;
    format.frame.height = 64;
    format.frame.format = PixelFormat::P010;
    DvProcessor processor;
    Check(processor.CheckFormat(graph.Get(), nullptr, format), "metadata format before Disconnect");
    std::vector<BYTE> dovi;
    std::vector<BYTE> plus;
    if ((processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("FileMetadata before Disconnect missed the RPU");
    }
    processor.Disconnect();
    dovi.clear();
    plus.clear();
    if ((processor.FileMetadata(graph.Get(), nullptr, 0, &dovi, &plus) != S_OK) ||
        (dovi.size() != sizeof(MediaSideDataDOVIMetadata)))
    {
        throw std::runtime_error("FileMetadata after Disconnect missed the RPU");
    }
    processor.Disconnect();
    std::printf("PASS FileMetadata after Disconnect: %ls\n", path.filename().c_str());
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        Check(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED), "COM");
        av_log_set_callback(CaptureLog);
        const auto folder{std::filesystem::absolute(L"src/build/dv-source-probe")};
        std::filesystem::create_directories(folder);
        const auto script{folder / L"exclusive-input.avs"};
        // A renderer must consume decoded frames from the existing source,
        // never evaluate this script as another AviSynth source.
        std::ofstream(script) << "Assert(false, \"FRANKY_PROBE_EXECUTED_SCRIPT\")\n"
                                 "BlankClip(width=1280, height=720, fps=60, pixel_type=\"RGB24\")\n";
        ProbeEightBit(script);
        Probe(script);
        const auto unsupported{folder / L"player-supported-source.bin"};
        std::ofstream(unsupported) << "Source handled by the player, not a DV container";
        Probe(unsupported);
        const auto transport{folder / L"bluray.m2ts"};
        WriteBlurayTs(transport);
        ProbeBluray(transport);
        const auto playlistDir{folder / L"BDMV" / L"PLAYLIST"};
        const auto streamDir{folder / L"BDMV" / L"STREAM"};
        std::filesystem::create_directories(playlistDir);
        std::filesystem::create_directories(streamDir);
        WriteBlurayTs(streamDir / L"00001.m2ts");
        const auto playlist{playlistDir / L"00001.mpls"};
        {
            std::ofstream output(playlist, std::ios::binary | std::ios::trunc);
            const auto bytes{Playlist({{"00001", {0U, 45000U}}})};
            output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        ProbeBluray(playlist);
        const auto profile5{folder / L"profile5.mkv"};
        WriteProfile5(profile5);
        ProbeProfile5(profile5);
        ProbeSingleLayerPrepare(profile5);
        ProbeEightThenTen(profile5);
        ProbePqEight(profile5);
        ProbeRateChanged(profile5);
        ProbeResetTimeline(profile5);
        const auto profile8{folder / L"profile8.mkv"};
        WriteProfile8(profile8);
        ProbeProfile8(profile8);
        ProbeSingleLayerPrepare(profile8);
        const auto hdr10Plus{folder / L"hdr10plus.mkv"};
        WriteHdr10Plus(hdr10Plus);
        ProbeHdr10Plus(hdr10Plus);
        ProbeSingleLayerPrepare(hdr10Plus);
        ProbeRateChanged(hdr10Plus);
        const auto containerHdr{folder / L"container-hdr.mkv"};
        WriteContainerHdr(containerHdr);
        ProbeContainerHdr(containerHdr);
        ProbeSingleLayerPrepare(containerHdr);
        const auto headerOverSei{folder / L"header-over-sei.mkv"};
        WriteHeaderOverSei(headerOverSei);
        ProbeHeaderOverSei(headerOverSei);
        const auto mp4Hdr{folder / L"container-hdr.mp4"};
        WriteMp4Hdr(mp4Hdr);
        ProbeMp4Hdr(mp4Hdr);
        ProbeConnected(profile5, hdr10Plus);
        ProbeTwoFiles(profile5, hdr10Plus);
        ProbeCancelMetadata(profile5);
        ProbeNegativeMetadata(profile5);
        ProbeDisconnectMetadata(profile5);
        const auto mel{folder / L"mel.mkv"};
        WriteMel(mel);
        ProbePrepare(mel);
        ProbeUnknownPrepare(mel);
        ProbeDisconnectFormat(mel);
        ProbeDisconnectPrepare(mel);
        ProbeInterlacedMel(mel);
        ProbeLayeredMetadata(mel);
        ProbePrepareTime(mel);
        ProbePrepareRejects(mel);
        ProbeChangedPrepare(mel);
        ProbeSetDevice(mel);
        ProbeNativePrepare(mel);
        ProbeNativeRejects(mel);
        ProbeDeviceMutex(mel);
        ProbeRateChanged(mel);
        ChangedUpstream(mel);
        ChangedUpstream(hdr10Plus);
        ChangedUpstream(profile5);
        ChangedUpstream(profile8);
        if (argc > 1)
        {
            Probe(argv[1]);
        }
        if (argc > 2)
        {
            Probe(argv[2], true);
        }
        if (argc > 1)
        {
            HeldMetadata(argv[1]);
        }
        for (int i{2}; i < argc; ++i)
        {
            ChangedUpstream(argv[i]);
        }
        if (scriptExecuted)
        {
            throw std::runtime_error("DV probe executed the AviSynth source script");
        }
        av_log_set_callback(av_log_default_callback);
        ::CoUninitialize();
        return 0;
    }
    catch (std::exception& error)
    {
        std::puts(error.what());
        return 1;
    }
}
