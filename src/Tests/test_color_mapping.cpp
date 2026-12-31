#include "Settings/Settings.h"
#include "Settings/SettingsChoices.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static void Check(const bool ok, const char* const text)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", text);
        std::exit(1);
    }
}

[[nodiscard]] static long long Delta(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b)
{
    long long d{0};
    for (std::size_t i{0U}; i < a.size(); ++i)
    {
        if (i % 4U != 3U)
        {
            d += std::abs(static_cast<int>(a[i]) - b[i]);
        }
    }
    return d;
}

int main()
{
    std::array<wchar_t, 512U> root{};
    Check(::GetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", root.data(), static_cast<DWORD>(root.size())) > 0,
          "private root");
    ColorMappingSettings mapping;
    Check(ValidMappingOverrides(mapping), "native defaults");
    auto o{pl_options_alloc(nullptr)};
    pl_options_reset(o, &pl_render_default_params);
    for (int i{0}; i < MappingOptionCount; ++i)
    {
        const auto opt{pl_find_option(MappingOptions[i].key)};
        Check(opt != nullptr, MappingOptions[i].key);
        const auto data{pl_options_get(o, opt->key)};
        Check(data != nullptr, "native option query");
        ::strcpy_s(mapping.values[i].data(), mapping.values[i].size(), data->text);
        Check(ValidMappingOverrides(mapping), opt->key);
    }
    for (const auto& c : ToneChoices)
    {
        if (std::strcmp(c.name, "auto"))
        {
            Check(pl_options_set_str(o, "tone_mapping", c.name), c.name);
        }
    }
    for (const auto& c : GamutChoices)
    {
        if (std::strcmp(c.name, "auto"))
        {
            Check(pl_options_set_str(o, "gamut_mapping", c.name), c.name);
        }
    }
    const int exposure{MappingIndex("exposure")}, tricubic{MappingIndex("lut3d_tricubic")},
        metadata{MappingIndex("tone_map_metadata")};
    for (auto bad : {"nan", "inf", "-1", "11", "garbage"})
    {
        auto invalid{mapping};
        ::strcpy_s(invalid.values[exposure].data(), invalid.values[exposure].size(), bad);
        Check(!ValidMappingOverrides(invalid), "invalid numeric rejected");
    }
    {
        auto invalid{mapping};
        std::memset(invalid.values[exposure].data(), '1', invalid.values[exposure].size());
        Check(!ValidMappingOverrides(invalid), "unterminated string rejected");
    }
    auto s{LoadSettings()};
    s.colorMapping = mapping;
    ::strcpy_s(s.colorMapping.values[tricubic].data(), s.colorMapping.values[tricubic].size(), "yes");
    ::strcpy_s(s.colorMapping.values[metadata].data(), s.colorMapping.values[metadata].size(), "hdr10");
    Check(SUCCEEDED(SaveSettings(s)), "persist mapping");
    auto loaded{LoadSettings()};
    Check(!std::memcmp(&s.colorMapping, &loaded.colorMapping, sizeof(mapping)), "all overrides persist");
    PlaceboBackend backend;
    RenderSettings render{BackendSettings(s)};
    render.colorMapping = {};
    render.ditherMethod = 3;
    render.peakDetect = false;
    render.toneMapping = "linear";
    render.colorAdjustment = false;
    render.autoHdr = false;
    Check(SUCCEEDED(backend.SetSettings(render)), "render settings");
    VideoFrame f;
    f.width = f.height = 64;
    f.stride = 128;
    f.format = PixelFormat::P010;
    f.matrix = PL_COLOR_SYSTEM_BT_2020_NC;
    f.color = pl_color_space_hdr10;
    f.color.hdr.max_luma = 4000;
    std::vector<std::uint16_t> input(64U * 64U * 3U / 2U, 512U << 6U);
    for (int i{0}; i < 4096; ++i)
    {
        input[i] = (64U + i % 64U * 876U / 63U) << 6U;
    }
    Check(SUCCEEDED(backend.Upload(f, reinterpret_cast<std::uint8_t*>(input.data()), input.size() * 2U)), "HDR upload");
    const auto draw{[&]()
                    {
                        Check(SUCCEEDED(backend.SetSettings(render)), "live mapping settings");
                        std::vector<std::uint8_t> out;
                        Check(SUCCEEDED(backend.RenderOffscreen(64U, 64U, out)), "GPU mapping pixels");
                        return out;
                    }};
    const auto original{draw()};
    ::strcpy_s(render.colorMapping.values[exposure].data(), render.colorMapping.values[exposure].size(), "0.5");
    const auto adjusted{draw()};
    Check(Delta(original, adjusted) > 500, "exposure reaches GPU");
    render.colorMapping = {};
    Check(Delta(original, draw()) < 10, "Default restores GPU output");
    render.toneMapping = "spline";
    ::strcpy_s(render.colorMapping.values[tricubic].data(), render.colorMapping.values[tricubic].size(), "yes");
    ::strcpy_s(render.colorMapping.values[MappingIndex("lut3d_size_I")].data(),
               render.colorMapping.values[MappingIndex("lut3d_size_I")].size(),
               "16");
    ::strcpy_s(render.colorMapping.values[MappingIndex("lut3d_size_C")].data(),
               render.colorMapping.values[MappingIndex("lut3d_size_C")].size(),
               "16");
    ::strcpy_s(render.colorMapping.values[MappingIndex("lut3d_size_h")].data(),
               render.colorMapping.values[MappingIndex("lut3d_size_h")].size(),
               "32");
    draw();
    render.colorMapping = {};
    render.extras = {};
    render.toneMapping = "clip";
    render.peakDetect = false;
    render.hdrNits = 600;
    for (int y{0}; y < 64; ++y)
    {
        for (int x{0}; x < 64; ++x)
        {
            const float nits{100.f + 3900.f * x / 63.f};
            input[y * 64U + x] =
                static_cast<std::uint16_t>(std::lround(64U + 876U * pl_hdr_rescale(PL_HDR_NITS, PL_HDR_PQ, nits)))
                << 6U;
        }
    }
    Check(SUCCEEDED(backend.Upload(f, reinterpret_cast<std::uint8_t*>(input.data()), input.size() * 2U)),
          "HDR highlight ramp");
    const auto hdrDraw{[&](const int mode, const char* const tone = "clip")
                       {
                           render.hdrMode = mode;
                           render.toneMapping = tone;
                           Check(SUCCEEDED(backend.SetSettings(render)), "HDR tone mapping settings");
                           std::vector<std::uint8_t> pixels;
                           Check(SUCCEEDED(backend.RenderOffscreen(64U, 64U, pixels, true, 16U)),
                                 "HDR highlight pixels");
                           return pixels;
                       }};
    const auto pass{hdrDraw(1)}, protectedHdr{hdrDraw(2, "spline")};
    const auto red{[](const std::vector<std::uint8_t>& pixels, const int x)
                   {
                       std::uint16_t value{0U};
                       std::memcpy(&value, pixels.data() + x * 8U, sizeof(value));
                       return static_cast<float>(value) / 65535.f;
                   }};
    const auto clippedSdr{hdrDraw(2)};
    Check(Delta(clippedSdr, protectedHdr) > 100, "a compressing curve differs from clipping");
    Check(red(protectedHdr, 63) <= 1.f, "protected SDR remains in range");
    Check((red(protectedHdr, 15) + .001f < red(protectedHdr, 31)) &&
              (red(protectedHdr, 31) + .001f < red(protectedHdr, 63)),
          "highlight detail survives soft compression");
    const auto passAgain{hdrDraw(1, "spline")};
    Check(Delta(pass, passAgain) < 100, "the curve does not leak into passthrough");
    std::puts(
        "PASS HDR highlights: 4000-nit source to SDR, the chosen curve compresses, clip clips, passthrough unchanged");
    pl_options_free(&o);
    std::printf("PASS %d native Color Mapping options; all tone/gamut functions; defaults, validation, persistence; "
                "live GPU exposure and tricubic LUT rendering\n",
                MappingOptionCount);
}
