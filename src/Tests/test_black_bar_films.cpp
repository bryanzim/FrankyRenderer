// Runs the black bar detection over real film frames put into random formats, so
// the true picture area is always known. Not part of CI: it needs recordings.
//   test_black_bar_films RUNS SEED FILE...    random sessions, prints a summary
//   test_black_bar_films one SEED FILE...     one session with every event
// A recording holds the brightest RGB channel as 1024x576 bytes at 5 fps.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Renderer/BlackBarDetector.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

constexpr int FilmW{1024}, FilmH{576};
constexpr double Frame{.2};

struct Film
{
    std::string name;
    const std::uint8_t* data{nullptr};
    std::size_t frames{0U};
    int top{0}, bottom{FilmH}; // the picture of the recording

    [[nodiscard]] bool Open(const char* const path)
    {
        name = path;
        name = name.substr(name.find_last_of("/\\") + 1);
        const HANDLE file{
            ::CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr)};
        LARGE_INTEGER size{};
        if ((file == INVALID_HANDLE_VALUE) || !::GetFileSizeEx(file, &size) || (size.QuadPart < FilmW * FilmH * 1000))
        {
            return false;
        }
        const HANDLE map{::CreateFileMappingA(file, nullptr, PAGE_READONLY, 0, 0, nullptr)};
        data = static_cast<const std::uint8_t*>(::MapViewOfFile(map, FILE_MAP_READ, 0U, 0U, 0U));
        frames = static_cast<std::size_t>(size.QuadPart) / (FilmW * FilmH);
        // Rows ever lit over a third of the width belong to the picture.
        std::vector<int> lit(FilmH);
        for (std::size_t i{0U}; i < 400U; ++i)
        {
            const std::uint8_t* const f{data + frames * i / 400U * FilmW * FilmH};
            for (int y{0}; y < FilmH; ++y)
            {
                int n{0};
                for (int x{0}; x < FilmW; ++x)
                {
                    n += f[y * FilmW + x] > 12U;
                }
                lit[y] += n > FilmW / 3;
            }
        }
        while ((top < FilmH / 3) && (lit[top] < 8))
        {
            ++top;
        }
        while ((bottom > FilmH * 2 / 3) && (lit[bottom - 1] < 8))
        {
            --bottom;
        }
        top += top ? 2 : 0;
        bottom -= bottom < FilmH ? 2 : 0;
        return data && (frames > 1000U);
    }
};

struct Segment
{
    double bar{0}, skew{0};   // bar height as a share of the frame; rows the lower bar differs
    double seconds{0};        // length
    double slide{0}, fade{0}; // animated change and fade from black at the start
    bool cut{false};          // show the middle of the film picture instead of scaling it
    int subtitle{0};          // 0 none, 1 bottom bar, 2 over the edge, 3 top bar, 4 in the picture
    int logo{0};              // 0 none, 1 in the top bar, 2 in the bottom bar
    bool narrow{false};       // a 4:3 picture between black sides
    bool seek{false};         // starts with a seek
    double pause{0};          // seconds the last picture stands still
};

struct Event
{
    std::string text;
};

struct Totals
{
    double hours{0}, cutSeconds{0}, litCutSeconds{0U}, barSeconds{0U}, waitSeconds{0U};
    int formats{0}, changes{0}, cuts{0}, litCuts{0}, returns{0}, slow{0}, missed{0}, flicker{0};
    std::vector<double> waits;
};

static Totals Session(const unsigned seed,
                      const std::vector<Film>& films,
                      const bool dynamic,
                      FILE* const log,
                      std::vector<Event>* const bad)
{
    std::mt19937 random(seed);
    std::uint32_t quick{seed * 2654435761U + 1U};
    const auto grain{[&](const int limit)
                     {
                         quick ^= quick << 13U, quick ^= quick >> 17U, quick ^= quick << 5U;
                         return static_cast<std::uint8_t>(quick % static_cast<std::uint32_t>(limit));
                     }};
    auto chance{[&](const double p) { return std::uniform_real_distribution<>(0, 1)(random) < p; }};
    const auto between{[&](const double a, const double b) { return std::uniform_real_distribution<>(a, b)(random); }};
    const Film& film{films[random() % films.size()]};
    const std::array<std::array<int, 4U>, 6U> probes{{{1024, 576, 3840, 2160},
                                                      {1024, 576, 1920, 1080},
                                                      {1024, 576, 1280, 720},
                                                      {1024, 576, 3840, 2160},
                                                      {720, 480, 720, 480},
                                                      {640, 360, 640, 360}}};
    const auto& probe{probes[random() % 6]};
    const int w{probe[0U]}, h{probe[1U]}, sourceW{probe[2U]}, sourceH{probe[3U]};
    const int noise{static_cast<int>(random() % 5)}, ring{chance(.4) ? static_cast<int>(1 + random() % 3) : 0};
    const bool soft{chance(.5)};

    // The formats of this video: mostly two, sometimes many.
    const std::array<double, 8U> formats{0, .0195, .0556, .0955, .1216, .1277, .1298, .178};
    std::vector<double> used{chance(.8) ? 0 : formats[random() % 8], formats[1 + random() % 7]};
    if (chance(.3))
    {
        used.push_back(formats[random() % 8]);
    }
    const bool fast{chance(.3)};
    std::vector<Segment> plan;
    double length{0};
    std::size_t last{random() % used.size()};
    while (length < 900)
    {
        Segment s;
        if (!plan.empty() && chance(.85))
        {
            last = (last + 1U + random() % (used.size() - 1U)) % used.size();
        }
        s.bar = used[last];
        s.skew = chance(.2) ? between(-2, 2) : 0;
        s.seconds = fast ? between(2, 25) : std::exp(between(std::log(5.), std::log(240.)));
        s.slide = chance(.25) ? between(.3, 2.5) : 0;
        s.fade = chance(.2) ? between(.4, 3) : 0;
        s.cut = chance(.5);
        s.subtitle = chance(.35) ? static_cast<int>(1 + random() % 4) : 0;
        s.logo = chance(.08) ? static_cast<int>(1 + random() % 2) : 0;
        s.narrow = chance(.04);
        s.seek = chance(.08);
        s.pause = chance(.06) ? between(2, 40) : 0;
        length += s.seconds + s.pause;
        plan.push_back(s);
    }

    BlackBarSettings settings;
    settings.enabled = TRUE;
    settings.dynamic = dynamic;
    BlackBarDetector detector;
    std::vector<std::uint8_t> gray(static_cast<std::size_t>(w) * h), pixels(static_cast<std::size_t>(w) * h * 4U, 255U);
    std::vector<int> columns(w);
    Totals t;
    std::size_t frame{random() % film.frames};
    std::uint64_t now{1000U};
    RECT shown{0, 0, sourceW, sourceH};
    double cutFor{0}, litFor{0}, previousBar{plan[0U].bar}, sinceChange{100U};
    double subtitleLeft{0}, subtitleGap{1};
    unsigned textSeed{1U};
    std::vector<double> seen; // formats cropped before
    const auto tell{
        [&](const char* const what, const double value, const Segment& s)
        {
            std::array<char, 256U> line{};
            const int at{static_cast<int>(frame * Frame)};
            std::snprintf(line.data(),
                          line.size(),
                          "seed %u %7.1f s  %-22s %6.1f  true %.0f  crop %ld/%ld of %d  %s %d:%02d:%02d%s%s%s",
                          seed,
                          now / 1000.,
                          what,
                          value,
                          s.bar * sourceH,
                          shown.top,
                          sourceH - shown.bottom,
                          sourceH,
                          film.name.c_str(),
                          at / 3600U,
                          at / 60U % 60U,
                          at % 60U,
                          s.subtitle ? " subtitle" : "",
                          s.logo ? " logo" : "",
                          s.narrow ? " 4:3" : "");
            if (log)
            {
                std::fprintf(log, "%s\n", line.data());
            }
            if (bad && !log)
            {
                bad->push_back({line.data()});
            }
        }};
    for (const auto& s : plan)
    {
        if (s.seek)
        {
            frame = random() % film.frames;
            detector.Discontinuity();
        }
        const double total{s.seconds + s.pause};
        double wait{0};
        bool reached{s.bar == 0}, provable{false};
        double provableFor{0};
        t.formats += std::abs(s.bar - previousBar) > .004;
        for (double at{0U}; at < total;)
        {
            const double step{chance(.02) ? between(.5, 2.5) : between(.2, .24)};
            const bool paused{at >= s.seconds};
            if (!paused)
            {
                frame += static_cast<std::size_t>(std::max(1., std::round(step / Frame)));
            }
            if (frame >= film.frames)
            {
                frame = 0U;
            }
            const double move{s.slide > 0U ? std::min(1., at / s.slide) : 1U};
            const double bar{previousBar + (s.bar - previousBar) * move};
            const int top{static_cast<int>(std::lround(bar * h))},
                bottom{h - (bar > .01 ? std::max(0, top + static_cast<int>(s.skew)) : top)};
            const double gain{s.fade > 0U ? std::min(1., at / s.fade) : 1U};

            // The film picture in the frame.
            const std::uint8_t* const source{film.data + frame * FilmW * FilmH};
            const int filmH{film.bottom - film.top};
            const int sideW{s.narrow ? w / 8 : 0};
            for (int x{0}; x < w; ++x)
            {
                columns[x] =
                    (x < sideW) || (x >= w - sideW) ? -1 : (x - sideW) * (FilmW - 1) / std::max(1, w - 2 * sideW);
            }
            for (int y{0}; y < h; ++y)
            {
                std::uint8_t* const line{&gray[static_cast<std::size_t>(y) * w]};
                if ((y < top) || (y >= bottom))
                {
                    const int away{y < top ? top - y : y - bottom + 1};
                    for (int x{0}; x < w; ++x)
                    {
                        line[x] = noise ? grain(noise + 1U) : static_cast<std::uint8_t>(0U);
                    }
                    // Blocks of compression noise beside the picture edge.
                    if ((away <= ring) && (bar > .01))
                    {
                        for (int x{static_cast<int>(random() % 64)}; x < w; x += 8 + static_cast<int>(random() % 90))
                        {
                            for (int i{0}; (i < 8) && (x + i < w); ++i)
                            {
                                line[x + i] = static_cast<std::uint8_t>(4U + grain(12U));
                            }
                        }
                    }
                    continue;
                }
                const int inside{y - top}, height{bottom - top};
                const int row{s.cut ? film.top + (filmH - filmH * height / h) / 2 + inside * filmH / h
                                    : film.top + inside * filmH / height};
                const std::uint8_t* const from{source +
                                               static_cast<std::size_t>(std::clamp(row, 0, FilmH - 1)) * FilmW};
                const bool dim{soft && (bar > .01) && ((inside == 0) || (inside == height - 1))};
                for (int x{0}; x < w; ++x)
                {
                    int v{columns[x] < 0 ? 0 : from[columns[x]]};
                    v = gain < 1 ? static_cast<int>(v * gain) : v;
                    line[x] = static_cast<std::uint8_t>(dim ? v / 2 : v);
                }
            }
            // Subtitles come and go; letters are blocks of random width.
            if (!paused)
            {
                subtitleGap -= step;
                if (s.subtitle && (subtitleLeft <= 0) && (subtitleGap <= 0))
                {
                    subtitleLeft = between(1, 6);
                    subtitleGap = subtitleLeft + between(.1, 12);
                    textSeed = static_cast<unsigned>(random());
                }
                subtitleLeft -= step;
            }
            if (s.subtitle && (subtitleLeft > 0))
            {
                std::mt19937 letters(textSeed);
                const int size{h / 24}, lines{1 + static_cast<int>(letters() % 2U)};
                int y0{s.subtitle == 1   ? h - h / 40 - size * lines * 5 / 4
                       : s.subtitle == 2 ? bottom - size / 2
                       : s.subtitle == 3 ? h / 40
                                         : bottom - 3 * size};
                for (int l{0}; l < lines; ++l, y0 += size * 5 / 4)
                {
                    const int wide{w / 8 + static_cast<int>(letters() % (w / 2))};
                    for (int x{(w - wide) / 2}; x < (w + wide) / 2;)
                    {
                        const int ink{2 + static_cast<int>(letters() % 5)}, gap{1 + static_cast<int>(letters() % 4)};
                        const int tall{letters() % 3 ? size * 2 / 3 : size};
                        for (int y{y0 + size - tall}; y < y0 + size; ++y)
                        {
                            for (int i{0}; (i < ink) && (x + i < w); ++i)
                            {
                                if ((y >= 0) && (y < h))
                                {
                                    gray[static_cast<std::size_t>(y) * w + x + i] = 225U;
                                }
                            }
                        }
                        x += ink + gap + (letters() % 7 ? 0 : 8);
                    }
                }
            }
            if (s.logo)
            {
                const int y0{s.logo == 1 ? h / 40 : h - h / 40 - h / 18};
                for (int y{y0}; y < y0 + h / 18; ++y)
                {
                    for (int x{w * 7 / 8}; x < w * 15 / 16; ++x)
                    {
                        gray[static_cast<std::size_t>(y) * w + x] = static_cast<std::uint8_t>(120U + (x * y) % 100U);
                    }
                }
            }
            for (std::size_t i{0U}; i < gray.size(); ++i)
            {
                pixels[i * 4U] = pixels[i * 4U + 1U] = pixels[i * 4U + 2U] = gray[i];
            }

            detector.Observe(pixels.data(), w, h, static_cast<std::size_t>(w) * 4U, sourceW, sourceH, settings, now);
            const RECT crop{detector.ContentBounds(sourceW, sourceH)};
            const double scale{static_cast<double>(sourceH) / h}, near_{std::max(3U * scale, sourceH / 100.)};
            sinceChange += step;
            if ((std::abs(crop.top - shown.top) > near_) || (std::abs(crop.bottom - shown.bottom) > near_))
            {
                ++t.changes;
                t.flicker += sinceChange < 2;
                sinceChange = 0;
                shown = crop;
                if (log)
                {
                    tell("change", 0, s);
                }
            }
            shown = crop;
            // Picture outside the crop, and how much of it can be seen.
            const int cropTop{static_cast<int>(crop.top / scale + .5)},
                cropBottom{static_cast<int>(crop.bottom / scale + .5)};
            const RECT view{detector.Bounds(sourceW, sourceH)}; // a bar with text in it is shown
            const int viewTop{static_cast<int>(view.top / scale + .5)},
                viewBottom{static_cast<int>(view.bottom / scale + .5)};
            const bool cut{(viewTop > top + 3) || (viewBottom < bottom - 3)};
            std::size_t lit{0U};
            if (cut)
            {
                for (int y{top}; y < bottom; ++y)
                {
                    if ((y < viewTop - 1) || (y > viewBottom))
                    {
                        for (int x{0}; x < w; ++x)
                        {
                            lit += gray[static_cast<std::size_t>(y) * w + x] > 16U;
                        }
                    }
                }
            }
            const bool visible{lit > static_cast<std::size_t>(w) * h / 400U};
            const auto count{[&](const bool on, double& time, double& sum, int& number, const char* const what)
                             {
                                 if (on)
                                 {
                                     if (log && (*what == 'V') && (time <= 1.6) && (time + step > 1.6))
                                     {
                                         std::array<char, 64U> file{};
                                         std::snprintf(file.data(), file.size(), "cut_%u_%.0f.pgm", seed, now / 1000.);
                                         tell(file.data(), 0, s);
                                         if (FILE* image; !fopen_s(&image, file.data(), "wb"))
                                         {
                                             for (int y : {viewTop, viewBottom})
                                             {
                                                 for (int x{0}; (x < w) && (y > 0) && (y < h); x += 8)
                                                 {
                                                     gray[static_cast<std::size_t>(y) * w + x] = 255U;
                                                 }
                                             }
                                             std::fprintf(image, "P5\n%d %d\n255\n", w, h);
                                             std::fwrite(gray.data(), 1U, gray.size(), image);
                                             std::fclose(image);
                                         }
                                     }
                                     time += step;
                                     sum += step;
                                     return;
                                 }
                                 if (time > 1.6)
                                 {
                                     ++number;
                                     tell(what, time, s);
                                 }
                                 time = 0;
                             }};
            count(cut, cutFor, t.cutSeconds, t.cuts, "dark picture cut");
            count(visible, litFor, t.litCutSeconds, t.litCuts, "VISIBLE picture cut");
            if ((s.bar > 0) && (move >= 1))
            {
                t.barSeconds += step;
                const int slack{std::max(4, h / 100)};
                const bool right{(std::abs(cropTop - top) <= slack) && (std::abs(cropBottom - bottom) <= slack)};
                // Could anybody see the edges here? Both lit over most of the width.
                const auto edgeLit{[&](int y, const int d)
                                   {
                                       int most{0};
                                       for (int i{0}; i < 4; ++i, y += d)
                                       {
                                           int n{0};
                                           for (int x{0}; x < w; ++x)
                                           {
                                               n += gray[static_cast<std::size_t>(y) * w + x] > 5U;
                                           }
                                           most = std::max(most, n);
                                       }
                                       return most > w * .62;
                                   }};
                if (!right && edgeLit(top, 1) && edgeLit(bottom - 1, -1) && !paused && !s.logo)
                {
                    provableFor += step;
                }
                if (!right)
                {
                    t.waitSeconds += step;
                }
                if (!reached)
                {
                    wait += step;
                }
                if (right && !reached)
                {
                    reached = true;
                    ++t.returns;
                    t.waits.push_back(wait);
                }
                else if (reached && !right && (at > 1) && !provable && !cut)
                {
                    provable = true; // lost the crop within the format
                    ++t.slow;
                    tell("crop opened", at, s);
                }
            }
            now += static_cast<std::uint64_t>(step * 1000U);
            at += step;
        }
        if (!reached && (provableFor > 10))
        {
            ++t.missed;
            tell("bars never cropped", provableFor, s);
        }
        previousBar = s.bar;
        t.hours += total / 3600;
    }
    return t;
}

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        return 2;
    }
    std::vector<Film> films;
    for (int i{3}; i < argc; ++i)
    {
        Film film;
        if (!film.Open(argv[i]))
        {
            return std::printf("cannot read %s\n", argv[i]), 2U;
        }
        std::printf(
            "%s: %.0f min, picture rows %d-%d\n", film.name.c_str(), film.frames * Frame / 60U, film.top, film.bottom);
        films.push_back(film);
    }
    const unsigned first{static_cast<unsigned>(std::atoi(argv[2U]))};
    if (!std::strcmp(argv[1], "one"))
    {
        return Session(first, films, true, stdout, nullptr), 0U;
    }
    const int runs{std::atoi(argv[1U])};
    for (const bool dynamic : {false, true})
    {
        std::atomic<int> next{0};
        std::mutex lock;
        Totals all;
        std::vector<Event> events;
        std::vector<std::thread> threads;
        for (unsigned i{0U}; i < std::max(2U, std::thread::hardware_concurrency() - 4U); ++i)
        {
            threads.emplace_back(
                [&]
                {
                    for (int run; (run = next++) < runs;)
                    {
                        std::vector<Event> bad;
                        const Totals t{Session(first + static_cast<unsigned>(run), films, dynamic, nullptr, &bad)};
                        std::lock_guard guard(lock);
                        all.hours += t.hours, all.cutSeconds += t.cutSeconds, all.litCutSeconds += t.litCutSeconds;
                        all.barSeconds += t.barSeconds, all.waitSeconds += t.waitSeconds;
                        all.formats += t.formats, all.changes += t.changes, all.cuts += t.cuts;
                        all.litCuts += t.litCuts, all.returns += t.returns, all.slow += t.slow;
                        all.missed += t.missed, all.flicker += t.flicker;
                        all.waits.insert(all.waits.end(), t.waits.begin(), t.waits.end());
                        events.insert(events.end(), bad.begin(), bad.end());
                    }
                });
        }
        for (auto& thread : threads)
        {
            thread.join();
        }
        std::sort(all.waits.begin(), all.waits.end());
        const auto share{
            [&](const double p)
            {
                return all.waits.empty()
                           ? 0.
                           : all.waits[static_cast<std::size_t>(p * static_cast<double>(all.waits.size() - 1U))];
            }};
        std::printf("\n== switch %s: %.0f h, %d changes of format\n", dynamic ? "on" : "off", all.hours, all.formats);
        std::printf("crop changes %d, within 2 s of another %d\n", all.changes, all.flicker);
        std::printf("visible picture cut: %d times, %.0f s in all\n", all.litCuts, all.litCutSeconds);
        std::printf("dark picture cut:    %d times, %.0f s in all\n", all.cuts, all.cutSeconds);
        std::printf("bars shown %.1f %% of the time they were there, cropped %d times after %.1f s (90 %%: %.1f s)\n",
                    100U * all.waitSeconds / std::max(1., all.barSeconds),
                    all.returns,
                    share(.5),
                    share(.9));
        std::printf(
            "crop opened inside a format: %d, bars never cropped though visible > 10 s: %d\n", all.slow, all.missed);
        if (dynamic)
        {
            for (const auto& event : events)
            {
                std::printf("%s\n", event.text.c_str());
            }
        }
    }
    return 0;
}
