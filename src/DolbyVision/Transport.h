#pragma once

// Internal prepared-frame payload, not a public decoder API. All consumers
// must use the same libplacebo API and validate payload size before copying.

#ifdef _WIN32
#include <Windows.h>
#include <d3d11.h>
#include <unknwn.h>
#endif

#include <libplacebo/colorspace.h>

#include <array>

inline constexpr UINT DvTransportVersion{2U}; // MEL carries only layer zero; FEL carries both layers.

struct DvFrameInfo
{
    UINT version, placeboApi, bytes;
    std::array<UINT, 2U> width{}, height{};
    LONGLONG pts;
    pl_dovi_metadata dovi;
    pl_color_space color;
};

static_assert(sizeof(DvFrameInfo{}.width) == sizeof(UINT[2]));
static_assert(sizeof(DvFrameInfo{}.height) == sizeof(UINT[2]));
static_assert(alignof(decltype(DvFrameInfo{}.width)) == alignof(UINT[2]));
static_assert(alignof(decltype(DvFrameInfo{}.height)) == alignof(UINT[2]));

MIDL_INTERFACE("2B0D4666-795D-43DA-9905-4F3D501386EB") IDvLayerSample : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetInfo(UINT version, UINT bytes, DvFrameInfo * info) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPlane(UINT layer, UINT plane, ID3D11Texture2D * *texture) = 0;
};
