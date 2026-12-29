// .cube LUT files: a 2-point cube loads, bad size, truncation and NaN fail.

#include "Renderer/ColorManagement.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

static void WriteText(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

[[nodiscard]] static std::string Cube(const int size, const char* const last = "1 1 1")
{
    std::string text{"LUT_3D_SIZE " + std::to_string(size) + "\n"};
    const int cells{size * size * size};
    for (int i{0}; i < cells; ++i)
    {
        text += (i + 1 == cells) ? last : "0 0 0";
        text += "\n";
    }
    return text;
}

int wmain()
{
    const auto folder{std::filesystem::temp_directory_path() /
                      ("FrankyLutParse_" + std::to_string(::GetCurrentProcessId()))};
    std::filesystem::create_directories(folder);
    RenderSettings settings;
    settings.lutEnabled = true;

    const auto good{folder / L"good.cube"};
    WriteText(good, Cube(2));
    settings.lutPath = good.wstring();
    std::shared_ptr<ColorAssets> assets;
    Require(SUCCEEDED(PrepareColorAssets(settings, assets)) && assets && assets->lut && (assets->lut->size[0] == 2),
            "2-point cube loads");

    const auto tiny{folder / L"tiny.cube"};
    WriteText(tiny, Cube(1));
    settings.lutPath = tiny.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "size 1 is rejected");

    const auto huge{folder / L"huge.cube"};
    WriteText(huge, "LUT_3D_SIZE 66\n");
    settings.lutPath = huge.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "size 66 is rejected");

    const auto truncated{folder / L"truncated.cube"};
    WriteText(truncated, "LUT_3D_SIZE 2\n0 0 0\n");
    settings.lutPath = truncated.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "truncated cube is rejected");

    const auto nan{folder / L"nan.cube"};
    WriteText(nan, Cube(2, "nan 0 0"));
    settings.lutPath = nan.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "non-finite value is rejected");

    std::filesystem::remove_all(folder);
    std::puts("PASS cube LUT: 2-point load, size 1 and 66, truncated file, non-finite value");
    return 0;
}
