// Side-data samples and the renderer allocator: copy, replace, pending type, queue buffers, grow.

#include "Renderer/SideDataAllocator.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <array>
#include <cstdio>
#include <cstdlib>

HINSTANCE g_hInst{nullptr};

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
    g_hInst = ::GetModuleHandleW(nullptr);
    HRESULT hr{S_OK};
    auto* const allocator{new SideDataAllocator(&hr)};
    Require(allocator && SUCCEEDED(hr), "allocator");
    allocator->AddRef();
    allocator->SetMinimumBuffers(4);
    ALLOCATOR_PROPERTIES request{2, 64, 1, 0};
    ALLOCATOR_PROPERTIES actual{};
    Require(SUCCEEDED(allocator->SetProperties(&request, &actual)) && (actual.cBuffers >= 4) && (actual.cbBuffer >= 64),
            "CPU queue raises the buffer count");
    Require(SUCCEEDED(allocator->Commit()), "commit");

    IMediaSample* sample{nullptr};
    Require(SUCCEEDED(allocator->GetBuffer(&sample, nullptr, nullptr, 0)) && sample, "buffer");
    IMediaSideData* side{nullptr};
    Require(SUCCEEDED(sample->QueryInterface(__uuidof(IMediaSideData), reinterpret_cast<void**>(&side))) && side,
            "side-data interface");

    const GUID type{0x11111111, 0x2222, 0x3333, {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb}};
    std::array<BYTE, 4U> payload{1, 2, 3, 4};
    Require(FAILED(side->SetSideData(type, nullptr, payload.size())), "missing side-data bytes");
    Require(FAILED(side->SetSideData(type, payload.data(), 0U)), "empty side data");
    Require(SUCCEEDED(side->SetSideData(type, payload.data(), payload.size())), "store side data");
    payload[0] = 9;
    const BYTE* stored{nullptr};
    std::size_t storedSize{0U};
    Require(SUCCEEDED(side->GetSideData(type, &stored, &storedSize)) && (storedSize == 4U) && (stored[0] == 1) &&
                (stored[3] == 4),
            "side data is copied");
    const std::array<BYTE, 6U> larger{5, 6, 7, 8, 9, 10};
    Require(SUCCEEDED(side->SetSideData(type, larger.data(), larger.size())), "replace side data");
    Require(SUCCEEDED(side->GetSideData(type, &stored, &storedSize)) && (storedSize == 6U) && (stored[0] == 5) &&
                (stored[5] == 10),
            "replacement keeps the new bytes");
    const GUID missing{0xaaaaaaaa, 0xbbbb, 0xcccc, {0xdd, 0xee, 0xff, 0x00, 0x11, 0x22, 0x33, 0x44}};
    Require(FAILED(side->GetSideData(missing, &stored, &storedSize)), "unknown side-data type");
    side->Release();

    AM_MEDIA_TYPE* attached{nullptr};
    Require((sample->GetMediaType(&attached) != S_OK) || !attached, "a plain buffer has no media type");
    if (attached)
    {
        DeleteMediaType(attached);
    }
    sample->Release();

    CMediaType pending;
    pending.SetType(&MEDIATYPE_Video);
    pending.SetSubtype(&MEDIASUBTYPE_NV12);
    allocator->SetPendingType(pending);
    Require(SUCCEEDED(allocator->GetBuffer(&sample, nullptr, nullptr, 0)) && sample, "typed buffer");
    attached = nullptr;
    Require((sample->GetMediaType(&attached) == S_OK) && attached && (attached->subtype == MEDIASUBTYPE_NV12),
            "pending type stays on the buffer");
    DeleteMediaType(attached);
    sample->Release();
    Require(SUCCEEDED(allocator->GetBuffer(&sample, nullptr, nullptr, 0)) && sample, "second typed buffer");
    attached = nullptr;
    Require((sample->GetMediaType(&attached) == S_OK) && attached, "pending type stays until a picture arrives");
    DeleteMediaType(attached);
    sample->Release();
    allocator->ClearPendingType();
    Require(SUCCEEDED(allocator->GetBuffer(&sample, nullptr, nullptr, 0)) && sample, "buffer after the type arrived");
    attached = nullptr;
    Require((sample->GetMediaType(&attached) != S_OK) || !attached, "cleared type is not attached again");
    if (attached)
    {
        DeleteMediaType(attached);
    }
    sample->Release();

    Require(SUCCEEDED(allocator->Grow(128)), "grow after the buffers return");
    ALLOCATOR_PROPERTIES grown{};
    Require(SUCCEEDED(allocator->GetProperties(&grown)) && (grown.cbBuffer >= 128), "grown buffer size");
    Require(SUCCEEDED(allocator->Grow(64)), "a smaller request leaves the grown size");
    Require(SUCCEEDED(allocator->GetBuffer(&sample, nullptr, nullptr, 0)) && sample && (sample->GetSize() >= 128),
            "grown buffer");
    Require(FAILED(allocator->Grow(256)), "grow waits until buffers are free");
    sample->Release();
    Require(SUCCEEDED(allocator->Commit()), "recommit after a refused grow");
    Require(SUCCEEDED(allocator->GetBuffer(&sample, nullptr, nullptr, 0)) && sample && (sample->GetSize() >= 128),
            "buffer after the refused grow");
    sample->Release();
    Require(SUCCEEDED(allocator->Decommit()), "decommit");
    allocator->Release();

    std::puts("PASS side data: sample copy and replace, pending type, queue buffers, grow");
    return 0;
}
