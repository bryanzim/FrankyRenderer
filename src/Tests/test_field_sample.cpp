// Timing-only field samples used after the renderer owns the pixels.

#include "Renderer/FieldSample.h"

#ifdef _WIN32
#include <Windows.h>
#include <dvdmedia.h>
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

int main()
{
    QueuedVideoFrame queued;
    queued.start = 0;
    queued.stop = 400000;
    queued.first = PL_FIELD_TOP;

    auto* const first{new FieldSample(queued, 1U, 2U, 0)};
    REFERENCE_TIME start{0}, stop{0};
    Require(SUCCEEDED(first->GetTime(&start, &stop)) && (start == 0) && (stop == 200000),
            "first field is the first half");
    Require(first->field == PL_FIELD_TOP, "first field keeps the picture field");
    void* fieldId{nullptr};
    Require(SUCCEEDED(first->QueryInterface(IID_InternalFieldSample, &fieldId)) && fieldId, "internal field sample id");
    static_cast<IMediaSample*>(fieldId)->Release();
    Require(first->Release() == 0, "field sample deletes itself");

    auto* const second{new FieldSample(queued, 1U, 2U, 1)};
    Require(SUCCEEDED(second->GetTime(&start, &stop)) && (start == 200000) && (stop == 400000),
            "second field is the second half");
    Require(second->field == pl_field_other(PL_FIELD_TOP), "second field is the other parity");
    second->Release();

    auto* const motion{new FieldSample(queued, 3U, 4U, PL_FIELD_TOP, PL_FIELD_BOTTOM, 10, 20, .25f, .5f, 5U)};
    Require(motion->motion && (motion->position == .25f) && (motion->duration == .5f) && (motion->afterNext == 5U),
            "motion sample keeps blend timing");
    Require(SUCCEEDED(motion->GetTime(&start, &stop)) && (start == 10) && (stop == 20), "motion sample times");
    motion->Release();

    std::puts("PASS field sample: field halves, other parity, motion timing, internal id");
    return 0;
}
