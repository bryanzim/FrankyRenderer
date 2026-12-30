// DirectShow subtypes, plane layout, stride and image size for every accepted format.

#include "Renderer/MediaFormat.h"
#include "Renderer/PixelLayout.h"

#ifdef _WIN32
#include <Windows.h>
#include <dvdmedia.h>
#include <uuids.h>
#endif

#include <array>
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

[[nodiscard]] static GUID Subtype(const DWORD code)
{
    return {code, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
}

struct Case
{
    const char* name;
    GUID subtype;
    DWORD compression;
    PixelFormat format;
    int depth;
    int shift;
    PixelPacking packing;
    bool vu;
    int chromaX;
    int chromaY;
    int bytes;
};

[[nodiscard]] static MediaFormat
Parse(const GUID& subtype, const DWORD compression, const LONG width, const LONG height)
{
    VIDEOINFOHEADER2 info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = height;
    info.bmiHeader.biPlanes = 1U;
    info.bmiHeader.biBitCount = 12U;
    info.bmiHeader.biCompression = compression;
    AM_MEDIA_TYPE type{};
    type.majortype = MEDIATYPE_Video;
    type.subtype = subtype;
    type.formattype = FORMAT_VideoInfo2;
    type.cbFormat = sizeof(info);
    type.pbFormat = reinterpret_cast<BYTE*>(&info);
    MediaFormat format;
    Require(SUCCEEDED(ParseFormat(type, format)), "media type accepted");
    return format;
}

[[nodiscard]] static bool Rejected(const GUID& subtype, const LONG width, const LONG height)
{
    VIDEOINFOHEADER2 info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = height;
    info.bmiHeader.biPlanes = 1U;
    info.bmiHeader.biBitCount = 12U;
    info.bmiHeader.biCompression = subtype.Data1;
    AM_MEDIA_TYPE type{};
    type.majortype = MEDIATYPE_Video;
    type.subtype = subtype;
    type.formattype = FORMAT_VideoInfo2;
    type.cbFormat = sizeof(info);
    type.pbFormat = reinterpret_cast<BYTE*>(&info);
    MediaFormat format;
    return FAILED(ParseFormat(type, format));
}

int main()
{
    const GUID lavRaw{0xd80fa03c, 0x35c1, 0x4fa1, {0x8c, 0x8e, 0x37, 0x5c, 0x86, 0x67, 0x16, 0x6e}};
    const std::array cases{
        Case{"NV12",
             Subtype(FourCC('N', 'V', '1', '2')),
             FourCC('N', 'V', '1', '2'),
             PixelFormat::NV12,
             8,
             0,
             PixelPacking::SemiPlanar,
             false,
             1,
             1,
             1},
        Case{"P010",
             Subtype(FourCC('P', '0', '1', '0')),
             FourCC('P', '0', '1', '0'),
             PixelFormat::P010,
             10,
             6,
             PixelPacking::SemiPlanar,
             false,
             1,
             1,
             2},
        Case{"P012",
             Subtype(FourCC('P', '0', '1', '2')),
             FourCC('P', '0', '1', '2'),
             PixelFormat::P012,
             12,
             4,
             PixelPacking::SemiPlanar,
             false,
             1,
             1,
             2},
        Case{"P016",
             Subtype(FourCC('P', '0', '1', '6')),
             FourCC('P', '0', '1', '6'),
             PixelFormat::P016,
             16,
             0,
             PixelPacking::SemiPlanar,
             false,
             1,
             1,
             2},
        Case{"NV16",
             Subtype(FourCC('N', 'V', '1', '6')),
             FourCC('N', 'V', '1', '6'),
             PixelFormat::NV16,
             8,
             0,
             PixelPacking::SemiPlanar,
             false,
             1,
             0,
             1},
        Case{"P210",
             Subtype(FourCC('P', '2', '1', '0')),
             FourCC('P', '2', '1', '0'),
             PixelFormat::P210,
             10,
             6,
             PixelPacking::SemiPlanar,
             false,
             1,
             0,
             2},
        Case{"P216",
             Subtype(FourCC('P', '2', '1', '6')),
             FourCC('P', '2', '1', '6'),
             PixelFormat::P216,
             16,
             0,
             PixelPacking::SemiPlanar,
             false,
             1,
             0,
             2},
        Case{"YV12",
             Subtype(FourCC('Y', 'V', '1', '2')),
             FourCC('Y', 'V', '1', '2'),
             PixelFormat::YV12,
             8,
             0,
             PixelPacking::Planar,
             true,
             1,
             1,
             1},
        Case{"I420",
             Subtype(FourCC('I', '4', '2', '0')),
             FourCC('I', '4', '2', '0'),
             PixelFormat::I420,
             8,
             0,
             PixelPacking::Planar,
             false,
             1,
             1,
             1},
        Case{"IYUV",
             Subtype(FourCC('I', 'Y', 'U', 'V')),
             FourCC('I', 'Y', 'U', 'V'),
             PixelFormat::I420,
             8,
             0,
             PixelPacking::Planar,
             false,
             1,
             1,
             1},
        Case{"YV16",
             Subtype(FourCC('Y', 'V', '1', '6')),
             FourCC('Y', 'V', '1', '6'),
             PixelFormat::YV16,
             8,
             0,
             PixelPacking::Planar,
             true,
             1,
             0,
             1},
        Case{"Y42B",
             Subtype(FourCC('Y', '4', '2', 'B')),
             FourCC('Y', '4', '2', 'B'),
             PixelFormat::Y42B,
             8,
             0,
             PixelPacking::Planar,
             false,
             1,
             0,
             1},
        Case{"YV24",
             Subtype(FourCC('Y', 'V', '2', '4')),
             FourCC('Y', 'V', '2', '4'),
             PixelFormat::YV24,
             8,
             0,
             PixelPacking::Planar,
             true,
             0,
             0,
             1},
        Case{"444P",
             Subtype(FourCC('4', '4', '4', 'P')),
             FourCC('4', '4', '4', 'P'),
             PixelFormat::YUV444P8,
             8,
             0,
             PixelPacking::Planar,
             false,
             0,
             0,
             1},
        Case{"420P10",
             Subtype(FourCC('Y', '3', '\x0b', '\x0a')),
             FourCC('Y', '3', '\x0b', '\x0a'),
             PixelFormat::YUV420P10,
             10,
             0,
             PixelPacking::Planar,
             false,
             1,
             1,
             2},
        Case{"420P16",
             Subtype(FourCC('Y', '3', '\x0b', '\x10')),
             FourCC('Y', '3', '\x0b', '\x10'),
             PixelFormat::YUV420P16,
             16,
             0,
             PixelPacking::Planar,
             false,
             1,
             1,
             2},
        Case{"422P10",
             Subtype(FourCC('Y', '3', '\x0a', '\x0a')),
             FourCC('Y', '3', '\x0a', '\x0a'),
             PixelFormat::YUV422P10,
             10,
             0,
             PixelPacking::Planar,
             false,
             1,
             0,
             2},
        Case{"422P16",
             Subtype(FourCC('Y', '3', '\x0a', '\x10')),
             FourCC('Y', '3', '\x0a', '\x10'),
             PixelFormat::YUV422P16,
             16,
             0,
             PixelPacking::Planar,
             false,
             1,
             0,
             2},
        Case{"444P10",
             Subtype(FourCC('Y', '3', '\0', '\x0a')),
             FourCC('Y', '3', '\0', '\x0a'),
             PixelFormat::YUV444P10,
             10,
             0,
             PixelPacking::Planar,
             false,
             0,
             0,
             2},
        Case{"444P16",
             Subtype(FourCC('Y', '3', '\0', '\x10')),
             FourCC('Y', '3', '\0', '\x10'),
             PixelFormat::YUV444P16,
             16,
             0,
             PixelPacking::Planar,
             false,
             0,
             0,
             2},
        Case{"GBRP8",
             Subtype(FourCC('G', '3', '\0', '\x08')),
             FourCC('G', '3', '\0', '\x08'),
             PixelFormat::GBRP8,
             8,
             0,
             PixelPacking::Planar,
             false,
             0,
             0,
             1},
        Case{"GBRP10",
             Subtype(FourCC('G', '3', '\0', '\x0a')),
             FourCC('G', '3', '\0', '\x0a'),
             PixelFormat::GBRP10,
             10,
             0,
             PixelPacking::Planar,
             false,
             0,
             0,
             2},
        Case{"GBRP16",
             Subtype(FourCC('G', '3', '\0', '\x10')),
             FourCC('G', '3', '\0', '\x10'),
             PixelFormat::GBRP16,
             16,
             0,
             PixelPacking::Planar,
             false,
             0,
             0,
             2},
        Case{"YUY2",
             Subtype(FourCC('Y', 'U', 'Y', '2')),
             FourCC('Y', 'U', 'Y', '2'),
             PixelFormat::YUY2,
             8,
             0,
             PixelPacking::Packed422,
             false,
             1,
             0,
             1},
        Case{"UYVY",
             Subtype(FourCC('U', 'Y', 'V', 'Y')),
             FourCC('U', 'Y', 'V', 'Y'),
             PixelFormat::UYVY,
             8,
             0,
             PixelPacking::Packed422,
             true,
             1,
             0,
             1},
        Case{"Y210",
             Subtype(FourCC('Y', '2', '1', '0')),
             FourCC('Y', '2', '1', '0'),
             PixelFormat::Y210,
             10,
             6,
             PixelPacking::Packed422,
             false,
             1,
             0,
             2},
        Case{"Y216",
             Subtype(FourCC('Y', '2', '1', '6')),
             FourCC('Y', '2', '1', '6'),
             PixelFormat::Y216,
             16,
             0,
             PixelPacking::Packed422,
             false,
             1,
             0,
             2},
        Case{"Y410",
             Subtype(FourCC('Y', '4', '1', '0')),
             FourCC('Y', '4', '1', '0'),
             PixelFormat::Y410,
             10,
             6,
             PixelPacking::Packed444,
             false,
             0,
             0,
             2},
        Case{"Y416",
             Subtype(FourCC('Y', '4', '1', '6')),
             FourCC('Y', '4', '1', '6'),
             PixelFormat::Y416,
             16,
             0,
             PixelPacking::Packed444,
             false,
             0,
             0,
             2},
        Case{"RGB48",
             Subtype(FourCC('R', 'G', 'B', 48)),
             FourCC('R', 'G', 'B', 48),
             PixelFormat::RGB48,
             16,
             0,
             PixelPacking::PackedRGB,
             false,
             0,
             0,
             2},
        Case{"b48r",
             Subtype(FourCC('b', '4', '8', 'r')),
             FourCC('b', '4', '8', 'r'),
             PixelFormat::RGB48,
             16,
             0,
             PixelPacking::PackedRGB,
             false,
             0,
             0,
             2},
        Case{"BGR48",
             Subtype(FourCC('B', 'G', 'R', 48)),
             FourCC('B', 'G', 'R', 48),
             PixelFormat::BGR48,
             16,
             0,
             PixelPacking::PackedRGB,
             true,
             0,
             0,
             2},
        Case{"BGRA64",
             Subtype(FourCC('B', 'R', 'A', 64)),
             FourCC('B', 'R', 'A', 64),
             PixelFormat::BGRA64,
             16,
             0,
             PixelPacking::PackedRGB,
             true,
             0,
             0,
             2},
        Case{"Y800",
             Subtype(FourCC('Y', '8', '0', '0')),
             FourCC('Y', '8', '0', '0'),
             PixelFormat::GRAY8,
             8,
             0,
             PixelPacking::Gray,
             false,
             0,
             0,
             1},
        Case{"Y8",
             Subtype(FourCC('Y', '8', ' ', ' ')),
             FourCC('Y', '8', ' ', ' '),
             PixelFormat::GRAY8,
             8,
             0,
             PixelPacking::Gray,
             false,
             0,
             0,
             1},
        Case{"Y10",
             Subtype(FourCC('Y', '1', '\0', '\x0a')),
             FourCC('Y', '1', '\0', '\x0a'),
             PixelFormat::GRAY10,
             10,
             0,
             PixelPacking::Gray,
             false,
             0,
             0,
             2},
        Case{"Y16",
             Subtype(FourCC('Y', '1', '\0', '\x10')),
             FourCC('Y', '1', '\0', '\x10'),
             PixelFormat::GRAY16,
             16,
             0,
             PixelPacking::Gray,
             false,
             0,
             0,
             2},
        Case{"RGB24", MEDIASUBTYPE_RGB24, BI_RGB, PixelFormat::BGR24, 8, 0, PixelPacking::PackedRGB, true, 0, 0, 1},
        Case{"RGB32", MEDIASUBTYPE_RGB32, BI_RGB, PixelFormat::BGRX32, 8, 0, PixelPacking::PackedRGB, true, 0, 0, 1},
        Case{"ARGB32", MEDIASUBTYPE_ARGB32, BI_RGB, PixelFormat::BGRA32, 8, 0, PixelPacking::PackedRGB, true, 0, 0, 1},
    };

    for (const auto& item : cases)
    {
        const auto parsed{Parse(item.subtype, item.compression, 64, 32)};
        const auto layout{Layout(parsed.frame.format)};
        Require(parsed.frame.format == item.format, item.name);
        Require((layout.depth == item.depth) && (layout.shift == item.shift) && (layout.packing == item.packing) &&
                    (layout.vu == item.vu) && (layout.chromaX == item.chromaX) && (layout.chromaY == item.chromaY) &&
                    (layout.bytes == item.bytes),
                item.name);
        const int stride{MinimumStride(item.format, 64)};
        Require(parsed.frame.stride == stride, item.name);
        Require(ImageBytes(item.format, stride, 32) > 0U, item.name);
    }

    const auto lav{Parse(lavRaw, FourCC('N', 'V', '1', '2'), 64, 32)};
    Require(lav.frame.format == PixelFormat::NV12, "LAV raw NV12 uses biCompression");

    Require(MinimumStride(PixelFormat::NV12, 64) == 64, "NV12 stride");
    Require(ImageBytes(PixelFormat::NV12, 64, 32) == 3072U, "NV12 image bytes");
    Require(MinimumStride(PixelFormat::P010, 64) == 128, "P010 stride");
    Require(ImageBytes(PixelFormat::P010, 128, 32) == 6144U, "P010 image bytes");
    Require(MinimumStride(PixelFormat::P012, 64) == 128, "P012 stride");
    Require(MinimumStride(PixelFormat::YUY2, 64) == 128, "YUY2 packed stride");
    Require(ImageBytes(PixelFormat::YUY2, 128, 32) == 4096U, "YUY2 image bytes");
    Require(MinimumStride(PixelFormat::Y210, 64) == 256, "Y210 packed stride");
    Require(MinimumStride(PixelFormat::Y410, 64) == 256, "Y410 stride is four bytes a pixel");
    Require(MinimumStride(PixelFormat::BGR24, 64) == 192, "BGR24 rows stay DWORD aligned");
    Require(MinimumStride(PixelFormat::BGR24, 65) == 196, "BGR24 odd width rounds up");
    Require(ImageBytes(PixelFormat::I420, 64, 32) == 3072U, "I420 image bytes");
    Require(ImageBytes(PixelFormat::YV24, 64, 32) == 6144U, "YV24 image bytes");
    Require(ImageBytes(PixelFormat::GRAY8, 64, 32) == 2048U, "gray image bytes");

    Require(Rejected(Subtype(FourCC('N', 'V', '1', '2')), 63, 32), "odd NV12 width");
    Require(Rejected(Subtype(FourCC('N', 'V', '1', '2')), 64, 31), "odd NV12 height");
    Require(!Rejected(Subtype(FourCC('N', 'V', '1', '6')), 64, 31), "NV16 height need not be even");
    Require(!Rejected(Subtype(FourCC('Y', '8', '0', '0')), 63, 31), "gray accepts an odd size");
    Require(Rejected(Subtype(FourCC('X', 'X', 'X', 'X')), 64, 32), "unknown subtype");
    Require(Rejected(MEDIASUBTYPE_RGB24, 0, 32), "zero width");
    Require(Rejected(MEDIASUBTYPE_RGB24, -64, 32), "negative width");
    Require(Rejected(Subtype(FourCC('N', 'V', '1', '2')), 64, 0), "zero height");
    Require(!Rejected(Subtype(FourCC('N', 'V', '1', '2')), 16384, 32), "width 16384");
    Require(Rejected(Subtype(FourCC('N', 'V', '1', '2')), 16385, 32), "width above 16384");
    Require(!Rejected(Subtype(FourCC('N', 'V', '1', '2')), 64, 16384), "height 16384");
    Require(Rejected(Subtype(FourCC('N', 'V', '1', '2')), 64, 16385), "height above 16384");
    Require(Rejected(Subtype(FourCC('N', 'V', '1', '2')), 64, LONG_MIN), "LONG_MIN height");
    Require(Rejected(Subtype(FourCC('N', 'V', '1', '2')), 64, -16385), "NV12 height -16385");

    VIDEOINFOHEADER2 info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 64;
    info.bmiHeader.biHeight = 32;
    info.bmiHeader.biPlanes = 1U;
    info.bmiHeader.biBitCount = 12U;
    info.bmiHeader.biCompression = FourCC('N', 'V', '1', '2');
    AM_MEDIA_TYPE type{};
    type.majortype = MEDIATYPE_Video;
    type.subtype = Subtype(FourCC('N', 'V', '1', '2'));
    type.formattype = FORMAT_VideoInfo2;
    type.cbFormat = sizeof(info);
    type.pbFormat = reinterpret_cast<BYTE*>(&info);
    MediaFormat format;
    type.pbFormat = nullptr;
    Require(FAILED(ParseFormat(type, format)), "missing format block");
    type.pbFormat = reinterpret_cast<BYTE*>(&info);
    type.majortype = MEDIATYPE_Audio;
    Require(FAILED(ParseFormat(type, format)), "non-video major type");
    type.majortype = MEDIATYPE_Video;
    type.cbFormat = sizeof(VIDEOINFOHEADER2) - 1U;
    Require(FAILED(ParseFormat(type, format)), "truncated VIDEOINFOHEADER2");
    VIDEOINFOHEADER basic{};
    basic.bmiHeader = info.bmiHeader;
    type.formattype = FORMAT_VideoInfo;
    type.cbFormat = sizeof(VIDEOINFOHEADER) - 1U;
    type.pbFormat = reinterpret_cast<BYTE*>(&basic);
    Require(FAILED(ParseFormat(type, format)), "truncated VIDEOINFOHEADER");
    type.formattype = FORMAT_None;
    type.cbFormat = sizeof(info);
    type.pbFormat = reinterpret_cast<BYTE*>(&info);
    Require(FAILED(ParseFormat(type, format)), "unknown format type");
    type.formattype = FORMAT_VideoInfo2;
    type.cbFormat = 0U;
    type.pbFormat = reinterpret_cast<BYTE*>(&info);
    Require(FAILED(ParseFormat(type, format)), "VIDEOINFOHEADER2 cbFormat 0");
    type.formattype = FORMAT_MPEG2Video;
    type.cbFormat = sizeof(info);
    Require(FAILED(ParseFormat(type, format)), "FORMAT_MPEG2Video");
    type.formattype = FORMAT_VideoInfo;
    type.cbFormat = sizeof(basic);
    type.pbFormat = reinterpret_cast<BYTE*>(&basic);
    basic.bmiHeader.biWidth = 0;
    Require(FAILED(ParseFormat(type, format)), "VIDEOINFOHEADER zero width");
    basic.bmiHeader.biWidth = 64;
    basic.bmiHeader.biHeight = 0;
    Require(FAILED(ParseFormat(type, format)), "VIDEOINFOHEADER zero height");
    type.formattype = FORMAT_VideoInfo2;
    type.subtype = lavRaw;
    type.cbFormat = sizeof(info);
    type.pbFormat = reinterpret_cast<BYTE*>(&info);
    info.bmiHeader.biWidth = 64;
    info.bmiHeader.biHeight = 32;
    info.bmiHeader.biCompression = FourCC('X', 'X', 'X', 'X');
    Require(FAILED(ParseFormat(type, format)), "LAV raw unknown compression");

    std::puts("PASS pixel formats: subtypes, layout, stride, image size, odd chroma, unknown types, "
              "zero height, 16384 bounds, LONG_MIN height, missing format, non-video, truncated format, "
              "negative width, unknown format type, NV12 height -16385, cbFormat 0, MPEG2 format, "
              "VIDEOINFOHEADER zero size, LAV raw unknown compression");
    return 0;
}
