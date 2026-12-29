// Blu-ray playlist clip times: synthetic .mpls files, no disc image.

#include "DolbyVision/BlurayPlaylist.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

static void Put16(std::vector<std::uint8_t>& data, const unsigned value)
{
    data.push_back(static_cast<std::uint8_t>(value >> 8U));
    data.push_back(static_cast<std::uint8_t>(value));
}

static void Put32(std::vector<std::uint8_t>& data, const std::uint32_t value)
{
    Put16(data, value >> 16U);
    Put16(data, value & 0xFFFFU);
}

static void WriteBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& data)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

using PlaylistItem = std::pair<std::string, std::pair<std::uint32_t, std::uint32_t>>;

[[nodiscard]] static std::vector<std::uint8_t> Playlist(const std::vector<PlaylistItem>& items)
{
    std::vector<std::uint8_t> data{'M', 'P', 'L', 'S', '0', '2', '0', '0'};
    Put32(data, 20U);
    data.resize(20U);
    Put32(data, 0U);
    Put16(data, 0U);
    Put16(data, static_cast<unsigned>(items.size()));
    Put16(data, 0U);
    for (const auto& item : items)
    {
        Put16(data, 20U);
        for (std::size_t i{0U}; i < 5U; ++i)
        {
            data.push_back(static_cast<std::uint8_t>(item.first[i]));
        }
        data.resize(data.size() + 7U);
        Put32(data, item.second.first);
        Put32(data, item.second.second);
    }
    return data;
}

int main()
{
    const auto root{std::filesystem::temp_directory_path() /
                    ("FrankyBlurayPlaylist_" + std::to_string(::GetCurrentProcessId()))};
    const auto playlistDir{root / L"BDMV" / L"PLAYLIST"};
    const auto streamDir{root / L"BDMV" / L"STREAM"};
    std::filesystem::create_directories(playlistDir);
    std::filesystem::create_directories(streamDir);
    std::ofstream(streamDir / L"00001.m2ts", std::ios::binary) << "clip1";
    std::ofstream(streamDir / L"00002.m2ts", std::ios::binary) << "clip2";

    const auto good{playlistDir / L"00001.mpls"};
    WriteBytes(good, Playlist({{"00001", {0U, 45000U}}, {"00002", {90000U, 180000U}}}));
    const auto clips{ReadBlurayPlaylist(good.wstring())};
    Require(clips.size() == 2U, "two play items");
    Require(clips[0].path.find(L"00001.m2ts") != std::wstring::npos, "first clip path");
    Require(clips[1].path.find(L"00002.m2ts") != std::wstring::npos, "second clip path");
    Require((clips[0].in == 0) && (clips[0].duration == 10000000) && (clips[0].start == 0), "first clip is one second");
    Require((clips[1].in == 20000000) && (clips[1].duration == 20000000) && (clips[1].start == 10000000),
            "second clip starts after the first");

    Require(IsBlurayPlaylist(L"C:\\Disc\\BDMV\\PLAYLIST\\00001.MPLS"), "playlist extension ignores case");
    Require(!IsBlurayPlaylist(L"C:\\Film.mkv") && ReadBlurayPlaylist(L"C:\\Film.mkv").empty(),
            "a film is not a playlist");

    auto badHeader{Playlist({{"00001", {0U, 45000U}}})};
    badHeader[0] = 'X';
    const auto badPath{playlistDir / L"bad.mpls"};
    WriteBytes(badPath, badHeader);
    Require(ReadBlurayPlaylist(badPath.wstring()).empty(), "bad MPLS header");

    auto truncated{Playlist({{"00001", {0U, 45000U}}})};
    truncated.resize(truncated.size() - 4U);
    const auto shortPath{playlistDir / L"short.mpls"};
    WriteBytes(shortPath, truncated);
    Require(ReadBlurayPlaylist(shortPath.wstring()).empty(), "truncated play item");

    const auto missing{playlistDir / L"missing.mpls"};
    WriteBytes(missing, Playlist({{"00003", {0U, 45000U}}}));
    Require(ReadBlurayPlaylist(missing.wstring()).empty(), "missing clip");

    const auto backwards{playlistDir / L"backwards.mpls"};
    WriteBytes(backwards, Playlist({{"00001", {45000U, 45000U}}}));
    Require(ReadBlurayPlaylist(backwards.wstring()).empty(), "OUT not after IN");

    std::filesystem::remove_all(root);
    std::puts("PASS Blu-ray playlist: clip IN/OUT, title start times, missing clip, bad header, truncated item");
    return 0;
}
