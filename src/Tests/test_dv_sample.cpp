// DvSample transport checks: version, payload size, null output, and plane bounds.

#ifdef _WIN32
#include <Windows.h>
#include <dshow.h>
#endif

#include "DolbyVision/Sample.h"

#include <cstdio>
#include <cstdlib>
#include <memory>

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
    auto picture{std::make_shared<DvPicture>()};
    picture->info.version = DvTransportVersion;
    picture->info.bytes = static_cast<UINT>(sizeof(DvFrameInfo));
    picture->info.pts = 420000;
    picture->info.width[0] = 1920U;
    picture->info.height[0] = 1080U;

    auto* const sample{new DvSample(nullptr, picture)};
    IDvLayerSample* layer{nullptr};
    Require(SUCCEEDED(sample->QueryInterface(__uuidof(IDvLayerSample), reinterpret_cast<void**>(&layer))) && layer,
            "layer sample interface");

    DvFrameInfo info{};
    Require(SUCCEEDED(layer->GetInfo(DvTransportVersion, static_cast<UINT>(sizeof(DvFrameInfo)), &info)) &&
                (info.pts == 420000) && (info.width[0] == 1920U) && (info.height[0] == 1080U),
            "matching version and size");
    Require(layer->GetInfo(DvTransportVersion + 1U, static_cast<UINT>(sizeof(DvFrameInfo)), &info) == E_INVALIDARG,
            "wrong transport version");
    Require(layer->GetInfo(DvTransportVersion, static_cast<UINT>(sizeof(DvFrameInfo) - 1U), &info) == E_INVALIDARG,
            "wrong payload size");
    Require(layer->GetInfo(DvTransportVersion, static_cast<UINT>(sizeof(DvFrameInfo)), nullptr) == E_POINTER,
            "null frame info");

    ID3D11Texture2D* texture{nullptr};
    Require(layer->GetPlane(2U, 0U, &texture) == E_INVALIDARG, "layer index above 1");
    Require(layer->GetPlane(0U, 3U, &texture) == E_INVALIDARG, "plane index above 2");
    Require(layer->GetPlane(0U, 0U, nullptr) == E_POINTER, "null plane output");
    Require(SUCCEEDED(layer->GetPlane(0U, 0U, &texture)) && !texture, "empty plane stays null");

    layer->Release();
    Require(sample->Release() == 0U, "sample deletes itself");
    std::puts("PASS DvSample: version, payload size, null output, plane bounds");
    return 0;
}
