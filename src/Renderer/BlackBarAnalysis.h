#pragma once

// Small asynchronous readback, shared by CPU-uploaded and native GPU input.
// Never map the decoder texture and never wait for an analysis result.

#include "Renderer/BlackBarDetector.h"
#include "Renderer/RenderProbe.h"

#ifdef _WIN32
#include <Windows.h>
#include <wrl/client.h>
#endif

#include <libplacebo/d3d11.h>
#include <libplacebo/renderer.h>

#include <cstdint>

class BlackBarAnalysis
{
    Microsoft::WRL::ComPtr<ID3D11Texture2D> target, readback;
    pl_tex wrapped{nullptr};
    pl_renderer renderer{nullptr};
    pl_gpu gpu{nullptr};
    bool pending{false};
    ULONGLONG last{0U};
    int width{0}, height{0}, sw{0}, sh{0};
    pl_color_transfer transfer{PL_COLOR_TRC_UNKNOWN};
    bool dovi{false};

  public:
    static constexpr int MaxWidth{1024}, MaxHeight{576};
    BlackBarDetector detector;
    bool failed{false};
    std::uint64_t generation{0U};

    ~BlackBarAnalysis()
    {
        Reset();
    }

    void Reset()
    {
        if (gpu)
        {
            pl_tex_destroy(gpu, &wrapped);
        }
        pl_renderer_destroy(&renderer);
        readback.Reset();
        target.Reset();
        gpu = nullptr;
        pending = false;
        last = 0U;
        sw = sh = 0;
        detector.Reset();
        failed = false;
        ++generation;
    }

    void Discontinuity()
    {
        pending = false;
        last = 0U;
        detector.Discontinuity();
        ++generation;
    }

    void Analyze(const pl_d3d11 d3d,
                 ID3D11DeviceContext* const context,
                 const pl_frame& source,
                 const int sourceW,
                 const int sourceH,
                 const BlackBarSettings& settings,
                 RenderProbe::Scope* const probe = nullptr)
    {
        if (!settings.enabled)
        {
            if (gpu)
            {
                Reset();
            }
            return;
        }
        if ((sw != sourceW) || (sh != sourceH) || (transfer != source.color.transfer) ||
            (dovi != static_cast<bool>(source.repr.dovi)))
        {
            Reset();
            sw = sourceW;
            sh = sourceH;
            transfer = source.color.transfer;
            dovi = static_cast<bool>(source.repr.dovi);
        }
        if (failed || (sourceW < 16) || (sourceH < 16))
        {
            return;
        }
        auto now{::GetTickCount64()};
        if (pending)
        {
            if (probe)
            {
                probe->Next(RenderProbe::BarsMap);
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const HRESULT hr{context->Map(readback.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)};
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
            {
                return;
            }
            pending = false;
            if (FAILED(hr))
            {
                failed = true;
                return;
            }
            if (probe)
            {
                probe->Next(RenderProbe::BarsScan);
            }
            if (detector.Observe(static_cast<const std::uint8_t*>(mapped.pData),
                                 width,
                                 height,
                                 mapped.RowPitch,
                                 sw,
                                 sh,
                                 settings,
                                 now))
            {
                ++generation;
            }
            if (probe)
            {
                probe->Next(RenderProbe::BarsMap);
            }
            context->Unmap(readback.Get(), 0);
            if (probe)
            {
                probe->Next(RenderProbe::Bars);
            }
        }
        // Only the first three observations form a fast startup burst.
        // Ambiguous dark/title frames must not cause a full scan every frame.
        const ULONGLONG interval{
            !detector.measured && (detector.samples < 3U)
                ? 0U
                : (settings.keepSubtitles || settings.dynamic || !detector.measured ? 200U : 1000U)};
        if (last && (now - last < interval))
        {
            return;
        }
        last = now;
        if (!target)
        {
            gpu = d3d->gpu;
            width = std::min(sw, MaxWidth);
            height = std::min(sh, MaxHeight);
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = desc.ArraySize = 1;
            desc.SampleDesc.Count = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            HRESULT hr{d3d->device->CreateTexture2D(&desc, nullptr, &target)};
            desc.BindFlags = 0;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (SUCCEEDED(hr))
            {
                hr = d3d->device->CreateTexture2D(&desc, nullptr, &readback);
            }
            if (FAILED(hr))
            {
                failed = true;
                return;
            }
            pl_d3d11_wrap_params wrap{};
            wrap.tex = target.Get();
            wrapped = pl_d3d11_wrap(gpu, &wrap);
            renderer = pl_renderer_create(nullptr, gpu);
            if (!wrapped || !renderer)
            {
                failed = true;
                return;
            }
        }
        pl_frame input{source};
        input.crop = {0, 0, static_cast<float>(sw), static_cast<float>(sh)};
        input.field = PL_FIELD_NONE;
        input.prev = input.next = nullptr;
        input.overlays = nullptr;
        input.num_overlays = 0;
        pl_frame output{};
        output.num_planes = 1;
        output.planes[0].texture = wrapped;
        output.planes[0].components = 4;
        for (int i{0}; i < 4; ++i)
        {
            output.planes[0].component_mapping[i] = i;
        }
        output.crop = {0, 0, static_cast<float>(width), static_cast<float>(height)};
        output.color = pl_color_space_srgb;
        output.color.hdr.max_luma = 203;
        output.repr.sys = PL_COLOR_SYSTEM_RGB;
        output.repr.levels = PL_COLOR_LEVELS_FULL;
        pl_render_params params{pl_render_fast_params};
        params.upscaler = params.downscaler = &pl_filter_bilinear;
        params.peak_detect_params = nullptr;
        params.sigmoid_params = nullptr;
        params.dither_params = nullptr;
        if (probe)
        {
            probe->Next(RenderProbe::BarsRender);
        }
        if (!pl_render_image(renderer, &input, &output, &params))
        {
            failed = true;
            return;
        }
        if (probe)
        {
            probe->Next(RenderProbe::BarsFlush);
        }
        pl_gpu_flush(gpu);
        if (probe)
        {
            probe->Next(RenderProbe::BarsCopy);
        }
        context->CopyResource(readback.Get(), target.Get());
        if (probe)
        {
            probe->Next(RenderProbe::Bars);
        }
        pending = true;
    }
};
