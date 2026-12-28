#pragma once

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

namespace ImageAnalysisPlot
{
inline constexpr int SampleWidth{384}, SampleHeight{216}, Width{720}, Height{624};
using Pixel = std::array<float, 4>; // Linear RGB and luminance, all in nominal nits.

struct Sample
{
    std::vector<Pixel> pixels;
    std::uint64_t key{0U};
    float reference{203};
    bool hdr{false};
    bool mixed{false};
    float aspect{16.f / 9};
};

struct Image
{
    std::vector<std::uint8_t> rgba;
};

[[nodiscard]] inline double Axis(const double nits, const double maximum)
{
    return std::clamp(std::log1p(std::max(0., nits)) / std::log1p(maximum), 0., 1.);
}

[[nodiscard]] inline std::array<std::uint8_t, 3U> FalseColor(const float nits)
{
    if (!std::isfinite(nits) || (nits < 0) || (nits > 10000))
    {
        return {255, 0, 255};
    }

    struct Stop
    {
        const float nits;
        std::array<std::uint8_t, 3U> color;
    };

    static constexpr std::array<Stop, 10U> stops{{{0, {25, 35, 90}},
                                                  {1, {35, 105, 210}},
                                                  {10, {30, 180, 175}},
                                                  {100, {65, 195, 75}},
                                                  {203, {170, 210, 65}},
                                                  {400, {235, 205, 55}},
                                                  {1000, {245, 155, 45}},
                                                  {2000, {245, 100, 45}},
                                                  {4000, {235, 65, 65}},
                                                  {10000, {255, 235, 235}}}};
    for (std::size_t i{1U}; i < std::size(stops); ++i)
    {
        if (nits > stops[i].nits)
        {
            continue;
        }
        const auto& a{stops[i - 1U]};
        const auto& b{stops[i]};
        const float t{(nits - a.nits) / (b.nits - a.nits)};
        std::array<std::uint8_t, 3U> color;
        for (int c{0}; c < 3; ++c)
        {
            color[c] = static_cast<std::uint8_t>(
                std::lround(a.color[c] + t * (static_cast<int>(b.color[c]) - static_cast<int>(a.color[c]))));
        }
        return color;
    }
    return stops[std::size(stops) - 1U].color;
}

struct Distribution
{
    std::array<std::uint32_t, 256U> histogram{};
    std::vector<std::uint16_t> waveform, parade;
    double peak{0};
    std::size_t invalid{0U};
};

[[nodiscard]] inline Distribution Measure(const Sample& s, const double maximum, const int w, const int h)
{
    Distribution d;
    d.waveform.resize(static_cast<std::size_t>(w) * h);
    d.parade.resize(static_cast<std::size_t>(w) * h);
    for (std::size_t i{0U}; i < s.pixels.size(); ++i)
    {
        const auto& p{s.pixels[i]};
        if (!std::isfinite(p[3U]) || (p[3U] < 0.f))
        {
            ++d.invalid;
            continue;
        }
        d.peak = std::max(d.peak, static_cast<double>(p[3U]));
        const double y{Axis(p[3U], maximum)};
        ++d.histogram[std::min(255, static_cast<int>(y * 256U))];
        const int row{h - 1 - static_cast<int>(y * (h - 1))};
        const int x{static_cast<int>(i % SampleWidth) * w / SampleWidth};
        auto& density{d.waveform[static_cast<std::size_t>(row) * w + x]};
        if (density < UINT16_MAX)
        {
            ++density;
        }
        for (int c{0}; c < 3; ++c)
        {
            if (!std::isfinite(p[c]))
            {
                continue;
            }
            const int column{std::min(w - 1, (c * w + x) / 3)};
            const int r{h - 1 - static_cast<int>(Axis(p[c], maximum) * (h - 1))};
            auto& channel{d.parade[static_cast<std::size_t>(r) * w + column]};
            if (channel < UINT16_MAX)
            {
                ++channel;
            }
        }
    }
    return d;
}

// CPU plotting only; the renderer feeds bounded float samples from nonblocking
// GPU readback. Density, not connected point curves, preserves image structure.
[[nodiscard]] inline Image Draw(const Sample& before, const Sample& after)
{
    Image result;
    result.rgba.resize(Width * Height * 4U);
    const HDC dc{::CreateCompatibleDC(nullptr)};
    if (!dc)
    {
        return {};
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = Width;
    info.bmiHeader.biHeight = -Height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* data{nullptr};
    const HBITMAP bitmap{::CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0)};
    if (!bitmap)
    {
        ::DeleteDC(dc);
        return {};
    }
    const auto oldBitmap{::SelectObject(dc, bitmap)};
    const auto bytes{static_cast<std::uint8_t*>(data)};
    for (int i{0}; i < Width * Height; ++i)
    {
        bytes[i * 4U] = 22U;
        bytes[i * 4U + 1U] = 20U;
        bytes[i * 4U + 2U] = 18U;
        bytes[i * 4U + 3U] = 255U;
    }
    const auto font{::CreateFontW(-16,
                                  0,
                                  0,
                                  0,
                                  FW_NORMAL,
                                  FALSE,
                                  FALSE,
                                  FALSE,
                                  DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS,
                                  ANTIALIASED_QUALITY,
                                  DEFAULT_PITCH,
                                  L"Segoe UI")};
    const auto oldFont{::SelectObject(dc, font)};
    ::SetBkMode(dc, TRANSPARENT);
    const auto text{[&](const int x, const int y, const std::wstring& s, const COLORREF color = RGB(225U, 230U, 235U))
                    {
                        ::SetTextColor(dc, color);
                        ::TextOutW(dc, x, y, s.c_str(), static_cast<int>(s.size()));
                    }};
    const auto dot{[&](const int x, const int y, const std::array<std::uint8_t, 3U> rgb)
                   {
                       if ((x < 0) || (y < 0) || (x >= Width) || (y >= Height))
                       {
                           return;
                       }
                       const auto p{bytes + (static_cast<std::size_t>(y) * Width + x) * 4U};
                       p[0U] = rgb[2U];
                       p[1U] = rgb[1U];
                       p[2U] = rgb[0U];
                   }};
    const bool hdr{before.hdr || after.hdr};
    const double maximum{hdr ? 10000 : std::max({203.f, before.reference, after.reference})};
    constexpr int W{286}, H{190};
    const auto pre{Measure(before, maximum, W, H)}, post{Measure(after, maximum, W, H)};
    text(14, 8, L"IMAGE ANALYSIS  |  sampled image, not a display measurement");
    text(14, 31, L"Before color mapping", RGB(90, 210, 235));
    text(220, 31, L"After color mapping", RGB(245, 205, 90));
    text(14, 56, L"Waveform - image left to right");
    text(375, 56, L"Histogram - brightness distribution");
    text(14, 305, L"RGB parade - R / G / B, linear nits");
    text(375, 305, L"False color - before / after");
    ::GdiFlush();
    for (int panel{0}; panel < 3; ++panel)
    {
        const int left{panel == 1 ? 411 : 50}, top{panel == 2 ? 331 : 83};
        for (const double level : {0., 1., 2., 5., 10., 20., 50., 100., 203., 400., 1000., 2000., 4000., 10000.})
        {
            if (level > maximum)
            {
                continue;
            }
            if (panel == 1)
            {
                const int x{left + static_cast<int>(Axis(level, maximum) * (W - 1U))};
                for (int y{0}; y < H; y += 3)
                {
                    dot(x, top + y, {62, 64, 68});
                }
            }
            else
            {
                const int y{top + H - 1 - static_cast<int>(Axis(level, maximum) * (H - 1))};
                for (int x{0}; x < W; x += 3)
                {
                    dot(left + x, y, {62, 64, 68});
                }
            }
        }
        if (panel == 1)
        {
            continue;
        }
        const auto& a{panel == 0U ? pre.waveform : pre.parade};
        const auto& b{panel == 0U ? post.waveform : post.parade};
        for (int y{0}; y < H; ++y)
        {
            for (int x{0}; x < W; ++x)
            {
                const auto i{static_cast<std::size_t>(y) * W + x};
                const double p{std::min(1., std::log1p(a[i]) / 3.)};
                const double q{std::min(1., std::log1p(b[i]) / 3.)};
                if (!a[i] && !b[i])
                {
                    continue;
                }
                if (panel == 0)
                {
                    dot(left + x,
                        top + y,
                        {static_cast<std::uint8_t>(std::min(255., 90U * p + 245U * q)),
                         static_cast<std::uint8_t>(std::min(255., 210U * p + 205U * q)),
                         static_cast<std::uint8_t>(std::min(255., 235U * p + 90U * q))});
                }
                else
                {
                    std::array<std::uint8_t, 3U> rgb{static_cast<std::uint8_t>(100U * p),
                                                     static_cast<std::uint8_t>(100U * p),
                                                     static_cast<std::uint8_t>(100U * p)};
                    rgb[std::min(2U, x * 3U / W)] = static_cast<std::uint8_t>(std::min(255., 100U * p + 255U * q));
                    dot(left + x, top + y, rgb);
                }
            }
        }
    }
    const auto largest{std::max(*std::max_element(pre.histogram.begin(), pre.histogram.end()),
                                *std::max_element(post.histogram.begin(), post.histogram.end()))};
    for (int x{0}; x < W; ++x)
    {
        const int bin{std::min(255, x * 256 / W)};
        const int p{largest ? static_cast<int>(static_cast<double>(pre.histogram[bin]) / largest * (H - 1)) : 0};
        const int q{largest ? static_cast<int>(static_cast<double>(post.histogram[bin]) / largest * (H - 1)) : 0};
        for (int y{0}; y < std::max(p, q); ++y)
        {
            dot(411U + x,
                83U + H - 1U - y,
                (y < p) && (y < q) ? std::array<std::uint8_t, 3U>{230, 230, 190}
                : (y < p)          ? std::array<std::uint8_t, 3U>{90, 210, 235}
                                   : std::array<std::uint8_t, 3U>{245, 205, 90});
        }
    }
    for (int side{0}; side < 2; ++side)
    {
        const auto& s{side ? after : before};
        if (s.pixels.size() != SampleWidth * SampleHeight)
        {
            continue;
        }
        const float aspect{std::isfinite(s.aspect) && (s.aspect > 0) ? s.aspect : 16.f / 9};
        const int imageW{std::min(W / 2, std::max(1, static_cast<int>(H * aspect)))};
        const int imageH{std::min(H, std::max(1, static_cast<int>(imageW / aspect)))};
        for (int y{0}; y < imageH; ++y)
        {
            for (int x{0}; x < imageW; ++x)
            {
                const int sx{x * SampleWidth / imageW}, sy{y * SampleHeight / imageH};
                dot(411U + side * (W / 2U) + (W / 2U - imageW) / 2U + x,
                    331U + (H - imageH) / 2U + y,
                    FalseColor(s.pixels[sy * SampleWidth + sx][3U]));
            }
        }
    }
    for (int x{0}; x < W; ++x)
    {
        const float nits{static_cast<float>(std::expm1(static_cast<double>(x) / (W - 1U) * std::log1p(maximum)))};
        for (int y{0}; y < 7; ++y)
        {
            dot(411U + x, 526U + y, FalseColor(nits));
        }
    }
    // Axis labels use their actual text extents. Prioritize black, diffuse
    // white and the end point, then fill free space with intermediate values.
    const auto axisFont{::CreateFontW(-12,
                                      0,
                                      0,
                                      0,
                                      FW_NORMAL,
                                      FALSE,
                                      FALSE,
                                      FALSE,
                                      DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS,
                                      CLIP_DEFAULT_PRECIS,
                                      ANTIALIASED_QUALITY,
                                      DEFAULT_PITCH,
                                      L"Segoe UI")};
    ::SelectObject(dc, axisFont);
    std::vector<std::pair<int, int>> vertical, horizontal;
    const auto fits{[](const auto& intervals, const int start, const int end, const int gap = 3)
                    {
                        for (const auto& range : intervals)
                        {
                            if ((start < range.second + gap) && (end + gap > range.first))
                            {
                                return false;
                            }
                        }
                        return true;
                    }};
    for (const double level :
         {0., 203., maximum, 100., 1000., 4000., 10., 50., 400., 2000., 20., 5., 1., 2., 25., 75., 125., 150., 175.})
    {
        if (level > maximum)
        {
            continue;
        }
        std::array<wchar_t, 24U> label{};
        ::swprintf_s(label.data(), label.size(), L"%.0f", level);
        SIZE size{};
        ::GetTextExtentPoint32W(dc, label.data(), static_cast<int>(std::wcslen(label.data())), &size);
        const int y{
            std::clamp(H - 1 - static_cast<int>(Axis(level, maximum) * (H - 1)), 0, H - static_cast<int>(size.cy))};
        if (fits(vertical, y, y + static_cast<int>(size.cy), 1))
        {
            vertical.emplace_back(y, y + static_cast<int>(size.cy));
            text(4, 83 + y, label.data());
            text(4, 331 + y, label.data());
        }
        const int x{std::clamp(411 + static_cast<int>(Axis(level, maximum) * (W - 1)) - static_cast<int>(size.cx) / 2,
                               411,
                               Width - static_cast<int>(size.cx) - 8)};
        if (fits(horizontal, x, x + static_cast<int>(size.cx)))
        {
            horizontal.emplace_back(x, x + static_cast<int>(size.cx));
            text(x, 276, label.data());
            text(x, 536, label.data());
        }
    }
    ::SelectObject(dc, font);
    ::DeleteObject(axisFont);
    text(50, 276, L"Luminance (nits, logarithmic scale)");
    text(50, 526, L"Before: gray   After: channel colors");
    std::array<wchar_t, 160U> summary{};
    ::swprintf_s(summary.data(),
                 summary.size(),
                 L"Sampled peak: before %.1f nits / after %.1f nits | Gray ramp below",
                 pre.peak,
                 post.peak);
    text(14, 568, summary.data());
    if (before.pixels.empty() || after.pixels.empty())
    {
        text(14, 589, L"Waiting for both image stages - missing data is not black.");
    }
    else if (after.mixed)
    {
        text(14, 589, L"Temporal mixing: before is one input frame, after is the mixed output.");
    }
    else
    {
        text(14, 589, L"384 x 216 samples | excludes overlays and gray ramp | no automatic pass/fail");
    }
    ::GdiFlush();
    for (std::size_t i{0U}; i < result.rgba.size(); i += 4U)
    {
        result.rgba[i] = bytes[i + 2U];
        result.rgba[i + 1U] = bytes[i + 1U];
        result.rgba[i + 2U] = bytes[i];
        result.rgba[i + 3U] = 245U;
    }
    ::SelectObject(dc, oldFont);
    ::DeleteObject(font);
    ::SelectObject(dc, oldBitmap);
    ::DeleteObject(bitmap);
    ::DeleteDC(dc);
    return result;
}
} // namespace ImageAnalysisPlot
