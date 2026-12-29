// Source codec names from DirectShow subtypes.

#include "Renderer/SourceCodec.h"

#ifdef _WIN32
#include <Windows.h>
#include <initguid.h>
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

[[nodiscard]] static GUID Fourcc(const DWORD code)
{
    return {code, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
}

int main()
{
    Require(CodecSubtype(MEDIASUBTYPE_MPEG2_VIDEO) == "MPEG-2", "MPEG-2");
    Require(CodecSubtype(MEDIASUBTYPE_MPEG1Video) == "MPEG-1", "MPEG-1");
    Require(CodecSubtype(Fourcc(MAKEFOURCC('h', '2', '6', '4'))) == "H.264 / AVC", "H.264 fourcc is uppercased");
    Require(CodecSubtype(Fourcc(MAKEFOURCC('H', 'E', 'V', 'C'))) == "HEVC / H.265", "HEVC");
    Require(CodecSubtype(Fourcc(MAKEFOURCC('A', 'V', '0', '1'))) == "AV1", "AV1");
    Require(CodecSubtype(Fourcc(MAKEFOURCC('Z', 'Z', 'Z', 'Z'))).empty(), "unknown fourcc");
    Require(CodecSubtype(MEDIASUBTYPE_NV12).empty(), "a decoded subtype is not a source codec");
    std::puts("PASS source codec: MPEG-1, MPEG-2, H.264, HEVC, AV1, unknown subtype");
    return 0;
}
