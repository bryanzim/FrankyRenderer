// Runs the black bar detection over generated scenes whose true picture area is
// known and simulated time, so a long film takes seconds.
//   test_black_bar_patterns                    all patterns, pass or fail; patterns run together
//   test_black_bar_patterns --video W H MODE   RGBA 1024x576 at 5 fps from stdin,
//                                              prints every crop change
//   test_black_bar_patterns --demo RAW SRT     a test video for the player
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef DETECTOR_HEADER
#define DETECTOR_HEADER "Renderer/BlackBarDetector.h"
#endif
#include DETECTOR_HEADER

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

constexpr int W{1024}, H{576}, SourceW{3840}, SourceH{2160}, StepMs{200};

enum class Picture
{
    Bright,   // textured and moving
    Dim,      // a few percent of white
    NightSky, // black top with a slowly moving skyline
    Vignette, // light in the middle only, ragged edges above and below
    Slot,     // straight black bands that move: looking through a gap
    Black,
    Credits,
    FadeOut, // to black and back
};

struct Scene
{
    double seconds;
    double bar; // height of each bar as a share of the picture height
    Picture picture{Picture::Bright};
    bool subtitle{false}, logo{false};
};

struct Pattern
{
    const char* name;
    std::vector<Scene> scenes;
    bool dynamic{true};            // the switch under test
    const double cropWithin{8};    // longest wait for the crop in a Bright scene with bars
    const double lossSeconds{1.2}; // longest time picture may stay cut after it grew
    const int extraChanges{0};     // crop changes beyond the real changes of format
};

// Scope (2.39:1) in 16:9 and other usual formats.
constexpr double Scope{.128}, Flat{.0195}, Univisium{.0556};

[[nodiscard]] static unsigned Noise(unsigned x)
{
    x ^= x << 13U;
    x ^= x >> 17U;
    return x ^ (x << 5U);
}

static void Draw(std::vector<std::uint8_t>& pixels, const Scene& scene, const double at, const unsigned frame)
{
    std::fill(pixels.begin(), pixels.end(), static_cast<std::uint8_t>(0U));
    const double edge{scene.bar * H};
    const int top{static_cast<int>(edge)}, bottom{H - top}, height{bottom - top};
    const double part{at / scene.seconds};
    unsigned seed{frame * 7919U + 17U};
    for (int y{0}; y < H; ++y)
    {
        for (int x{0}; x < W; ++x)
        {
            std::uint8_t* const p{&pixels[(static_cast<std::size_t>(y) * W + x) * 4U]};
            p[3U] = 255U;
            int value{0};
            if ((y >= top) && (y < bottom))
            {
                const int line{y - top};
                value = 70U + (x * 3U + line * 2U + static_cast<int>(frame) * 5U) % 130U;
                if ((scene.picture != Picture::Slot) && static_cast<int>(at / 4) % 2) // a cut every four seconds
                {
                    value /= 3;
                }
                switch (scene.picture)
                {
                case Picture::Bright:
                    break;
                case Picture::Dim:
                    value = 4 + value / 12;
                    break;
                case Picture::NightSky:
                {
                    const int skyline{static_cast<int>(height * (.08 + .08 * std::sin(part * 6U + x * .004)))};
                    if (line < skyline)
                    {
                        value = 0;
                    }
                    break;
                }
                case Picture::Vignette:
                {
                    const double dx{(x - W / 2.) / (W * .62)}, dy{(line - height / 2.) / (height * .42)};
                    value = static_cast<int>(value * std::max(0., 1.2 - dx * dx - dy * dy));
                    break;
                }
                case Picture::Slot:
                {
                    const int band{static_cast<int>(height * (.1 + .05 * std::sin(part * 12)))};
                    if ((line < band) || (line >= height - band))
                    {
                        value = 0;
                    }
                    break;
                }
                case Picture::Black:
                    value = 0;
                    break;
                case Picture::Credits:
                {
                    const int row{(line + static_cast<int>(frame) * 4) % 32}, column{x - W / 3};
                    value = (row < 18) && (column >= 0) && (column < W / 3) && (column % 8 < 4) ? 220 : 0;
                    break;
                }
                case Picture::FadeOut:
                    value = static_cast<int>(value * std::abs(1 - 2 * part));
                    break;
                }
                // A compressed edge is soft.
                if (top && value && ((line == 0) || (line == height - 1)))
                {
                    value /= 3;
                }
            }
            // Noise of a compressed bar, below the threshold.
            seed = Noise(seed + x);
            value = std::max(value, static_cast<int>(seed & 3U));
            if (scene.subtitle && (y >= H - 44) && (y < H - 22) && (x > 300) && (x < 720) && (x % 9 < 5))
            {
                value = 235;
            }
            if (scene.logo && (y >= 18) && (y < 42) && (x > 900) && (x < 980))
            {
                value = 200;
            }
            p[0U] = p[1U] = p[2U] = static_cast<std::uint8_t>(std::clamp(value, 0, 255));
        }
    }
}

[[nodiscard]] static std::vector<Pattern> Patterns()
{
    using P = Picture;
    std::vector<Pattern> list;
    Pattern games{"game: full picture and cutscenes by turns", {}};
    for (int i{0}; i < 8; ++i)
    {
        games.scenes.push_back({60, 0});
        games.scenes.push_back({25, Scope});
    }
    list.push_back(games);
    list.push_back({"cutscene after minutes of full picture", {{240, 0}, {40, Scope}, {60, 0}, {40, Scope}}});
    list.push_back({"several formats", {{60, Scope}, {60, Flat}, {60, Scope}, {60, 0}, {60, Univisium}, {60, Scope}}});
    list.push_back({"IMAX film", {{300, Scope}, {60, 0}, {300, Scope}, {20, 0}, {120, Scope}}});
    list.push_back({"bars return in a dark scene", {{60, Scope}, {60, 0}, {30, Scope, P::Dim}, {30, Scope}}});
    list.push_back({"subtitles in the bars",
                    {{60, Scope}, {10, Scope, P::Bright, true}, {60, 0}, {40, Scope, P::Bright, true}, {20, Scope}}});
    list.push_back({"no bars: night sky", {{60, 0}, {60, 0, P::NightSky}, {20, 0}, {60, 0, P::NightSky}}});
    list.push_back({"no bars: dark above and below", {{60, 0}, {60, 0, P::Vignette}, {20, 0}, {60, 0, P::Vignette}}});
    list.push_back({"no bars: view through a gap", {{60, 0}, {60, 0, P::Slot}, {20, 0}, {60, 0, P::Slot}}});
    list.push_back({"no bars: fades, black and credits",
                    {{60, 0}, {6, 0, P::FadeOut}, {10, 0, P::Black}, {30, 0}, {120, 0, P::Credits}, {10, 0}}});
    list.push_back({"dark scenes in a film with bars",
                    {{60, Scope},
                     {60, Scope, P::NightSky},
                     {60, Scope, P::Vignette},
                     {60, Scope, P::Slot},
                     {6, Scope, P::FadeOut},
                     {120, Scope, P::Credits}}});
    list.push_back({"dark scenes after a full picture",
                    {{60, Scope}, {60, 0}, {60, 0, P::NightSky}, {60, 0, P::Vignette}, {60, 0, P::Slot}, {30, Scope}}});
    list.push_back({"logo in a bar", {{60, Scope}, {30, Scope, P::Bright, false, true}, {60, Scope}}});
    return list;
}

struct Result
{
    double longestLoss{0}, longestWait{0};
    int changes{0}, formats{0};
};

[[nodiscard]] static Result Run(const Pattern& pattern, FILE* const log)
{
    BlackBarSettings settings;
    settings.enabled = TRUE;
#ifndef BASELINE
    settings.dynamic = pattern.dynamic;
#endif
    BlackBarDetector detector;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(W) * H * 4U);
    Result result;
    std::uint64_t now{1000U};
    unsigned frame{0U};
    double loss{0}, lastBar{-1};
    RECT shown{0, 0, SourceW, SourceH};
    for (auto& scene : pattern.scenes)
    {
        if (scene.bar != lastBar)
        {
            result.formats += (lastBar >= 0) || (scene.bar > 0);
        }
        lastBar = scene.bar;
        double wait{0};
        bool reached{(scene.bar == 0) || (scene.picture != Picture::Bright) || scene.logo};
        for (double at{0}; at < scene.seconds; at += StepMs / 1000., now += StepMs, ++frame)
        {
            Draw(pixels, scene, at, frame);
            detector.Observe(pixels.data(), W, H, static_cast<std::size_t>(W) * 4U, SourceW, SourceH, settings, now);
            const RECT crop{detector.ContentBounds(SourceW, SourceH)};
            const double bar{static_cast<int>(scene.bar * H) * static_cast<double>(SourceH) / H};
            if ((std::abs(crop.top - shown.top) > 10) || (std::abs(crop.bottom - shown.bottom) > 10))
            {
                ++result.changes;
                shown = crop;
                if (log)
                {
                    std::fprintf(log,
                                 "    %6.1f s  bars %ld/%ld (true %.0f)\n",
                                 now / 1000.,
                                 crop.top,
                                 SourceH - crop.bottom,
                                 bar);
                }
            }
            const bool cut{(crop.top > bar + 10) || (SourceH - crop.bottom > bar + 10)};
            loss = cut ? loss + StepMs / 1000. : 0;
            result.longestLoss = std::max(result.longestLoss, loss);
            reached |= (std::abs(crop.top - bar) <= 12) && (std::abs(SourceH - crop.bottom - bar) <= 12);
            if (!reached)
            {
                wait += StepMs / 1000.;
            }
        }
        result.longestWait = std::max(result.longestWait, wait);
    }
    return result;
}

[[nodiscard]] static int Video(const int width, const int height, const bool dynamic)
{
    _setmode(_fileno(stdin), _O_BINARY);
    BlackBarSettings settings;
    settings.enabled = TRUE;
#ifndef BASELINE
    settings.dynamic = dynamic;
#else
    static_cast<void>(dynamic);
#endif
    BlackBarDetector detector;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(W) * H * 4U);
    RECT shown{0, 0, width, height};
    int changes{0};
    std::uint64_t frame{0U};
    for (; std::fread(pixels.data(), 1U, pixels.size(), stdin) == pixels.size(); ++frame)
    {
        detector.Observe(
            pixels.data(), W, H, static_cast<std::size_t>(W) * 4U, width, height, settings, 1000U + frame * StepMs);
        const RECT crop{detector.ContentBounds(width, height)};
        if ((std::abs(crop.top - shown.top) <= height / 200) && (std::abs(crop.bottom - shown.bottom) <= height / 200))
        {
            continue;
        }
        shown = crop;
        ++changes;
        const int seconds{static_cast<int>(frame * StepMs / 1000U)};
        std::printf("  %d:%02d:%02d bars %ld/%ld\n",
                    seconds / 3600,
                    seconds / 60 % 60,
                    seconds % 60,
                    crop.top,
                    height - crop.bottom);
    }
    std::printf("%d changes in %.0f s\n", changes, frame * StepMs / 1000.);
    return 0;
}

// A video for the player: RGBA 1024x576 at 24 fps and captions saying what the
// player should show. The yellow frame marks the edge of the picture.
[[nodiscard]] static int Demo(const char* const video, const char* const captions)
{
    struct Part
    {
        const char* text;
        Scene scene;
    };

    const std::array<Part, 11U> parts{
        {{"1  Film mit Balken\nSoll: Balken abgeschnitten", {35, Scope}},
         {"2  Vollbild\nSoll: ganzer gelber Rahmen sichtbar", {10, 0}},
         {"3  Balken kommen zurück\nSoll: nach etwa 1 Sekunde abgeschnitten", {12, Scope}},
         {"4  Vollbild\nSoll: ganzer gelber Rahmen sichtbar", {10, 0}},
         {"5  Nachthimmel, Vollbild\nSoll: Bild bleibt ruhig", {15, 0, Picture::NightSky}},
         {"6  Oben und unten dunkel, Vollbild\nSoll: Bild bleibt ruhig", {15, 0, Picture::Vignette}},
         {"7  Blick durch einen Spalt, Vollbild\nSoll: Bild bleibt ruhig", {15, 0, Picture::Slot}},
         {"8  Balken mit Untertitel\nSoll: Untertitel bleibt sichtbar", {12, Scope, Picture::Bright, true}},
         {"9  Vollbild\nSoll: ganzer gelber Rahmen sichtbar", {10, 0}},
         {"10  Neues Format 2:1\nSoll: nach etwa 5 Sekunden abgeschnitten", {15, Univisium}},
         {"11  Wieder Kinoformat\nSoll: schnell abgeschnitten", {12, Scope}}}};
    constexpr int Fps{24};
    FILE *out{nullptr}, *srt{nullptr};
    if (fopen_s(&out, video, "wb") || fopen_s(&srt, captions, "w"))
    {
        return 1;
    }
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(W) * H * 4U);
    unsigned frame{0U};
    int number{0}, begin{0};
    for (const auto& part : parts)
    {
        const int end{begin + static_cast<int>(part.scene.seconds)};
        std::fprintf(srt,
                     "%d\n00:%02d:%02d,000 --> 00:%02d:%02d,000\n%s\n\n",
                     ++number,
                     begin / 60,
                     begin % 60,
                     end / 60,
                     end % 60,
                     part.text);
        begin = end;
        const int top{static_cast<int>(part.scene.bar * H)}, bottom{H - top - 1};
        for (int i{0}; i < part.scene.seconds * Fps; ++i, ++frame)
        {
            Draw(pixels, part.scene, static_cast<double>(i) / Fps, frame / 4U);
            for (int y{top}; (part.scene.picture == Picture::Bright) && (y <= bottom); ++y)
            {
                for (int x{0}; x < W; ++x)
                {
                    if ((y - top < 3) || (bottom - y < 3) || (x < 3) || (x >= W - 3))
                    {
                        std::uint8_t* const p{&pixels[(static_cast<std::size_t>(y) * W + x) * 4U]};
                        p[0U] = p[1U] = 255U;
                        p[2U] = 0U;
                    }
                }
            }
            std::fwrite(pixels.data(), 1U, pixels.size(), out);
        }
    }
    std::fclose(out);
    std::fclose(srt);
    return 0;
}

int main(int argc, char** argv)
{
    if ((argc == 5) && !std::strcmp(argv[1], "--video"))
    {
        return Video(std::atoi(argv[2]), std::atoi(argv[3]), !std::strcmp(argv[4], "dynamic"));
    }
    if ((argc == 4) && !std::strcmp(argv[1], "--demo"))
    {
        return Demo(argv[2], argv[3]);
    }
    const bool verbose{(argc == 2) && !std::strcmp(argv[1], "--verbose")};
    const std::vector<Pattern> patterns{Patterns()};
    std::vector<Result> results(patterns.size());
    if (verbose)
    {
        for (std::size_t index{0U}; index < patterns.size(); ++index)
        {
            std::printf("%s\n", patterns[index].name);
            results[index] = Run(patterns[index], stdout);
        }
    }
    else
    {
        const unsigned hardware{std::thread::hardware_concurrency()};
        const std::size_t workers{std::min(patterns.size(), static_cast<std::size_t>(hardware ? hardware : 1U))};
        std::atomic<std::size_t> next{0U};
        std::vector<std::thread> threads;
        threads.reserve(workers);
        for (std::size_t worker{0U}; worker < workers; ++worker)
        {
            threads.emplace_back(
                [&]
                {
                    for (;;)
                    {
                        const std::size_t index{next.fetch_add(1U)};
                        if (index >= patterns.size())
                        {
                            return;
                        }
                        results[index] = Run(patterns[index], nullptr);
                    }
                });
        }
        for (std::thread& thread : threads)
        {
            thread.join();
        }
    }
    int failed{0};
    for (std::size_t index{0U}; index < patterns.size(); ++index)
    {
        const Pattern& pattern{patterns[index]};
        const Result& r{results[index]};
        const bool ok{(r.longestLoss <= pattern.lossSeconds) && (r.longestWait <= pattern.cropWithin) &&
                      (r.changes <= r.formats + pattern.extraChanges)};
        failed += !ok;
        std::printf("%s %-42s picture cut %5.1f s, wait for crop %5.1f s, changes %d of %d\n",
                    ok ? "PASS" : "FAIL",
                    pattern.name,
                    r.longestLoss,
                    r.longestWait,
                    r.changes,
                    r.formats);
    }
    return failed ? 1 : 0;
}
