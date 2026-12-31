#pragma once

// Top edge of an overlay box placed at the top of the picture (top..bottom):
// a box taller than the picture moves up into the top bar so it does not
// reach below the picture, but never above the window.

#include "Renderer/StatisticsRasterizer.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <libplacebo/gpu.h>
#include <libplacebo/renderer.h>

#include <algorithm>
#include <array>
#include <cmath>

[[nodiscard]] inline float OverlayTop(const float top, const float bottom, const float boxHeight)
{
    return std::max(0.f, std::min(top, bottom - boxHeight));
}

// Independent sRGB overlay. Only texture uploads run on the video thread.
// Uploads rotate through three textures: the shown one is still read by the
// frames queued for display, and writing it would wait for them.
class StatisticsBitmap
{
    StatisticsRasterizer rasterizer;
    pl_gpu gpu{nullptr};
    std::array<pl_tex, 3U> textures{};
    pl_tex texture{nullptr}; // the one shown
    int next{0};
    std::wstring requested;
    int width{0}, height{0}, lastViewWidth{0}, lastViewHeight{0}, requestedWidth{0}, requestedHeight{0},
        requestedSizeHeight{0};
    // Size of the image shown, smaller than width x height while an image
    // drawn for a larger view waits for its replacement.
    float shownWidth{0}, shownHeight{0};

  public:
    explicit StatisticsBitmap(const bool fitText = false) : rasterizer{fitText} {}

    ~StatisticsBitmap()
    {
        rasterizer.Stop();
        Reset();
    }

    void Reset()
    {
        rasterizer.Reset();
        for (auto& slot : textures)
        {
            if (slot)
            {
                pl_tex_destroy(gpu, &slot);
            }
        }
        texture = nullptr;
        next = 0;
        gpu = nullptr;
        requested.clear();
        width = height = lastViewWidth = lastViewHeight = requestedWidth = requestedHeight = requestedSizeHeight = 0;
        shownWidth = shownHeight = 0;
    }

    // The shown image was drawn for this view size.
    [[nodiscard]] bool DrawnFor(const int viewWidth, const int viewHeight) const
    {
        return texture && (lastViewWidth == viewWidth) && (lastViewHeight == viewHeight);
    }

    // keepOnResize: until the image for a new view size is ready, show the
    // previous one, made smaller when it no longer fits (statistics while the
    // window is resized). Otherwise nothing is shown in the meantime.
    bool Update(const pl_gpu nextGpu,
                const std::wstring& text,
                const int viewWidth,
                const int viewHeight,
                const HWND window = nullptr,
                const bool keepOnResize = false,
                const int sizeHeight = 0)
    {
        if (gpu != nextGpu)
        {
            Reset();
        }
        gpu = nextGpu;
        if ((viewWidth <= 16) || (viewHeight <= 0))
        {
            return false;
        }
        if (auto image{rasterizer.Take()};
            image && (image->viewWidth == viewWidth) && (image->viewHeight == viewHeight))
        {
            pl_tex_params params{};
            params.w = image->width;
            params.h = image->height;
            params.format = pl_find_named_fmt(gpu, "rgba8");
            params.sampleable = true;
            params.host_writable = true;
            auto& slot{textures[next]};
            bool ok{params.format && pl_tex_recreate(gpu, &slot, &params)};
            if (ok)
            {
                pl_tex_transfer_params upload{};
                upload.tex = slot;
                upload.ptr = image->pixels.data();
                ok = pl_tex_upload(gpu, &upload);
            }
            if (ok)
            {
                texture = slot;
                next = (next + 1) % 3;
                width = image->width;
                height = image->height;
                lastViewWidth = viewWidth;
                lastViewHeight = viewHeight;
            }
            else
            {
                requested.clear();
                lastViewWidth = lastViewHeight = 0;
            }
        }
        if ((text != requested) || (viewWidth != requestedWidth) || (viewHeight != requestedHeight) ||
            (sizeHeight != requestedSizeHeight))
        {
            if (rasterizer.Submit(text, viewWidth, viewHeight, window, sizeHeight))
            {
                requested = text;
                requestedWidth = viewWidth;
                requestedHeight = viewHeight;
                requestedSizeHeight = sizeHeight;
            }
        }
        shownWidth = static_cast<float>(width);
        shownHeight = static_cast<float>(height);
        if (DrawnFor(viewWidth, viewHeight))
        {
            return true;
        }
        if (!keepOnResize || !texture || (width <= 0) || (height <= 0))
        {
            return false;
        }
        const float scale{std::min({1.f,
                                    static_cast<float>(viewWidth - 16) / static_cast<float>(width),
                                    static_cast<float>(viewHeight) / static_cast<float>(height)})};
        shownWidth = static_cast<float>(width) * scale;
        shownHeight = static_cast<float>(height) * scale;
        return true;
    }

    [[nodiscard]] int Width() const
    {
        return texture ? width : 0;
    }

    [[nodiscard]] int Height() const
    {
        return texture ? height : 0;
    }

    // Width as drawn, smaller while a resized view waits for its image.
    [[nodiscard]] float ShownWidth() const
    {
        return texture ? shownWidth : 0;
    }

    // At a position in the window, e.g. a centred shortcut message.
    void DescribeAt(pl_overlay& overlay, pl_overlay_part& part, float x, float y)
    {
        const pl_rect2df whole{0, 0, 0, 0};
        Describe(overlay, part, &whole);
        x = std::round(x), y = std::round(y);
        part.dst = {x, y, x + static_cast<float>(width), y + static_cast<float>(height)};
    }

    // Top left of the window, or of the picture (x0, y0, x1, y1) when given.
    // On whole pixels: a picture centred in the window can start at 93.7, and
    // text drawn there spreads over two pixel rows and looks blurred.
    void Describe(pl_overlay& overlay, pl_overlay_part& part, const pl_rect2df* const picture = nullptr)
    {
        const float x{picture ? std::round(std::max(0.f, picture->x0)) : 0},
            y{picture ? std::round(OverlayTop(picture->y0, picture->y1, shownHeight)) : 0};
        part.src = {0, 0, static_cast<float>(width), static_cast<float>(height)};
        part.dst = {x, y, x + shownWidth, y + shownHeight};
        overlay = {};
        overlay.tex = texture;
        overlay.mode = PL_OVERLAY_NORMAL;
        overlay.coords = PL_OVERLAY_COORDS_DST_FRAME;
        overlay.repr.sys = PL_COLOR_SYSTEM_RGB;
        overlay.repr.levels = PL_COLOR_LEVELS_FULL;
        overlay.repr.alpha = PL_ALPHA_INDEPENDENT;
        overlay.color = pl_color_space_srgb;
        overlay.parts = &part;
        overlay.num_parts = 1;
    }
};
