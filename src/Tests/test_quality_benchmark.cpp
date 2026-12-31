// The quality measurement keeps exactly the upgrades that fit its budget:
// none for an impossible budget, all for a generous one. Hybrid laptops often
// drive the panel from the integrated GPU; when an NVIDIA adapter is present
// the measurement uses that card even if it owns no display output.

#include "Renderer/QualityBenchmark.h"

#ifdef _WIN32
#include <Windows.h>
#include <dxgi.h>
#include <wrl/client.h>
#endif

#include <cstdio>
#include <cstring>
#include <stdexcept>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        throw std::runtime_error(message);
    }
}

// Prefer the NVIDIA adapter when the machine has one, including a laptop GPU
// with no outputs of its own.
[[nodiscard]] static bool NvidiaAdapter(LUID& luid)
{
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(::CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    {
        return false;
    }
    for (UINT index{0U};; ++index)
    {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND)
        {
            break;
        }
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0U) &&
            (desc.VendorId == 0x10deU))
        {
            luid = desc.AdapterLuid;
            return true;
        }
    }
    return false;
}

int main()
{
    try
    {
        BenchmarkTarget display;
        Require(FindBenchmarkTarget(::MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), display), "display target");
        Require((display.width > 0) && (display.height > 0) && (display.refresh > 0), "display mode");
        LUID nvidia{};
        if (NvidiaAdapter(nvidia))
        {
            display.adapter = nvidia;
        }

        std::atomic<float> progress{0};
        BenchmarkResult result;
        {
            QualityBenchmark benchmark;
            result = benchmark.Run(PlaceboSettings{}, display, &progress);
        }
        Require(result.ok && (progress == 1.f), "measurement completes");
        Require((result.milliseconds <= result.budget) || !result.upgrades, "chosen settings fit the budget");
        std::printf("Display %dx%d @ %.0f Hz: %ls, %.2f of %.2f ms\n",
                    display.width,
                    display.height,
                    display.refresh,
                    DescribeMeasuredQuality(result.upgrades).c_str(),
                    result.milliseconds,
                    result.budget);

        auto impossible{display};
        impossible.refresh = 1e6; // 0.0005 ms
        {
            QualityBenchmark benchmark;
            result = benchmark.Run(PlaceboSettings{}, impossible);
        }
        Require(result.ok && !result.upgrades, "nothing fits an impossible budget");

        // A generous budget at 4K, where 2x upscaling shaders take part (as in playback).
        auto generous{display};
        generous.refresh = .25; // 3 s
        generous.width = 3840;
        generous.height = 2160;
        {
            QualityBenchmark benchmark;
            result = benchmark.Run(PlaceboSettings{}, generous);
        }
        const auto light{result};
        Require(result.ok && (result.upgrades == 127), "every upgrade fits a generous budget");
        PlaceboSettings applied;
        ApplyMeasuredQuality(applied, result.upgrades);
        Require(MatchQualityPreset(applied) == 2, "all upgrades equal the High Quality preset");

        // Active shaders and Smooth Motion are part of the measured work.
        {
            PlaceboSettings loaded;
            for (int id{0}; id < ShaderBuiltinCount; ++id)
            {
                if (!std::strcmp(ShaderCatalog[id].file, "ArtCNN_C4F16.glsl"))
                {
                    loaded.userShaders.shaders[id].enabled = 1;
                }
            }
            loaded.smoothMotion = TRUE;
            BenchmarkResult heavy;
            {
                QualityBenchmark benchmark;
                heavy = benchmark.Run(loaded, generous);
            }
            std::printf("All upgrades: %.2f ms plain, %.2f ms with ArtCNN and Smooth Motion\n",
                        light.milliseconds,
                        heavy.milliseconds);
            std::printf("Measured shaders: %d\n", heavy.hooks);
            Require(heavy.hooks == 1, "the profile's enabled shaders are measured");
            Require(light.ok && heavy.ok && (heavy.milliseconds > light.milliseconds * 1.2),
                    "shaders and Smooth Motion raise the measured cost");
        }

        // HDR output (passthrough) renders into a 10-bit target.
        PlaceboSettings hdr;
        hdr.hdrMode = 1;
        {
            QualityBenchmark benchmark;
            result = benchmark.Run(hdr, display);
        }
        Require(result.ok, "measurement with HDR output");

        std::atomic<bool> cancel{true};
        {
            QualityBenchmark benchmark;
            result = benchmark.Run(PlaceboSettings{}, display, nullptr, &cancel);
        }
        Require(!result.ok, "a cancelled measurement reports no result");
        std::puts("PASS quality measurement: display mode, budget kept, none/all upgrades at the limits, cancel");
        return 0;
    }
    catch (std::exception& e)
    {
        std::printf("FAIL %s\n", e.what());
        return 1;
    }
}
