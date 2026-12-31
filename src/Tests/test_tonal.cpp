#include "Settings/Settings.h"

#ifdef _WIN32
// Hybrid laptops default D3D11 to the integrated GPU. The 4K playback pass
// belongs on the discrete GPU when the machine has one.
extern "C"
{
    __declspec(dllexport) DWORD NvOptimusEnablement{1U};
    __declspec(dllexport) int AmdPowerXpressRequestHighPerformance{1};
}
#endif

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

static void Check(const bool ok, const char* const what)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", what);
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
    setvbuf(stdout, nullptr, _IONBF, 0);
    for (const auto module : {L"ucrtbase.dll", L"msvcrt.dll"})
    {
        if (const auto h{::GetModuleHandleW(module)})
        {
            if (const auto mode{reinterpret_cast<int(__cdecl*)(int)>(::GetProcAddress(h, "_set_error_mode"))})
            {
                mode(1);
            }
        }
    }
    Check(::GetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", nullptr, 0) > 0, "private registry");
    PlaceboSettings saved;
    Check(!ActiveTonal(saved.tonal), "neutral defaults");
    for (int zone{0}; zone < 3; ++zone)
    {
        saved.tonal.exposure[zone] = static_cast<float>(zone) - 1;
        saved.tonal.contrast[zone] = .1f;
        saved.tonal.saturation[zone] = -.2f;
    }
    Check(SUCCEEDED(SaveSettings(saved)), "save");
    auto read{LoadSettings()};
    Check(!std::memcmp(&saved.tonal, &read.tonal, sizeof(saved.tonal)), "all nine controls persist");
    PlaceboBackend backend;
    RenderSettings s;
    s.autoHdr = false;
    s.colorAdjustment = false;
    s.ditherMethod = 3;
    s.peakDetect = false;
    VideoFrame f;
    f.width = f.height = 64;
    f.stride = 128;
    f.format = PixelFormat::P010;
    f.matrix = PL_COLOR_SYSTEM_BT_2020_NC;
    f.color = pl_color_space_hdr10;
    f.color.hdr.max_luma = 4000;
    std::vector<std::uint16_t> input(64U * 64U * 3U / 2U, 512U << 6U);
    for (int y{0}; y < 64; ++y)
    {
        for (int x{0}; x < 64; ++x)
        {
            input[y * 64U + x] = static_cast<std::uint16_t>((64U + x * 876U / 63U) << 6U);
        }
    }
    const auto upload{
        [&]()
        {
            Check(SUCCEEDED(backend.Upload(f, reinterpret_cast<const std::uint8_t*>(input.data()), input.size() * 2U)),
                  "upload");
        }};
    Check(SUCCEEDED(backend.SetSettings(s)), "settings");
    upload();
    const auto draw{[&](const bool hdr)
                    {
                        Check(SUCCEEDED(backend.SetSettings(s)), "live settings");
                        std::vector<std::uint8_t> out;
                        Check(SUCCEEDED(backend.RenderOffscreen(64U, 64U, out, hdr)), "GPU render");
                        return out;
                    }};
    for (const bool hdr : {false, true})
    {
        s.tonal = {};
        auto base{draw(hdr)};
        for (int zone{0}; zone < 3; ++zone)
        {
            for (int kind{0}; kind < 3; ++kind)
            {
                s.tonal = {};
                if (kind == 0)
                {
                    s.tonal.exposure[zone] = -.8f;
                }
                else if (kind == 1)
                {
                    s.tonal.contrast[zone] = .5f;
                }
                else
                {
                    s.tonal.saturation[zone] = -.5f;
                }
                // Neutral chroma needs a colored input to verify saturation.
                if (kind == 2)
                {
                    for (std::size_t i{4096U}; i < input.size(); i += 2U)
                    {
                        input[i] = 440U << 6U;
                        input[i + 1U] = 570U << 6U;
                    }
                    upload();
                    s.tonal = {};
                    base = draw(hdr);
                    s.tonal.saturation[zone] = -.5f;
                }
                const auto graded{draw(hdr)};
                const auto delta{Delta(base, graded)};
                std::printf("target %s zone %d control %d delta %lld\n", hdr ? "HDR" : "SDR", zone, kind, delta);
                Check(delta > 100, "each control reaches GPU");
                s.tonal = {};
                Check(Delta(base, draw(hdr)) == 0, "zero exactly restores output");
                for (std::size_t i{4096U}; i < input.size(); ++i)
                {
                    input[i] = 512U << 6U;
                }
                upload();
                base = draw(hdr);
            }
        }
        s.tonal.exposure[2] = -1;
        const auto lowered{draw(hdr)};
        int darkDelta{0};
        for (int x{0}; x < 20; ++x)
        {
            darkDelta = std::max(darkDelta, std::abs(static_cast<int>(lowered[x * 4]) - static_cast<int>(base[x * 4])));
        }
        std::printf("dark pixel rounding delta %d / 255\n", darkDelta);
        Check(darkDelta <= 1, "highlights spare dark pixels within float intermediate rounding");
        Check(lowered[55 * 4] < base[55 * 4], "highlights lower bright pixels");
        s.tonal = {};
    }
    std::puts("HLG source tests");
    f.color = pl_color_space_hdr10;
    f.color.transfer = PL_COLOR_TRC_HLG;
    upload();
    for (const bool hdr : {false, true})
    {
        s.tonal = {};
        const auto base{draw(hdr)};
        s.tonal.exposure[2] = -1;
        Check(Delta(base, draw(hdr)) > 100, "HLG grading");
        s.tonal = {};
        Check(Delta(base, draw(hdr)) == 0, "HLG neutral identity");
    }
    // Coexist with a source-stage chroma shader and output-stage sharpening.
    std::puts("Shader combination test");
    f.color = pl_color_space_hdr10;
    upload();
    s.tonal = {};
    s.userShaders.shaders[0].enabled = 1;
    s.userShaders.shaders[4].enabled = 1;
    const auto chain{draw(true)};
    std::puts("Combined shaders baseline passed");
    s.tonal.exposure[2] = -1;
    Check(Delta(chain, draw(true)) > 100, "grading with shader chain");
    s.tonal = {};
    Check(Delta(chain, draw(true)) == 0, "shader chain neutral identity");
    s.userShaders = {};
    // SDR bypass and neutral default incur no extra grading or conversion.
    f.color = pl_color_space_bt709;
    f.matrix = PL_COLOR_SYSTEM_BT_709;
    upload();
    s.tonal = {};
    const auto sdr{draw(false)};
    s.tonal.exposure[0] = 2;
    s.tonal.exposure[2] = -2;
    Check(Delta(sdr, draw(false)) == 0, "SDR unchanged");
    auto bad{s};
    bad.tonal.exposure[1] = std::numeric_limits<float>::quiet_NaN();
    Check(FAILED(backend.SetSettings(bad)), "reject NaN");
    bad = s;
    bad.tonal.saturation[0] = 2;
    Check(FAILED(backend.SetSettings(bad)), "reject out of range");
    std::printf("PASS HDR tonal grading: 9 controls, SDR/HDR targets, neutral identity, isolated highlights, SDR "
                "bypass, persistence, validation\n");

    // Issue #85: 4K HDR shown smaller with SSimDownscaler, tone controls
    // switched on and changed during playback. The grading pass is still
    // compiling in the background when it first runs; SSimDownscaler then
    // needs its output as a texture, and libplacebo's fallback left both a
    // texture and a shader (assertion !img->sh, the player closed).
    {
        int ssim{0};
        while ((ssim < ShaderCount) && std::strcmp(ShaderCatalog[ssim].file, "SSimDownscaler_RT.glsl"))
        {
            ++ssim;
        }
        Check(ssim < ShaderCount, "SSimDownscaler listed");
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = L"FrankyTonalPlaybackTest";
        ::RegisterClassW(&wc);
        const HWND window{::CreateWindowExW(0,
                                            wc.lpszClassName,
                                            L"Tonal playback",
                                            WS_POPUP,
                                            0,
                                            0,
                                            1920,
                                            1080,
                                            nullptr,
                                            nullptr,
                                            wc.hInstance,
                                            nullptr)};
        Check(window != nullptr, "hidden test window");
        PlaceboBackend player;
        RenderSettings p;
        p.userShaders.shaders[ssim].enabled = 1;
        Check(SUCCEEDED(player.SetSettings(p)), "playback settings");
        Check(SUCCEEDED(player.SetWindow(window)), "window");
        Check(player.EnsureDevice() != nullptr, "device");
        player.SetGeometry(RECT{0, 0, 3840, 2160}, RECT{0, 0, 1920, 1080});
        VideoFrame big;
        big.width = 3840;
        big.height = 2160;
        big.stride = 3840 * 2;
        big.format = PixelFormat::P010;
        big.matrix = PL_COLOR_SYSTEM_BT_2020_NC;
        big.color = pl_color_space_hdr10;
        big.color.hdr.max_luma = 1000;
        std::vector<std::uint16_t> picture(static_cast<std::size_t>(3840U) * 2160U * 3U / 2U, 512U << 6U);
        for (std::size_t i{0U}; i < static_cast<std::size_t>(3840U) * 2160U; ++i)
        {
            picture[i] = static_cast<std::uint16_t>((64U + i * 13U % 876U) << 6U);
        }
        for (int i{0}; i < 300; ++i)
        {
            if ((i > 30) && (i % 5 == 0))
            {
                p.tonal.exposure[0U] = static_cast<float>((i / 5U) % 20U) * .01f + .01f;
                p.tonal.contrast[1U] = i % 40U < 20U ? .1f : 0.f;
                Check(SUCCEEDED(player.SetSettings(p)), "live tone controls");
            }
            Check(SUCCEEDED(
                      player.Upload(big, reinterpret_cast<const std::uint8_t*>(picture.data()), picture.size() * 2U)),
                  "upload 4K HDR");
            player.Present();
            ::Sleep(10);
        }
        player.SetWindow(nullptr);
        ::DestroyWindow(window);
    }
    std::puts("PASS tone controls changed during playback with SSimDownscaler (issue #85)");
}
