// Field order from the picture (GitHub issue 53): comb measurement and votes.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Renderer/FieldOrderAnalysis.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace
{
constexpr int W{160}, H{120};

// A picture whose content moves `speed` pixels per field to the right, with
// vertical detail, as 8-bit RGBA. Rows of field `parity` are taken at `time`.
void Fill(std::vector<std::uint8_t>& frame, const int parity, const double time, const double speed)
{
    for (int y{parity}; y < H; y += 2)
    {
        for (int x{0}; x < W; ++x)
        {
            const double u{x - time * speed};
            const double value{128 + 60 * std::sin(u * .35) + 40 * std::sin(y * .5 + u * .05)};
            for (int c{0}; c < 4; ++c)
            {
                frame[(y * W + x) * 4U + c] = static_cast<std::uint8_t>(std::lround(std::clamp(value, 0., 255.)));
            }
        }
    }
}

// Frames of interlaced video: frame n shows its first field at time 2n and the
// other at 2n+1.
[[nodiscard]] std::vector<std::vector<std::uint8_t>> Video(const bool topFirst, const double speed, const int frames)
{
    std::vector<std::vector<std::uint8_t>> video(frames, std::vector<std::uint8_t>(W * H * 4U));
    for (int n{0}; n < frames; ++n)
    {
        Fill(video[n], topFirst ? 0U : 1U, 2U * n, speed);
        Fill(video[n], topFirst ? 1U : 0U, 2U * n + 1U, speed);
    }
    return video;
}

[[nodiscard]] int Decide(const std::vector<std::vector<std::uint8_t>>& video)
{
    FieldOrderVotes votes;
    for (std::size_t n{0U}; n + 1U < video.size(); ++n)
    {
        votes.Observe(FieldComb(video[n].data(), video[n + 1U].data(), W, H, W * 4U, 4U, 1U),
                      FieldComb(video[n + 1U].data(), video[n].data(), W, H, W * 4U, 4U, 1U));
    }
    return votes.decided;
}

[[nodiscard]] bool Check(const bool ok, const char* const text)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", text);
    return ok;
}
} // namespace

int main()
{
    bool ok{true};
    ok &= Check(Decide(Video(true, 2, 20)) == 1, "moving top field first video is detected as top field first");
    ok &= Check(Decide(Video(false, 2, 20)) == 2, "moving bottom field first video is detected as bottom field first");
    ok &= Check(Decide(Video(true, 0, 30)) == 0, "a still picture decides nothing");
    ok &= Check(Decide(Video(true, 2, 3)) == 0, "two frame pairs decide nothing");
    ok &= Check(Decide(Video(false, 2, 4)) == 2, "three unanimous frame pairs decide at once");
    {
        // A dissenting pair among the first ones: the majority rule applies.
        FieldOrderVotes votes;
        votes.Observe(1, 2);
        votes.Observe(2, 1);
        for (int i{0}; i < 10; ++i)
        {
            votes.Observe(1, 2);
        }
        ok &= Check(votes.decided == 0, "a dissenting early pair prevents the quick decision");
        votes.Observe(1, 2);
        votes.Observe(1, 2);
        ok &= Check(votes.decided == 1, "then twelve of sixteen pairs decide");
    }
    {
        // Once decided, a few contrary pairs do not switch.
        FieldOrderVotes votes;
        for (int i{0}; i < 16; ++i)
        {
            votes.Observe(1, 2);
        }
        for (int i{0}; i < 6; ++i)
        {
            votes.Observe(2, 1);
        }
        ok &= Check(votes.decided == 1, "a few contrary pairs do not switch a decided order");
    }
    {
        // A change of order (another channel) is followed once enough pairs agree.
        FieldOrderVotes votes;
        auto top{Video(true, 2, 20)}, bottom{Video(false, 2, 20)};
        for (auto* const video : {&top, &bottom})
        {
            for (std::size_t n{0U}; n + 1U < video->size(); ++n)
            {
                votes.Observe(FieldComb((*video)[n].data(), (*video)[n + 1U].data(), W, H, W * 4U, 4U, 1U),
                              FieldComb((*video)[n + 1U].data(), (*video)[n].data(), W, H, W * 4U, 4U, 1U));
            }
        }
        ok &= Check(votes.decided == 2, "a later change of field order is followed");
    }
    {
        // Noise around a still picture: no clear difference, no vote.
        FieldOrderVotes votes;
        for (int i{0}; i < 40; ++i)
        {
            votes.Observe(5.0 + (i % 3) * .05, 5.0 + (i % 2) * .05);
        }
        ok &= Check(votes.decided == 0, "small differences do not vote");
        votes.Observe(NAN, 3);
        ok &= Check(votes.decided == 0, "invalid measurements are ignored");
    }
    return ok ? 0 : 1;
}
