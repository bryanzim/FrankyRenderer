// Media-type color tags, nominal range, interlace flags, and VIDEOINFOHEADER defaults.

#include "Renderer/MediaFormat.h"

#ifdef _WIN32
#include <Windows.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <dvdmedia.h>
#include <mfobjects.h>
#include <uuids.h>
#endif

#include <cstdio>
#include <cstdlib>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

[[nodiscard]] static constexpr DWORD FourCC(const char a, const char b, const char c, const char d)
{
    return static_cast<DWORD>(static_cast<unsigned char>(a)) |
           (static_cast<DWORD>(static_cast<unsigned char>(b)) << 8U) |
           (static_cast<DWORD>(static_cast<unsigned char>(c)) << 16U) |
           (static_cast<DWORD>(static_cast<unsigned char>(d)) << 24U);
}

[[nodiscard]] static GUID Nv12()
{
    return {FourCC('N', 'V', '1', '2'), 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
}

[[nodiscard]] static MediaFormat ParseVideoInfo2(VIDEOINFOHEADER2& info, const GUID& subtype)
{
    AM_MEDIA_TYPE type{};
    type.majortype = MEDIATYPE_Video;
    type.subtype = subtype;
    type.formattype = FORMAT_VideoInfo2;
    type.cbFormat = sizeof(info);
    type.pbFormat = reinterpret_cast<BYTE*>(&info);
    MediaFormat format;
    Require(SUCCEEDED(ParseFormat(type, format)), "VIDEOINFOHEADER2 accepted");
    return format;
}

[[nodiscard]] static VIDEOINFOHEADER2 Nv12Info(const LONG width, const LONG height)
{
    VIDEOINFOHEADER2 info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = height;
    info.bmiHeader.biPlanes = 1U;
    info.bmiHeader.biBitCount = 12U;
    info.bmiHeader.biCompression = FourCC('N', 'V', '1', '2');
    return info;
}

int main()
{
    auto sd{Nv12Info(64, 480)};
    auto parsed{ParseVideoInfo2(sd, Nv12())};
    Require((parsed.frame.color.primaries == PL_COLOR_PRIM_BT_601_525) &&
                (parsed.frame.matrix == PL_COLOR_SYSTEM_BT_601) &&
                (parsed.frame.color.transfer == PL_COLOR_TRC_BT_1886) && (parsed.frame.levels != PL_COLOR_LEVELS_FULL),
            "480-line YUV defaults to BT.601 limited");

    auto pal{Nv12Info(64, 576)};
    parsed = ParseVideoInfo2(pal, Nv12());
    Require((parsed.frame.color.primaries == PL_COLOR_PRIM_BT_601_625) &&
                (parsed.frame.matrix == PL_COLOR_SYSTEM_BT_601),
            "576-line YUV defaults to BT.601 625");

    auto hd{Nv12Info(64, 720)};
    parsed = ParseVideoInfo2(hd, Nv12());
    Require((parsed.frame.color.primaries == PL_COLOR_PRIM_BT_709) && (parsed.frame.matrix == PL_COLOR_SYSTEM_BT_709) &&
                (parsed.frame.color.transfer == PL_COLOR_TRC_BT_1886),
            "HD YUV defaults to BT.709");

    VIDEOINFOHEADER2 rgb{};
    rgb.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    rgb.bmiHeader.biWidth = 64;
    rgb.bmiHeader.biHeight = -64;
    rgb.bmiHeader.biPlanes = 1U;
    rgb.bmiHeader.biBitCount = 24U;
    rgb.bmiHeader.biCompression = BI_RGB;
    parsed = ParseVideoInfo2(rgb, MEDIASUBTYPE_RGB24);
    Require((parsed.frame.matrix == PL_COLOR_SYSTEM_RGB) && (parsed.frame.color.transfer == PL_COLOR_TRC_SRGB) &&
                (parsed.frame.levels == PL_COLOR_LEVELS_FULL),
            "RGB defaults to sRGB full range");

    DXVA2_ExtendedFormat color{};
    color.NominalRange = DXVA2_NominalRange_0_255;
    color.VideoTransferMatrix = MFVideoTransferMatrix_BT2020_10;
    color.VideoPrimaries = MFVideoPrimaries_BT2020;
    color.VideoTransferFunction = MFVideoTransFunc_2084;
    auto tagged{Nv12Info(64, 720)};
    tagged.dwControlFlags = AMCONTROL_COLORINFO_PRESENT | color.value;
    parsed = ParseVideoInfo2(tagged, Nv12());
    Require((parsed.frame.color.primaries == PL_COLOR_PRIM_BT_2020) &&
                (parsed.frame.color.transfer == PL_COLOR_TRC_PQ) &&
                (parsed.frame.matrix == PL_COLOR_SYSTEM_BT_2020_NC) && (parsed.frame.levels == PL_COLOR_LEVELS_FULL),
            "BT.2020 PQ full range");

    color = {};
    color.VideoTransferMatrix = DXVA2_VideoTransferMatrix_BT709;
    color.VideoPrimaries = DXVA2_VideoPrimaries_BT709;
    color.VideoTransferFunction = MFVideoTransFunc_HLG;
    tagged = Nv12Info(64, 480);
    tagged.dwControlFlags = AMCONTROL_COLORINFO_PRESENT | color.value;
    parsed = ParseVideoInfo2(tagged, Nv12());
    Require((parsed.frame.color.primaries == PL_COLOR_PRIM_BT_709) &&
                (parsed.frame.color.transfer == PL_COLOR_TRC_HLG) && (parsed.frame.matrix == PL_COLOR_SYSTEM_BT_709) &&
                (parsed.frame.levels != PL_COLOR_LEVELS_FULL),
            "tagged BT.709 HLG overrides the 480-line default");

    color = {};
    color.VideoPrimaries = DXVA2_VideoPrimaries_BT470_2_SysBG;
    color.VideoTransferFunction = DXVA2_VideoTransFunc_22;
    color.VideoTransferMatrix = DXVA2_VideoTransferMatrix_BT601;
    tagged = Nv12Info(64, 720);
    tagged.dwControlFlags = AMCONTROL_COLORINFO_PRESENT | color.value;
    parsed = ParseVideoInfo2(tagged, Nv12());
    Require((parsed.frame.color.primaries == PL_COLOR_PRIM_BT_601_625) &&
                (parsed.frame.color.transfer == PL_COLOR_TRC_GAMMA22) &&
                (parsed.frame.matrix == PL_COLOR_SYSTEM_BT_601),
            "BT.601 625 gamma 2.2");

    color = {};
    color.VideoPrimaries = DXVA2_VideoPrimaries_SMPTE170M;
    tagged = Nv12Info(64, 720);
    tagged.dwControlFlags = AMCONTROL_COLORINFO_PRESENT | color.value;
    parsed = ParseVideoInfo2(tagged, Nv12());
    Require(parsed.frame.color.primaries == PL_COLOR_PRIM_BT_601_525, "SMPTE 170M primaries");

    color = {};
    color.VideoPrimaries = MFVideoPrimaries_DCI_P3;
    color.VideoTransferFunction = DXVA2_VideoTransFunc_sRGB;
    tagged = Nv12Info(64, 720);
    tagged.dwControlFlags = AMCONTROL_COLORINFO_PRESENT | color.value;
    parsed = ParseVideoInfo2(tagged, Nv12());
    Require((parsed.frame.color.primaries == PL_COLOR_PRIM_DCI_P3) &&
                (parsed.frame.color.transfer == PL_COLOR_TRC_SRGB),
            "DCI-P3 sRGB");

    color = {};
    color.VideoTransferFunction = DXVA2_VideoTransFunc_10;
    tagged = Nv12Info(64, 720);
    tagged.dwControlFlags = AMCONTROL_COLORINFO_PRESENT | color.value;
    parsed = ParseVideoInfo2(tagged, Nv12());
    Require(parsed.frame.color.transfer == PL_COLOR_TRC_LINEAR, "linear transfer");

    color = {};
    color.VideoPrimaries = MFVideoPrimaries_BT2020;
    color.VideoTransferFunction = MFVideoTransFunc_2084;
    tagged = Nv12Info(64, 720);
    tagged.dwControlFlags = color.value;
    parsed = ParseVideoInfo2(tagged, Nv12());
    Require((parsed.frame.color.primaries == PL_COLOR_PRIM_BT_709) &&
                (parsed.frame.color.transfer == PL_COLOR_TRC_BT_1886),
            "color bits without COLORINFO_PRESENT stay unused");

    auto tff{Nv12Info(64, 720)};
    tff.dwInterlaceFlags = AMINTERLACE_IsInterlaced | AMINTERLACE_Field1First;
    parsed = ParseVideoInfo2(tff, Nv12());
    Require(parsed.interlaced && parsed.topFieldFirst, "top field first");

    auto bff{Nv12Info(64, 720)};
    bff.dwInterlaceFlags = AMINTERLACE_IsInterlaced;
    parsed = ParseVideoInfo2(bff, Nv12());
    Require(parsed.interlaced && !parsed.topFieldFirst, "bottom field first");

    auto progressive{Nv12Info(64, 720)};
    parsed = ParseVideoInfo2(progressive, Nv12());
    Require(!parsed.interlaced && !parsed.topFieldFirst, "progressive VIDEOINFOHEADER2 clears field order");

    VIDEOINFOHEADER basic{};
    basic.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    basic.bmiHeader.biWidth = 64;
    basic.bmiHeader.biHeight = 480;
    basic.bmiHeader.biPlanes = 1U;
    basic.bmiHeader.biBitCount = 12U;
    basic.bmiHeader.biCompression = FourCC('N', 'V', '1', '2');
    AM_MEDIA_TYPE type{};
    type.majortype = MEDIATYPE_Video;
    type.subtype = Nv12();
    type.formattype = FORMAT_VideoInfo;
    type.cbFormat = sizeof(basic);
    type.pbFormat = reinterpret_cast<BYTE*>(&basic);
    MediaFormat videoInfo;
    Require(SUCCEEDED(ParseFormat(type, videoInfo)), "VIDEOINFOHEADER accepted");
    Require(!videoInfo.interlaced && videoInfo.topFieldFirst &&
                (videoInfo.frame.color.primaries == PL_COLOR_PRIM_BT_601_525) &&
                (videoInfo.frame.matrix == PL_COLOR_SYSTEM_BT_601),
            "VIDEOINFOHEADER keeps default field order and 480-line color");

    const auto rejected{[](const RECT& source)
                        {
                            auto info{Nv12Info(64, 720)};
                            info.rcSource = source;
                            AM_MEDIA_TYPE media{};
                            media.majortype = MEDIATYPE_Video;
                            media.subtype = Nv12();
                            media.formattype = FORMAT_VideoInfo2;
                            media.cbFormat = sizeof(info);
                            media.pbFormat = reinterpret_cast<BYTE*>(&info);
                            MediaFormat format;
                            return FAILED(ParseFormat(media, format));
                        }};
    Require(rejected({-1, 0, 64, 720}), "source left of the picture");
    Require(rejected({0, -1, 64, 720}), "source above the picture");
    Require(rejected({0, 0, 65, 720}), "source past the width");
    Require(rejected({0, 0, 64, 721}), "source past the height");

    auto inside{Nv12Info(64, 720)};
    inside.rcSource = {0, 0, 32, 720};
    parsed = ParseVideoInfo2(inside, Nv12());
    Require((parsed.source.right == 32) && (parsed.frame.width == 32), "source inside the picture is kept");

    std::puts("PASS media color: primaries, transfer, matrix, range, interlace, VIDEOINFOHEADER, source rectangle");
    return 0;
}
