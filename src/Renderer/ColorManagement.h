#pragma once

#include "Renderer/Backend.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <libplacebo/shaders/icc.h>
#include <libplacebo/shaders/lut.h>

struct ColorAssets
{
    pl_icc_object icc{nullptr};
    pl_custom_lut* lut{nullptr};
    pl_custom_lut* hdrLut{nullptr}; // for HDR output

    ~ColorAssets()
    {
        pl_icc_close(&icc);
        pl_lut_free(&lut);
        pl_lut_free(&hdrLut);
    }
};

[[nodiscard]] HRESULT PrepareColorAssets(const RenderSettings& settings, std::shared_ptr<ColorAssets>& out);
