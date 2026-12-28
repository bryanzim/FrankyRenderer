#pragma once

// Smooth Motion ticks follow the DirectShow reference clock, scanout follows
// the display. A slightly fast clock adds one surplus picture every few
// minutes; it waits in DXGI's queue and its delay persists. Track the scanout
// latency of timed presents (actual minus due) against its lowest level since
// the last restart. Within one refresh that is only the phase between both
// clocks: leaving out a tick there would just repeat a picture. A full
// refresh beyond it is a queued surplus picture; then one tick is left out.
// A slow clock needs nothing: scanout repeats and the level follows it down.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <utility>

class ClockDrift
{
    double reference{0}, smoothed{0};
    unsigned seeded{0U}, outliers{0U};
    bool surplus{false};

  public:
    static constexpr unsigned Seed{60U};

    void Reset()
    {
        seeded = outliers = 0U;
        surplus = false;
    }

    // latency and period in the same clock units.
    void Observe(const double latency, const double period)
    {
        if (!std::isfinite(latency) || (!(period > 0)))
        {
            return;
        }
        if (seeded < Seed)
        {
            smoothed = seeded ? smoothed + (latency - smoothed) / (seeded + 1U) : latency;
            if (++seeded == Seed)
            {
                reference = smoothed;
            }
            return;
        }
        // Clock conversion noise and isolated stalls are not drift; a lasting
        // jump (new output path) re-establishes the level.
        if (std::abs(latency - smoothed) > 2 * period)
        {
            if (++outliers > Seed)
            {
                Reset();
            }
            return;
        }
        outliers = 0;
        smoothed += (latency - smoothed) * .02;
        reference = std::min(reference, smoothed);
        if (smoothed > reference + period * 1.25)
        {
            surplus = true;
            smoothed -= period;
        }
    }

    [[nodiscard]] bool TakeSurplus()
    {
        return std::exchange(surplus, false);
    }
};

// Refresh-locked ticks name the refresh they belong on. When the display holds
// a picture one refresh longer, every later one waits in the queue for good,
// until presents block. The lowest delay of a window is that standing delay;
// single late pictures do not count. One tick left out takes one refresh away.
// If two in a row do not help, the output path itself is that much longer.
class ScanoutDelay
{
    double lowest{0}, level{0}, before{0}, accepted{0};
    unsigned samples{0U}, ignore{0U}, failed{0U};
    bool surplus{false}, checking{false};

  public:
    static constexpr unsigned Window{60U}, InFlight{30U};

    // A new stream or queue; the accepted length of the output path stays.
    void Reset()
    {
        samples = ignore = failed = 0U;
        surplus = checking = false;
        level = 0;
    }

    // refreshes: how many refreshes after its own a picture was scanned out.
    void Observe(const double refreshes)
    {
        if (!std::isfinite(refreshes) || surplus)
        {
            return;
        }
        if (ignore)
        {
            --ignore;
            return;
        }
        lowest = samples ? std::min(lowest, refreshes) : refreshes;
        if (++samples < Window)
        {
            return;
        }
        samples = 0U;
        level = lowest;
        if (std::exchange(checking, false))
        {
            failed = level > before - .5 ? failed + 1 : 0;
            if (failed >= 2)
            {
                accepted = level;
                failed = 0;
            }
        }
        // Earlier than planned (a lead still filling the queue) is no level.
        accepted = std::max(0., std::min(accepted, level));
        surplus = level > accepted + .6;
    }

    [[nodiscard]] bool TakeSurplus()
    {
        if (!surplus)
        {
            return false;
        }
        surplus = false;
        checking = true;
        before = level;
        ignore = InFlight;
        return true;
    }

    [[nodiscard]] double Level() const
    {
        return level;
    }

    [[nodiscard]] double Accepted() const
    {
        return accepted;
    }
};

// DXGI feedback is delayed. These are acknowledged presentation IDs, not a
// physical driver queue. No clock, sleep, flush or scheduling calls live here.
class PresentationMeasurement
{
    struct Ticket
    {
        std::uint32_t id;
        std::int64_t due;
        std::int64_t timeline;
        bool timed;
        std::int64_t planned; // the refresh of a refresh-locked tick, or 0
    };

    std::deque<Ticket> tickets;
    std::uint32_t submitted{0U}, observed{0U}, anchorRefresh{0U};
    std::int64_t anchorDue{0U};
    double period{0};
    bool anchored{false}, haveLatency{false};
    double baselineLatency{0};

  public:
    std::uint64_t confirmed{0U}, repeatedRefreshes{0U}, glitches{0U}, resets{0U}, submissions{0U};
    bool feedback{false}, timing{false}, haveCounters{false};
    std::uint32_t pending{0U};
    ClockDrift drift;
    ScanoutDelay delay;

    void Reset(const bool counters = true, const bool keepLatency = false)
    {
        tickets.clear();
        drift.Reset();
        delay.Reset();
        submitted = observed = 0U;
        anchored = feedback = timing = false;
        pending = 0U;
        if (!keepLatency || counters)
        {
            haveLatency = false;
        }
        if (counters)
        {
            confirmed = repeatedRefreshes = glitches = resets = submissions = 0U;
            haveCounters = false;
        }
    }

    void Disjoint()
    {
        tickets.clear();
        drift.Reset();
        delay.Reset();
        anchored = feedback = timing = haveLatency = false;
        pending = 0U;
        observed = 0;
        ++resets;
    }

    void Unavailable()
    {
        anchored = feedback = timing = false;
    }

    void Period(const double next)
    {
        if (!std::isfinite(next) || (next <= 0))
        {
            period = 0;
            anchored = timing = false;
            return;
        }
        if (period && (std::abs(next / period - 1) > .001))
        {
            Disjoint();
        }
        period = next;
    }

    void Submit(const std::uint32_t id, const std::int64_t due, const bool timed)
    {
        Submit(id, due, timed, due);
    }

    void Submit(const std::uint32_t id,
                const std::int64_t due,
                const bool timed,
                const std::int64_t timeline,
                const std::int64_t planned = 0U)
    {
        if (!id || (id == submitted))
        {
            return;
        }
        if (id < submitted)
        {
            Disjoint();
        }
        submitted = id;
        ++submissions;
        tickets.push_back({id, due, timeline, timed && (due > 0), planned});
        if (tickets.size() > 512)
        {
            tickets.pop_front();
            anchored = timing = false;
        }
    }

    void Observe(const std::uint32_t id,
                 const std::uint32_t refresh,
                 const bool valid,
                 const bool stableCadence = true,
                 const std::int64_t actualQpc = 0U)
    {
        if (!valid || !id || !refresh || (id > submitted))
        {
            Unavailable();
            return;
        }
        feedback = true;
        pending = submitted - id;
        if (id == observed)
        {
            return;
        }
        if (id < observed)
        {
            Disjoint();
            return;
        }
        observed = id;
        const auto ticket{std::find_if(tickets.begin(), tickets.end(), [&](auto& t) { return t.id == id; })};
        if (ticket == tickets.end())
        {
            anchored = timing = false;
            return;
        }
        auto current{*ticket};
        tickets.erase(tickets.begin(), std::next(ticket));
        if (!stableCadence)
        {
            anchored = timing = haveLatency = false;
            return;
        }
        if (!current.timed || (period <= 0))
        {
            anchored = timing = false;
            return;
        }
        ++confirmed;
        std::int64_t late{0U};
        bool assessed{false};
        if (anchored && (current.timeline > anchorDue) && (refresh >= anchorRefresh))
        {
            const auto planned{static_cast<std::int64_t>(anchorRefresh) +
                               static_cast<std::int64_t>(std::llround((current.timeline - anchorDue) / period))};
            late = static_cast<std::int64_t>(refresh) - planned;
            assessed = true;
            // One refresh of tolerance for phase quantization/compositor jitter.
            // Count extra refreshes only for >1-vsync lateness; ordinary 3:2,
            // 24->144 Hz holds, fields and Smooth Motion use their media timeline.
            // A fresh audio-clock/QPC conversion can jitter or run backwards;
            // that must not report a missed refresh in a continuous scanout.
        }
        else if (anchored)
        {
            anchored = false;
            timing = false;
        }
        const bool clocked{actualQpc > 0};
        const double latency{static_cast<double>(actualQpc) - current.due};
        if (clocked && current.planned)
        {
            delay.Observe(static_cast<double>(actualQpc - current.planned) / period);
        }
        else if (clocked)
        {
            delay.Reset();
            drift.Observe(latency, period);
        }
        // After seek/flush retain the established output latency, not the old
        // media timestamp/refresh anchor. This can assess the first returning
        // frame instead of blindly accepting any restart delay as a new normal.
        if (!anchored && haveLatency && clocked)
        {
            late = static_cast<std::int64_t>(std::llround((latency - baselineLatency) / period));
            assessed = true;
        }
        if (assessed)
        {
            timing = haveCounters = true;
            if (late > 1)
            {
                repeatedRefreshes += static_cast<std::uint64_t>(late);
                ++glitches;
                anchored = false;
            }
            // One refresh off is a picture on the other side of a refresh
            // boundary: plan the next pictures from it, so swinging back is
            // not counted as two refreshes late.
            else if (late != 0)
            {
                anchored = false;
            }
        }
        if (clocked && (!assessed || (late <= 1)))
        {
            baselineLatency =
                haveLatency && (!(assessed && (late < -1))) ? baselineLatency * .9 + latency * .1 : latency;
            haveLatency = true;
        }
        if (!anchored)
        {
            anchorDue = current.timeline;
            anchorRefresh = refresh;
            anchored = true;
        }
    }
};

// Smooth Motion ticks follow the DirectShow reference clock, scanout follows
// the display. When that clock runs slightly fast, one surplus picture
// accumulates every few minutes until DXGI's queue is full: Present blocks,
// rendering waits for a back buffer and DirectShow starts dropping frames.
// Pause drains it, so it only shows after long playback. Ordinary jitter
// briefly queues two deep; a drift backlog never drains on its own. Leave out
// one interpolated tick only after a full run of ticks without relief.
class PresentBacklog
{
    unsigned run{0U};

  public:
    static constexpr unsigned Ticks{120U};
    std::uint64_t skipped{0U};

    void Reset()
    {
        run = 0U;
    }

    // queued: presents submitted but not yet scanned out, before this one;
    // two or more for a lasting run of ticks is a backlog.
    bool Skip(const std::uint32_t queued)
    {
        if (queued < 2U)
        {
            run = 0U;
            return false;
        }
        if (++run < Ticks)
        {
            return false;
        }
        run = 0U;
        ++skipped;
        return true;
    }
};

// DirectShow restarts its raw drop counter at OnStartStreaming. Accumulate
// increments across those source epochs instead of losing the previous total.
// Frames left out on purpose because the video is faster than the display
// (120 fps on 60 Hz) are counted apart as skipped; they are no fault.
class DropMeasurement
{
    int previous{0};
    bool seen{false};

  public:
    std::uint64_t total{0U}, skipped{0U};

    void RestartSource()
    {
        seen = false;
    }

    void Reset()
    {
        total = skipped = 0U;
    }

    // value: the renderer's drop counter without the skipped frames.
    void Observe(const int value)
    {
        if (value < 0)
        {
            return;
        }
        total += (!seen || (value < previous)) ? static_cast<std::uint64_t>(value)
                                               : static_cast<std::uint64_t>(value - previous);
        previous = value;
        seen = true;
    }

    void Skip()
    {
        ++skipped;
    }
};

class DurationMeasurement
{
    std::deque<std::pair<std::uint64_t, double>> recent;

  public:
    std::uint64_t count{0U};
    double total{0}, last{0};

    void Reset()
    {
        recent.clear();
        count = 0U;
        total = last = 0U;
    }

    void Add(const std::uint64_t now, const double ms)
    {
        if (!std::isfinite(ms) || (ms < 0))
        {
            return;
        }
        last = ms;
        total += ms;
        ++count;
        recent.emplace_back(now, ms);
        while (!recent.empty() && ((now - recent.front().first > 5000U) || (recent.size() > 8192U)))
        {
            recent.pop_front();
        }
    }

    [[nodiscard]] double Average() const
    {
        return count ? total / count : 0U;
    }

    // The visible load follows current playback, rather than all frames since
    // playback started. Ignore stale samples even when playback is paused.
    [[nodiscard]] double RecentAverage(const std::uint64_t now) const
    {
        double sum{0};
        std::size_t samples{0U};
        for (const auto& sample : recent)
        {
            if (now - sample.first <= 5000U)
            {
                sum += sample.second;
                ++samples;
            }
        }
        return samples ? sum / samples : 0U;
    }

    [[nodiscard]] double Maximum(const std::uint64_t now) const
    {
        double value{0};
        for (const auto& s : recent)
        {
            if (now - s.first <= 5000U)
            {
                value = std::max(value, s.second);
            }
        }
        return value;
    }
};
