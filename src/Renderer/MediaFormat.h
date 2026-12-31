#pragma once

#include "Renderer/Backend.h"

#ifdef _WIN32
#include <Windows.h>
#include <dshow.h>
#include <dvdmedia.h>
#endif

#include <cstddef>

struct MediaFormat
{
    VideoFrame frame;
    REFERENCE_TIME averageDuration{0};
    bool interlaced{false}, topFieldFirst{true};
    RECT source{};
    VIDEOINFOHEADER basic{};
};

[[nodiscard]] HRESULT ParseFormat(const AM_MEDIA_TYPE& type, MediaFormat& out);
// The type with the row layout we read best: bottom-up RGB (positive height)
// turned top-down, YUV rows widened to a multiple of 64 bytes with the picture
// in rcSource. Returns false when the type stays unchanged.
[[nodiscard]] bool MakePreferredLayout(AM_MEDIA_TYPE& type);

struct HdrSideDataStatus
{
    HRESULT interfaceResult{E_NOINTERFACE}, masteringResult{E_NOINTERFACE}, lightResult{E_NOINTERFACE},
        dynamicResult{E_NOINTERFACE};
    std::size_t masteringBytes{0U}, lightBytes{0U}, dynamicBytes{0U};
    bool mastering{false}, light{false}, dynamic{false}, dynamicLegacy{false};
    HRESULT doviResult{E_NOINTERFACE};
    std::size_t doviBytes{0U};
    bool dovi{false};
};

// dolbyVision false leaves a decoder's Dolby Vision metadata unused.
HdrSideDataStatus ReadHdrSideData(IMediaSample* const sample, VideoFrame& frame, const bool dolbyVision = true);

// Dolby Vision is left out only where the base layer is a picture of its own:
// HDR10 (PQ) or HLG, as in Profile 7 and 8. Profile 5 has no such base layer
// (its picture is IPT) and always keeps Dolby Vision.
[[nodiscard]] inline bool KeepsDolbyVision(const VideoFrame& base, const bool preferred, const int profile)
{
    return preferred || (profile == 5) ||
           (!((base.color.transfer == PL_COLOR_TRC_PQ) || (base.color.transfer == PL_COLOR_TRC_HLG)));
}

// SDR has a fixed brightness. HDR values in such a file (e.g. MaxCLL 1000 in
// YouTube downloads) would have it tone mapped as HDR (issue 90).
inline void DropHdrMetadataOfSdr(VideoFrame& frame)
{
    if (frame.dovi || pl_color_transfer_is_hdr(frame.color.transfer))
    {
        return;
    }
    frame.color.hdr = {};
    frame.hdr10Plus = false;
}

// True when the decoder attached Dolby Vision metadata to this sample.
[[nodiscard]] bool HasDoviSideData(IMediaSample* const sample);
// Applies decoder-layout (V2) Dolby Vision side data supplied by another source.
bool ApplyDoviSideData(const std::vector<BYTE>& data, VideoFrame& frame);
// True when the decoder attached HDR10+ dynamic metadata to this sample.
[[nodiscard]] bool HasHdr10PlusSideData(IMediaSample* const sample);
// Applies decoder-layout HDR10+ side data supplied by another source.
bool ApplyHdr10PlusSideData(const std::vector<BYTE>& data, VideoFrame& frame);
