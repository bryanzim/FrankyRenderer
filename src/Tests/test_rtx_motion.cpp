// RTX Video Super Resolution with Smooth Motion on prepared HDR pictures
// (planar 10-bit HDR10, which goes to the driver as P010 from a texture pool):
// every blend may show only the two pictures it mixes, never an older one.
// Picture i carries a bright, strongly coloured marker at its own place. The
// output of every refresh is copied without waiting for the GPU and read only
// at the end, so reading back does not serialise the GPU work between
// pictures (that would hide a picture being overwritten while in use).
// Run through Tests/run_tests.py --rtx-motion (it uses test settings).

#include "Renderer/Backend.h"

#ifdef _WIN32
#include <Windows.h>
#include <wrl/client.h>

// Hybrid laptops default D3D11 to the integrated GPU. RTX Video needs the
// discrete NVIDIA adapter when the machine has one.
extern "C"
{
    __declspec(dllexport) DWORD NvOptimusEnablement{1U};
    __declspec(dllexport) int AmdPowerXpressRequestHighPerformance{1};
}
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace
{
constexpr int W{640}, H{360}, Markers{12}, Size{40}, Pictures{60};
constexpr std::array<float, 4U> Positions{.2f, .4f, .6f, .8f};

void Check(const bool ok, const char* const text)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", text);
        std::exit(1);
    }
}

[[nodiscard]] int MarkerX(const int m)
{
    return 40 + (m % 4) * 150;
}

[[nodiscard]] int MarkerY(const int m)
{
    return 40 + (m / 4) * 110;
}

[[nodiscard]] bool InMarker(const int m, const int x, const int y)
{
    return (x >= MarkerX(m)) && (x < MarkerX(m) + Size) && (y >= MarkerY(m)) && (y < MarkerY(m) + Size);
}

// YUV420P10 HDR10 (BT.2020 limited): dark grey background, the picture's
// marker bright and strongly coloured (its chroma differs from the background).
[[nodiscard]] std::vector<std::uint8_t> Picture(const int picture)
{
    const int m{picture % Markers};
    std::vector<std::uint16_t> data(static_cast<std::size_t>(W) * H * 3U / 2U, static_cast<std::uint16_t>(512U));
    for (int y{0}; y < H; ++y)
    {
        for (int x{0}; x < W; ++x)
        {
            data[static_cast<std::size_t>(y) * W + x] = InMarker(m, x, y) ? 64U + 600U : 64U + 120U;
        }
    }
    std::uint16_t* const u{data.data() + static_cast<std::size_t>(W) * H};
    std::uint16_t* const v{u + static_cast<std::size_t>(W / 2U) * (H / 2U)};
    for (int y{0}; y < H / 2U; ++y)
    {
        for (int x{0}; x < W / 2U; ++x)
        {
            if (InMarker(m, x * 2, y * 2))
            {
                u[static_cast<std::size_t>(y) * (W / 2U) + x] = m % 2U ? 812U : 262U;
                v[static_cast<std::size_t>(y) * (W / 2U) + x] = m % 2U ? 262U : 812U;
            }
        }
    }
    std::vector<std::uint8_t> bytes(data.size() * 2U);
    std::memcpy(bytes.data(), data.data(), bytes.size());
    return bytes;
}

struct Shot
{
    ComPtr<ID3D11Texture2D> staging;
    int previous, next;
    float position;
    bool plain; // drawn plainly while its shaders compiled: one picture, no blend
};
} // namespace

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FrankyRtxMotionTest";
    ::RegisterClassW(&wc);
    const HWND window{::CreateWindowExW(0U,
                                        wc.lpszClassName,
                                        L"RTX motion",
                                        WS_POPUP,
                                        0U,
                                        0U,
                                        W * 2U,
                                        H * 2U,
                                        nullptr,
                                        nullptr,
                                        wc.hInstance,
                                        nullptr)};
    Check(window != nullptr, "hidden test window");
    PlaceboBackend b;
    RenderSettings s;
    s.outputFormat = 2;
    s.ditherMethod = 3;
    s.peakDetect = false;
    s.smoothMotion = true;
    s.rtxSuperResolution = true;
    Check(SUCCEEDED(b.SetSettings(s)), "settings");
    Check(SUCCEEDED(b.SetWindow(window)), "window");
    std::vector<Shot> shots;
    ComPtr<ID3D11DeviceContext> context;
    Shot pending{};
    b.SetPresentProbeForTest(
        [&](ID3D11Texture2D* const texture)
        {
            ComPtr<ID3D11Device> device;
            texture->GetDevice(&device);
            device->GetImmediateContext(&context);
            D3D11_TEXTURE2D_DESC d;
            texture->GetDesc(&d);
            d.Usage = D3D11_USAGE_STAGING;
            d.BindFlags = 0;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            d.MiscFlags = 0;
            Check(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &pending.staging)), "capture texture");
            context->CopyResource(pending.staging.Get(), texture); // no Map here: no wait
            pending.plain = b.DrawnPlainly();
            shots.push_back(pending);
        });
    VideoFrame f;
    f.width = W;
    f.height = H;
    f.stride = W * 2U;
    f.format = PixelFormat::YUV420P10;
    f.matrix = PL_COLOR_SYSTEM_BT_2020_NC;
    f.levels = PL_COLOR_LEVELS_LIMITED;
    f.color = pl_color_space_hdr10;
    f.color.hdr.max_luma = 1000;

    std::vector<std::uint64_t> ids(Pictures);
    const auto first{Picture(0U)};
    Check(SUCCEEDED(b.CaptureUpload(f, first.data(), first.size(), ids[0U])), "first picture");
    for (int i{1}; i < Pictures; ++i)
    {
        const auto picture{Picture(i)};
        Check(SUCCEEDED(b.CaptureUpload(f, picture.data(), picture.size(), ids[i])), "picture");
        for (const float position : Positions)
        {
            Check(SUCCEEDED(b.SelectMix(ids[i - 1U],
                                        i >= 2U ? ids[i - 2U] : 0U,
                                        ids[i],
                                        PL_FIELD_NONE,
                                        PL_FIELD_NONE,
                                        PL_FIELD_NONE,
                                        position,
                                        1.f)),
                  "select mix");
            // A timed present during playback: Smooth Motion blends (a still
            // picture would show only the current one).
            LARGE_INTEGER now;
            ::QueryPerformanceCounter(&now);
            b.SetPresentationTiming(now.QuadPart, true);
            pending = {nullptr, i - 1, i, position, false};
            Check(SUCCEEDED(b.Present()), "present");
        }
    }
    const std::uint64_t rtx{b.RtxFrames()};
    const std::wstring stats{b.StatisticsSnapshot()};
    // Read every refresh now.
    int ghosts{0}, missing{0}, plain{0};
    std::array<float, 3U> background{};
    float strongest{0};
    for (std::size_t k{0U}; k < shots.size(); ++k)
    {
        const auto& shot{shots[k]};
        if (shot.plain)
        {
            ++plain;
            continue;
        }
        D3D11_TEXTURE2D_DESC d;
        shot.staging->GetDesc(&d);
        D3D11_MAPPED_SUBRESOURCE map{};
        Check(SUCCEEDED(context->Map(shot.staging.Get(), 0U, D3D11_MAP_READ, 0U, &map)), "capture pixels");
        const auto mean{[&](const int sx, const int sy, std::array<float, 3U>& out)
                        {
                            const int cx{sx * static_cast<int>(d.Width) / W}, cy{sy * static_cast<int>(d.Height) / H};
                            std::array<double, 3U> sum{};
                            for (int y{cy - 6}; y < cy + 6; ++y)
                            {
                                for (int x{cx - 6}; x < cx + 6; ++x)
                                {
                                    const std::uint32_t p{reinterpret_cast<const std::uint32_t*>(
                                        static_cast<const std::uint8_t*>(map.pData) +
                                        static_cast<std::size_t>(y) * map.RowPitch)[x]};
                                    for (int c{0}; c < 3; ++c)
                                    {
                                        sum[c] += ((p >> (10U * c)) & 1023U) / 1023.;
                                    }
                                }
                            }
                            for (int c{0}; c < 3; ++c)
                            {
                                out[c] = static_cast<float>(sum[c] / 144);
                            }
                        }};
        // background: a place no marker ever covers
        mean(W / 2U, H - 12U, background);
        for (int m{0}; m < Markers; ++m)
        {
            std::array<float, 3U> v{};
            mean(MarkerX(m) + Size / 2U, MarkerY(m) + Size / 2U, v);
            float deviation{0};
            for (int c{0}; c < 3; ++c)
            {
                deviation = std::max(deviation, std::abs(v[c] - background[c]));
            }
            const bool mixed{(m == shot.previous % Markers) || (m == shot.next % Markers)};
            if (mixed)
            {
                strongest = std::max(strongest, deviation);
            }
            if (!mixed && (deviation > .03f))
            {
                if (ghosts < 5)
                {
                    std::printf("  ghost: blend %d->%d at %.1f shows marker %d (deviation %.3f)\n",
                                shot.previous,
                                shot.next,
                                shot.position,
                                m,
                                deviation);
                }
                ++ghosts;
            }
            if (mixed && (deviation < .1f))
            {
                ++missing;
            }
        }
        context->Unmap(shot.staging.Get(), 0);
    }
    std::printf("%d plain while compiling; ", plain);
    std::printf(
        "%zu refreshes read after the run, RTX pictures %llu, strongest marker %.3f, old markers %d, missing %d\n",
        shots.size(),
        static_cast<unsigned long long>(rtx),
        strongest,
        ghosts,
        missing);
    b.SetWindow(nullptr);
    ::DestroyWindow(window);
    if (!rtx)
    {
        std::puts("SKIP RTX Video not active on this GPU");
        return 0;
    }
    // A refresh can occasionally be skipped (no picture handed over); nearly all must be there.
    Check(shots.size() + 3U >= static_cast<std::size_t>((Pictures - 1U) * std::size(Positions)), "refreshes captured");
    Check(plain < static_cast<int>(shots.size()) / 4, "the blends follow once the shaders are compiled");
    Check(ghosts == 0, "no older picture shows in a Smooth Motion blend");
    Check(missing == 0, "every blend shows both mixed pictures");
    std::puts("PASS RTX with Smooth Motion on prepared HDR pictures: no older pictures in any blend");
    return 0;
}
