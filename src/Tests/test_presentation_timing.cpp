#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Renderer/MotionTiming.h"
#include "Renderer/PresentationMeasurement.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

int main()
{
    DurationMeasurement duration;
    Require(duration.RecentAverage(1000) == 0, "empty recent render average");
    duration.Add(1000, 12);
    for (std::uint64_t i{1U}; i <= 5U; ++i)
    {
        duration.Add(1000U + i, .6);
    }
    Require(std::abs(duration.RecentAverage(1005) - 2.5) < 1e-9,
            "one expensive source picture and five cache outputs form their mean, not their peak");
    duration.Add(6001, 1);
    Require(std::abs(duration.RecentAverage(6001) - (5 * .6 + 1) / 6) < 1e-9,
            "recent render average excludes samples older than five seconds");
    Require(duration.RecentAverage(11001) == 1, "five-second boundary remains included");
    Require(duration.RecentAverage(11002) == 0, "paused measurements expire without another sample");
    Require(std::abs(duration.Average() - 16. / 7) < 1e-9, "lifetime diagnostic average is retained");
    duration.Reset();
    Require(duration.RecentAverage(11002) == 0, "reset clears recent render average");
    std::puts("PASS rolling five-second render average, cached refreshes, expiration and reset");

    constexpr std::int64_t period{100000U}, epoch{1000000000U};
    PresentationMeasurement original, fixed;
    original.Period(period);
    fixed.Period(period);
    for (std::uint32_t id{1U}; id <= 10000U; ++id)
    {
        const std::int64_t timeline{id * period};
        const std::int64_t clockNoise{id % 31U == 0U ? -2 * period : id % 7U == 0U ? period : 0};
        const std::int64_t due{epoch + timeline + clockNoise};
        original.Submit(id, due, true);
        fixed.Submit(id, due, true, timeline);
        original.Observe(id, id + 100U, true, true, epoch + timeline + period);
        fixed.Observe(id, id + 100U, true, true, epoch + timeline + period);
    }
    Require(original.glitches > 0, "noisy clock conversion reproduces false errors in continuous scanout");
    Require((fixed.glitches == 0) && (fixed.repeatedRefreshes == 0), "stable media timeline rejects false repeats");
    std::printf("PASS noisy clock reproduction: old=%llu glitches, fixed=0\n", original.glitches);

    for (const double fps : {23.976, 24., 25., 30., 50., 59.94, 60., 120.})
    {
        PresentationMeasurement cadence;
        cadence.Period(period);
        for (std::uint32_t id{1U}; id <= 10000U; ++id)
        {
            const std::int64_t timeline{static_cast<std::int64_t>(std::llround(id * 120. / fps * period))};
            const auto refresh{static_cast<std::uint32_t>(std::llround(static_cast<double>(timeline) / period)) + 100U};
            cadence.Submit(id, epoch + timeline, true, timeline);
            cadence.Observe(id, refresh, true, true, epoch + refresh * period);
        }
        Require(cadence.glitches == 0, "ordinary fractional/integer video cadence has no false errors");
    }
    std::puts("PASS ordinary 23.976/24/25/30/50/59.94/60/120 fps cadence");

    {
        // Without Smooth Motion a picture may sit up to a third of a refresh
        // on either side of its rounded refresh; drifting from one side to the
        // other is two refreshes in total but never a missed refresh.
        PresentationMeasurement swing;
        swing.Period(period);
        for (std::uint32_t id{1U}; id <= 300U; ++id)
        {
            const std::int64_t timeline{static_cast<std::int64_t>(std::llround(id * 6.006 * period))};
            const int side{id <= 100U ? -1 : id <= 200U ? 0 : 1};
            const auto refresh{
                static_cast<std::uint32_t>(std::llround(static_cast<double>(timeline) / period) + 100U + side)};
            swing.Submit(id, epoch + timeline, true, timeline);
            swing.Observe(id, refresh, true, true, epoch + (refresh - 100U) * period);
        }
        Require((swing.glitches == 0) && (swing.repeatedRefreshes == 0),
                "a slow swing across a refresh is not counted");
    }
    std::puts("PASS a picture moving across its refresh boundary is not counted as two refreshes late");

    PresentationMeasurement stall;
    stall.Period(period);
    for (std::uint32_t id{1U}; id <= 1000U; ++id)
    {
        const std::int64_t timeline{id * period};
        const std::uint32_t extra{id >= 100U ? 3U : 0U};
        stall.Submit(id, epoch + timeline, true, timeline);
        stall.Observe(id, id + 100U + extra, true, true, epoch + timeline + (1U + extra) * period);
    }
    Require((stall.glitches == 1) && (stall.repeatedRefreshes == 3), "actual three-refresh stall remains visible");
    stall.Reset(false, true);
    stall.Submit(1001, epoch + 1001 * period, true, 0);
    stall.Observe(1001, 1200, true, true, epoch + 1001 * period + 7 * period);
    Require(stall.glitches == 2, "late first picture after restart remains visible");
    std::puts("PASS real missed refreshes and late restart are still counted");

    DropMeasurement drops;
    drops.Observe(14);
    drops.RestartSource();
    drops.Observe(2);
    Require(drops.total == 16, "real scheduler drops remain independent of display timing");
    std::puts("PASS independent real drop counts preserved");

    // Frames skipped because the video is faster than the display are counted
    // apart; the drop counter the renderer passes on already leaves them out.
    {
        DropMeasurement fast;
        for (int frame{0}; frame < 1000; ++frame)
        {
            fast.Skip();
        }
        fast.Observe(3);
        Require((fast.skipped == 1000U) && (fast.total == 3U), "skipped frames are no drops");
        fast.Reset();
        Require((fast.total == 0U) && (fast.skipped == 0U), "reset clears skipped frames");
    }
    std::puts("PASS skipped frames of a faster video counted apart from real drops");

    unsigned combinations{0U}, injectedStalls{0U};
    constexpr double frequency{10000000.};
    for (const double fps : {15.,
                             23.976,
                             24000. / 1001,
                             24.,
                             25.,
                             29.97,
                             30000. / 1001,
                             30.,
                             48.,
                             50.,
                             59.94,
                             60000. / 1001,
                             60.,
                             100.,
                             119.88,
                             120000. / 1001,
                             120.})
    {
        for (const double hz :
             {24000. / 1001, 24., 25., 30., 48., 50., 60000. / 1001, 60., 100., 120000. / 1001, 120., 144., 165., 240.})
        {
            if (fps > hz)
            {
                continue;
            } // An overloaded cadence cannot display every source image.
            const double displayPeriod{frequency / hz};
            for (const bool roundedMilliseconds : {false, true})
            {
                PresentationMeasurement cadence, delayed;
                cadence.Period(displayPeriod);
                delayed.Period(displayPeriod);
                for (std::uint32_t id{1U}; id <= 4096U; ++id)
                {
                    const std::int64_t timeline{std::llround(id * (roundedMilliseconds ? 1000. : frequency) / fps) *
                                                (roundedMilliseconds ? 10000U : 1U)};
                    const std::uint32_t refresh{static_cast<std::uint32_t>(std::ceil(timeline / displayPeriod)) + 100U};
                    const std::int64_t noisyDue{epoch + timeline +
                                                static_cast<std::int64_t>((id % 23U == 0U   ? -2
                                                                           : id % 11U == 0U ? 1
                                                                                            : 0) *
                                                                          displayPeriod)};
                    const std::int64_t shown{epoch + std::llround((refresh - 100U) * displayPeriod)};
                    cadence.Submit(id, noisyDue, true, timeline);
                    cadence.Observe(id, refresh, true, true, shown);
                    const std::uint32_t extra{id >= 2048U ? 3U : 0U};
                    delayed.Submit(id, noisyDue, true, timeline);
                    delayed.Observe(id,
                                    refresh + extra,
                                    true,
                                    true,
                                    shown + static_cast<std::int64_t>(std::llround(extra * displayPeriod)));
                }
                if (cadence.glitches || (delayed.glitches == 0) || (delayed.repeatedRefreshes < 2))
                {
                    std::printf("FAIL fps=%.9f hz=%.9f rounded=%d false=%llu real=%llu/%llu\n",
                                fps,
                                hz,
                                roundedMilliseconds,
                                cadence.glitches,
                                delayed.repeatedRefreshes,
                                delayed.glitches);
                    return 1;
                }
                ++combinations;
                ++injectedStalls;
            }
            // Smooth Motion outputs must remain on one unique display grid,
            // independently of the source's integer or fractional frame rate.
            PresentationMeasurement mixed;
            mixed.Period(displayPeriod);
            std::uint32_t id{0U};
            for (int frame{0}; frame < 512; ++frame)
            {
                const auto start{std::llround(frame * 1000. / fps) * 10000U};
                const auto end{std::llround((frame + 1U) * 1000. / fps) * 10000U};
                for (const auto& tick : MotionTicks(start, end, displayPeriod))
                {
                    ++id;
                    const auto refresh{static_cast<std::uint32_t>(std::llround(tick.start / displayPeriod)) + 100U};
                    mixed.Submit(id, epoch + tick.start, true, tick.start);
                    mixed.Observe(id, refresh, true, true, epoch + tick.start);
                }
            }
            Require((mixed.glitches == 0U) && (id > 0U), "mixed integer/fractional frame rates keep accurate counters");
        }
    }
    std::printf("PASS %u integer/fractional cadence and timestamp combinations, %u real stalls detected\n",
                combinations,
                injectedStalls);

    PresentationMeasurement variable;
    variable.Period(period);
    std::int64_t timeline{0U};
    std::uint32_t refresh{100U};
    for (std::uint32_t id{1U}; id < 10000U; ++id)
    {
        const auto step{id % 3U == 0U ? 5U : id % 3U == 1U ? 4U : 2U};
        timeline += step * period;
        refresh += step;
        variable.Submit(id, epoch + timeline + (id % 7U == 0U ? -2 * period : 0), true, timeline);
        variable.Observe(id, refresh, true, true, epoch + timeline);
    }
    Require(variable.glitches == 0, "variable frame rate follows actual timestamps rather than nominal fps");
    std::puts("PASS variable frame rate with changing image intervals");

    PresentationMeasurement longRun;
    const double fractionalPeriod{frequency / (120000. / 1001)};
    longRun.Period(fractionalPeriod);
    for (std::uint32_t id{1U}; id <= 2000000U; ++id)
    {
        const auto stamp{static_cast<std::int64_t>(std::llround(id * fractionalPeriod))};
        longRun.Submit(id, epoch + stamp, true, stamp);
        longRun.Observe(id, id + 100U, true, true, epoch + stamp);
    }
    Require(longRun.glitches == 0, "fractional refresh remains accurate over millions of presentations");
    std::puts("PASS 2,000,000 fractional-refresh presentations without accumulated rounding errors");

    // Reference clock 100 ppm fast against a 120 Hz scanout for one hour. Windowed
    // flip presentation normally reports one picture ahead of scanout before a
    // submit (measured); DXGI blocks Present once three are waiting.
    const auto simulate{[](const bool resync, std::uint64_t& skipped)
                        {
                            PresentBacklog backlog;
                            std::uint32_t queued{1U}, deepest{0U};
                            std::uint64_t blocked{0U};
                            double clock{0};
                            for (std::uint32_t refresh{0U}; refresh < 120U * 3600U; ++refresh)
                            {
                                clock += 1.0001;
                                int ticks{0};
                                while (clock >= 1)
                                {
                                    clock -= 1;
                                    ++ticks;
                                }
                                for (int t{0}; t < ticks; ++t)
                                {
                                    if (resync && backlog.Skip(queued))
                                    {
                                        continue;
                                    }
                                    if (queued >= 3U)
                                    {
                                        ++blocked;
                                    }
                                    else
                                    {
                                        ++queued;
                                    }
                                }
                                deepest = std::max(deepest, queued);
                                if (queued > 1U)
                                {
                                    --queued;
                                }
                            }
                            skipped = backlog.skipped;
                            return std::pair(deepest, blocked);
                        }};
    std::uint64_t skipped{0U};
    auto drifting{simulate(false, skipped)};
    Require((drifting.first == 3) && (drifting.second > 0), "uncorrected clock drift fills the swapchain queue");
    const auto corrected{simulate(true, skipped)};
    // Jitter may still meet a fresh surplus before the backlog is confirmed;
    // without resync every later jitter blocks for the rest of playback.
    Require(corrected.second * 20 < drifting.second, "resync drains the backlog instead of blocking indefinitely");
    Require((skipped >= 40U) && (skipped <= 60U), "only the surplus pictures are left out");
    std::printf("PASS clock drift: %llu blocked presents uncorrected, %llu with %llu ticks left out per hour\n",
                static_cast<unsigned long long>(drifting.second),
                static_cast<unsigned long long>(corrected.second),
                static_cast<unsigned long long>(skipped));

    PresentBacklog jitter;
    for (int tick{0}; tick < 120 * 3600; ++tick)
    {
        jitter.Skip((tick % 37 == 0) || (tick % 53 < 20) ? 2 : 1);
    }
    Require(!jitter.skipped, "ordinary queue jitter never leaves out a tick");
    std::puts("PASS queue jitter without a lasting backlog leaves every tick in place");

    // Scanout shows one picture per refresh, never before it was submitted.
    // Ticks come from a reference clock off by `ppm`; their reported due time
    // carries the clock conversion noise of the first test.
    struct Scanout
    {
        std::uint64_t skipped{0U};
        double worst{0};
    };

    const auto scanout{
        [&](const double ppm, const bool resync)
        {
            PresentationMeasurement measurement;
            measurement.Period(period);
            Scanout result;
            std::int64_t slot{0U};
            std::uint32_t id{0U};
            for (std::int64_t tick{1U}; tick <= 120 * 3600; ++tick)
            {
                if (resync && measurement.drift.TakeSurplus())
                {
                    ++result.skipped;
                    continue;
                }
                const std::int64_t timeline{tick * period};
                const auto due{static_cast<std::int64_t>(std::llround(timeline / (1U + ppm * 1e-6)))};
                slot = std::max(slot + 1, (due + period - 1) / period);
                const std::int64_t actual{slot * period};
                if (tick > 600)
                {
                    result.worst = std::max(result.worst, static_cast<double>(actual - due) / period);
                }
                const std::int64_t noise{tick % 31U == 0U ? -2 * period : tick % 7U == 0U ? period : 0};
                measurement.Submit(++id, epoch + due + noise, true, timeline);
                measurement.Observe(id, static_cast<std::uint32_t>(slot + 100U), true, true, epoch + actual);
            }
            return result;
        }};
    auto ahead{scanout(100, false)}, resynced{scanout(100, true)};
    Require(ahead.worst > 40, "a fast reference clock keeps adding scanout delay");
    Require((resynced.worst < 1.5) && (resynced.skipped >= 40U) && (resynced.skipped <= 44U),
            "latency drift leaves out exactly the surplus ticks");
    const auto steady{scanout(0, true)}, behind{scanout(-100, true)};
    Require(!steady.skipped && !behind.skipped, "noise and a slow clock leave every tick in place");
    std::printf("PASS reference clock 100 ppm fast: delay %.1f refreshes uncorrected, %.1f with %llu ticks left out\n",
                ahead.worst,
                resynced.worst,
                static_cast<unsigned long long>(resynced.skipped));

    // Refresh-locked ticks, one per refresh, with feedback five pictures late.
    // Now and then the display holds a picture one refresh longer.
    struct Locked
    {
        unsigned leftOut{0U}, holds{0U};
        std::int64_t last{0U}, worst{0U};
    };

    const auto locked{[&](const int seconds,
                          const int holdEvery,
                          const int initial,
                          const int pathFrom,
                          const bool spikes,
                          const bool drain)
                      {
                          PresentationMeasurement measurement;
                          measurement.Period(period);
                          Locked out;
                          std::deque<std::pair<std::uint32_t, std::int64_t>> feedback;
                          std::int64_t shown{initial};
                          std::uint32_t id{0U};
                          for (std::int64_t tick{1U}; tick <= 120LL * seconds; ++tick)
                          {
                              if (holdEvery && (tick % (120LL * holdEvery) == 0))
                              {
                                  ++shown;
                                  ++out.holds;
                              }
                              if (drain && measurement.delay.TakeSurplus())
                              {
                                  ++out.leftOut;
                                  continue;
                              }
                              shown = std::max(shown + 1, tick);
                              out.last = shown - tick;
                              out.worst = std::max(out.worst, out.last);
                              const std::int64_t path{pathFrom && (tick > 120LL * pathFrom) ? 1U : 0U};
                              const std::int64_t spike{spikes && (tick % 5U == 0U) ? 1U : 0U};
                              const std::int64_t due{epoch + tick * period};
                              measurement.Submit(++id, due, true, tick * period, due);
                              feedback.push_back({id, shown + path + spike});
                              if (feedback.size() > 5)
                              {
                                  const auto [seen, refresh]{feedback.front()};
                                  feedback.pop_front();
                                  measurement.Observe(seen,
                                                      static_cast<std::uint32_t>(refresh + 100U),
                                                      true,
                                                      true,
                                                      epoch + refresh * period + period / 20U);
                              }
                          }
                          return out;
                      }};
    auto stuck{locked(610, 60, 0, 0, false, false)}, drained{locked(610, 60, 0, 0, false, true)};
    Require(stuck.last == 10, "every picture held longer deepens an undrained queue for good");
    Require((drained.leftOut == drained.holds) && (drained.worst == 1U) && (drained.last == 0U),
            "one tick left out takes back each picture held longer");
    const auto quick{locked(64, 2, 0, 0, false, true)};
    Require((quick.leftOut >= quick.holds - 1U) && (quick.worst <= 1U), "a hold right after a drain is taken back too");
    auto deep{locked(60, 0, 4, 0, false, true)};
    Require((deep.leftOut == 4U) && (deep.last == 0U), "a queue already deep at the start is emptied");
    const auto longer{locked(600, 0, 0, 60, false, true)};
    Require(longer.leftOut == 2U, "a lasting longer output path costs two ticks, then is accepted");
    const auto noisy{locked(600, 0, 0, 0, true, true)};
    Require(!noisy.leftOut, "single late pictures leave every tick in place");
    std::printf(
        "PASS pictures held longer by the display: %lld refreshes behind undrained, %lld with %u ticks left out\n",
        static_cast<long long>(stuck.last),
        static_cast<long long>(drained.last),
        drained.leftOut);
}
