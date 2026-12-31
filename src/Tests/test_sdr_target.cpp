#include "Renderer/Backend.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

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
            d += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i]));
        }
    }
    return d;
}

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    PlaceboBackend backend;
    RenderSettings s;
    s.autoHdr = false;
    s.ditherMethod = 3;
    s.peakDetect = false;
    s.colorAdjustment = false;
    VideoFrame f;
    f.width = f.height = 64;
    f.stride = 128;
    f.format = PixelFormat::P010;
    f.matrix = PL_COLOR_SYSTEM_BT_709;
    f.color = pl_color_space_bt709;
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
            Check(SUCCEEDED(backend.Upload(f, reinterpret_cast<std::uint8_t*>(input.data()), input.size() * 2U)),
                  "source upload");
        }};
    const auto draw{[&](const float nits)
                    {
                        s.sdrNits = nits;
                        Check(SUCCEEDED(backend.SetSettings(s)), "set target nits");
                        std::vector<std::uint8_t> out;
                        Check(SUCCEEDED(backend.RenderOffscreen(64U, 64U, out)), "SDR GPU output");
                        return out;
                    }};
    for (const float metadata : {0.f, 100.f, 203.f})
    {
        f.color.hdr.max_luma = metadata;
        upload();
        const auto base{draw(203)};
        for (const float n : {40.f, 100.f, 120.f, 199.f, 200.f, 202.f, 203.f, 204.f, 210.f, 300.f, 1000.f})
        {
            const auto delta{Delta(base, draw(n))};
            std::printf("SDR source peak %.0f target %.0f pixel delta %lld\n", metadata, n, delta);
            Check(delta == 0, "SDR output stays unchanged across 203 nits");
        }
    }
    f.color = pl_color_space_hdr10;
    f.color.hdr.max_luma = 4000;
    f.matrix = PL_COLOR_SYSTEM_BT_2020_NC;
    upload();
    Check(Delta(draw(120), draw(300)) > 100, "HDR to SDR still uses target nits");
    auto previous{draw(190)};
    for (const float n : {199.f, 200.f, 202.f, 203.f, 204.f, 210.f, 220.f, 250.f, 300.f, 400.f, 1000.f})
    {
        const auto pixels{draw(n)};
        long long sum{0};
        for (std::size_t i{0U}; i < pixels.size(); i += 4U)
        {
            sum += pixels[i];
        }
        std::printf("HDR to SDR target %.0f average code %.4f adjacent delta %lld\n",
                    n,
                    static_cast<double>(sum) / 4096,
                    Delta(previous, pixels));
        previous = pixels;
    }

    std::puts("PASS SDR target: unchanged SDR at 40..1000 nits, including 203 boundary and source metadata variants; "
              "HDR to SDR target remains active");
}
