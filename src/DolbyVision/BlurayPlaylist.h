#pragma once

// A Blu-ray playlist (BDMV\PLAYLIST\*.mpls) lists the clips a title plays.
// Players present the title as one timeline: each play item continues where
// the previous one ended, starting from its clip's IN time.

#include "EnhancementReader.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

struct BlurayClip
{
    std::wstring path;        // BDMV\STREAM\<clip>.m2ts
    LONGLONG in{0}, start{0}; // clip IN time and title position, 100 ns
    LONGLONG duration{0};     // OUT minus IN, 100 ns
};

[[nodiscard]] inline bool IsBlurayPlaylist(const std::wstring& path)
{
    return (path.size() > 5) && !::_wcsicmp(path.c_str() + path.size() - 5, L".mpls");
}

// Reads the play items of an .mpls playlist. Empty for anything that is not a
// readable playlist whose clips exist. Only the first angle of multi-angle
// items is used.
[[nodiscard]] inline std::vector<BlurayClip> ReadBlurayPlaylist(const std::wstring& path)
{
    std::vector<BlurayClip> clips;
    if (!IsBlurayPlaylist(path))
    {
        return clips;
    }
    std::ifstream file(path, std::ios::binary);
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const auto u16{[&](const std::size_t at)
                   { return at + 2U <= data.size() ? static_cast<unsigned>(data[at] << 8U | data[at + 1U]) : 0U; }};
    const auto u32{[&](const std::size_t at)
                   { return at + 4U <= data.size() ? static_cast<std::uint32_t>(u16(at)) << 16U | u16(at + 2U) : 0U; }};
    if ((data.size() < 20U) || std::memcmp(data.data(), "MPLS", 4U))
    {
        return clips;
    }
    const std::size_t list{u32(8U)};
    const unsigned items{u16(list + 6U)};
    // The playlist sits in BDMV\PLAYLIST; its clips in BDMV\STREAM.
    const auto folder{path.substr(0, path.find_last_of(L"\\/") + 1) + L"..\\STREAM\\"};
    LONGLONG position{0};
    for (std::size_t at{list + 10U}, item{0U}; item < items; ++item)
    {
        const unsigned length{u16(at)};
        if ((length < 20U) || (at + 2U + length > data.size()))
        {
            return {};
        }
        const std::uint8_t* const name{data.data() + at + 2U};
        BlurayClip clip;
        clip.path = folder + std::wstring(name, name + 5U) + L".m2ts";
        // IN and OUT count the 45 kHz clock.
        const LONGLONG in{u32(at + 2U + 12U)}, out{u32(at + 2U + 16U)};
        if ((out <= in) || (::GetFileAttributesW(clip.path.c_str()) == INVALID_FILE_ATTRIBUTES))
        {
            return {};
        }
        clip.in = in * 10000000 / 45000;
        clip.duration = (out - in) * 10000000 / 45000;
        clip.start = position;
        position += clip.duration;
        clips.push_back(std::move(clip));
        at += 2U + length;
    }
    return clips;
}

// Enhancement layer for a whole title: a single file, or the clip of a Blu-ray
// playlist that covers the requested title time.
class TitleEnhancementReader
{
    std::vector<BlurayClip> clips;
    ID3D11Device* device;
    const std::atomic<bool>* cancelled;
    std::unique_ptr<EnhancementReader> reader;
    std::size_t current{SIZE_MAX};

    [[nodiscard]] static std::string Utf8(const std::wstring& text)
    {
        const int size{::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr)};
        std::string result(size, '\0');
        ::WideCharToMultiByte(CP_UTF8, 0U, text.c_str(), -1, result.data(), size, nullptr, nullptr);
        return result;
    }

  public:
    TitleEnhancementReader(const std::wstring& path,
                           ID3D11Device* const decoderDevice,
                           const std::atomic<bool>* const cancel)
        : device(decoderDevice), cancelled(cancel)
    {
        clips = ReadBlurayPlaylist(path);
        if (clips.empty())
        {
            // One file: its own stream start is time zero.
            reader = std::make_unique<EnhancementReader>(Utf8(path).c_str(), device, cancelled);
            current = 0U;
        }
    }

    [[nodiscard]] AVFrame* ForTime(const LONGLONG target)
    {
        if (clips.empty())
        {
            return reader->ForTime(target);
        }
        std::size_t index{0U};
        while ((index + 1U < clips.size()) && (target >= clips[index + 1U].start))
        {
            ++index;
        }
        if (index != current)
        {
            reader.reset();
            reader = std::make_unique<EnhancementReader>(
                Utf8(clips[index].path).c_str(), device, cancelled, clips[index].in);
            current = index;
        }
        return reader->ForTime(target - clips[index].start);
    }
};
