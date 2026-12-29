// Enhancement-layer RPU NAL extraction from length-prefixed and Annex B access units.

#include "DolbyVision/EnhancementReader.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <vector>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

// HEVC NAL type 62 is the Dolby Vision RPU; type 1 is a coded slice.
static constexpr std::array<std::uint8_t, 4U> RpuNal{0x7c, 0x01, 0xaa, 0xbb};
static constexpr std::array<std::uint8_t, 3U> SliceNal{0x02, 0x01, 0xcc};

int main()
{
    const std::array<std::uint8_t, 11U> annex{0x00, 0x00, 0x00, 0x01, 0x02, 0x01, 0xcc, 0x00, 0x00, 0x01, 0x7c};
    std::vector<std::uint8_t> packet(annex.begin(), annex.end());
    packet.insert(packet.end(), RpuNal.begin() + 1, RpuNal.end());
    const auto fromAnnex{EnhancementReader::Rpu(packet.data(), packet.size(), 0)};
    Require(fromAnnex == std::vector<std::uint8_t>(RpuNal.begin(), RpuNal.end()), "Annex B RPU");

    std::vector<std::uint8_t> lengthPrefixed{0x00, 0x00, 0x00, 0x03};
    lengthPrefixed.insert(lengthPrefixed.end(), SliceNal.begin(), SliceNal.end());
    lengthPrefixed.insert(lengthPrefixed.end(), {0x00, 0x00, 0x00, 0x04});
    lengthPrefixed.insert(lengthPrefixed.end(), RpuNal.begin(), RpuNal.end());
    const auto fromLength{EnhancementReader::Rpu(lengthPrefixed.data(), lengthPrefixed.size(), 4)};
    Require(fromLength == std::vector<std::uint8_t>(RpuNal.begin(), RpuNal.end()), "length-prefixed RPU");

    const std::array<std::uint8_t, 6U> sliceOnly{0x00, 0x00, 0x01, 0x02, 0x01, 0xcc};
    Require(EnhancementReader::Rpu(sliceOnly.data(), sliceOnly.size(), 0).empty(), "a slice is not an RPU");

    bool duplicate{false};
    try
    {
        std::vector<std::uint8_t> twice{0x00, 0x00, 0x01};
        twice.insert(twice.end(), RpuNal.begin(), RpuNal.end());
        twice.insert(twice.end(), {0x00, 0x00, 0x01});
        twice.insert(twice.end(), RpuNal.begin(), RpuNal.end());
        static_cast<void>(EnhancementReader::Rpu(twice.data(), twice.size(), 0));
    }
    catch (const std::runtime_error&)
    {
        duplicate = true;
    }
    Require(duplicate, "two RPUs in one access unit");

    bool truncated{false};
    try
    {
        const std::array<std::uint8_t, 5U> shortNal{0x00, 0x00, 0x00, 0x08, 0x7c};
        static_cast<void>(EnhancementReader::Rpu(shortNal.data(), shortNal.size(), 4));
    }
    catch (const std::runtime_error&)
    {
        truncated = true;
    }
    Require(truncated, "truncated length-prefixed NAL");

    std::puts("PASS enhancement RPU: Annex B, length prefix, slice ignored, duplicate and truncated rejected");
    return 0;
}
