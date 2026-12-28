#pragma once

#include "Settings/ShaderCatalog.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

[[nodiscard]] inline std::string ReadUserShaderFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
    {
        return {};
    }
    const auto size{file.tellg()};
    // RAVU Zoom AR R3 embeds a 5 MB weight table.
    if ((size <= 0) || (size > 16 * 1024 * 1024))
    {
        return {};
    }
    std::string source(static_cast<std::size_t>(size), '\0');
    file.seekg(0);
    if (!file.read(source.data(), size))
    {
        return {};
    }
    return source;
}

[[nodiscard]] inline std::string LoadUserShaderSource(const int id)
{
    if ((id < 0) || (id >= ShaderCount) || !ShaderListed(id))
    {
        return {};
    }
    const auto& info{ShaderCatalog[id]};
    if (info.parts)
    {
        // A chain from a package runs as one shader, its files in order.
        std::string joined;
        for (const auto& part : *info.parts)
        {
            const auto source{ReadUserShaderFile(part)};
            if (source.empty())
            {
                return {};
            }
            joined += source + "\n";
        }
        return joined;
    }
    HMODULE module{nullptr};
    if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCWSTR>(&LoadUserShaderSource),
                              &module))
    {
        return {};
    }
    std::array<wchar_t, 32768U> path{};
    const DWORD count{::GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()))};
    if ((!count) || (count >= path.size()))
    {
        return {};
    }
    return ReadUserShaderFile(std::filesystem::path(path.data()).parent_path() / L"shaders" / L"PlayKit" / info.file);
}

struct ShaderFileTraits
{
    int stage{ShaderStageUnknown};
    bool scales{false};
    // The //!DESC names of its passes; libplacebo reports a pass by this name.
    std::vector<std::string> passes;
    // Passes that bring the chroma to luma size (no chroma scaler then).
    std::vector<std::string> chromaPasses;
};

[[nodiscard]] inline std::vector<std::string> ShaderPassNamesOfSource(const std::string_view source)
{
    std::vector<std::string> names;
    for (std::size_t at{source.find("//!DESC")}; at != std::string_view::npos; at = source.find("//!DESC", at + 7U))
    {
        auto line{source.substr(at + 7U, source.find('\n', at) - at - 7U)};
        const auto first{line.find_first_not_of(" \t\r")};
        if (first == std::string_view::npos)
        {
            continue;
        }
        line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
        if (std::find(names.begin(), names.end(), line) == names.end())
        {
            names.emplace_back(line);
        }
    }
    return names;
}

// A shader's stage and whether it scales, read from its file once
// (Settings/ShaderCatalog.h).
[[nodiscard]] inline ShaderFileTraits ShaderTraits(const int id)
{
    if ((id < 0) || (id >= ShaderCount) || !ShaderListed(id))
    {
        return {};
    }
    const auto& info{ShaderCatalog[id]};
    std::wstring key{std::to_wstring(id) + L"|" + info.label};
    if (info.parts)
    {
        for (const auto& part : *info.parts)
        {
            key += L"|" + part;
        }
    }
    static std::mutex lock;
    static std::map<std::wstring, ShaderFileTraits> known;
    {
        std::lock_guard guard(lock);
        if (const auto found{known.find(key)}; found != known.end())
        {
            return found->second;
        }
    }
    const auto source{LoadUserShaderSource(id)};
    const ShaderFileTraits traits{ShaderStageOfSource(source),
                                  ShaderScalesOfSource(source),
                                  ShaderPassNamesOfSource(source),
                                  ShaderChromaPassesOfSource(source)};
    std::lock_guard guard(lock);
    known[key] = traits;
    return traits;
}

[[nodiscard]] inline int ShaderStage(const int id)
{
    return ShaderTraits(id).stage;
}

// Whether Automatic Order places this shader. A custom shader takes part only
// when its file clearly scales; its purpose is not guessed from names.
[[nodiscard]] inline bool ShaderAutoSorted(const int id)
{
    return (id >= 0) && ((id < ShaderBuiltinCount) || ShaderTraits(id).scales);
}

// The automatic order of the switched-on shaders, given in stored order:
// sorted ones by key (stage, then cleanup, scaling, sharpening), ties in
// stored order; the others keep their positions in the chain.
template <class Key, class Sorted>
[[nodiscard]] std::vector<int> AutomaticShaderChain(std::vector<int> active, const Key key, const Sorted sorted)
{
    std::vector<int> moving;
    for (const int id : active)
    {
        if (sorted(id))
        {
            moving.push_back(id);
        }
    }
    std::stable_sort(moving.begin(), moving.end(), [&](const int a, const int b) { return key(a) < key(b); });
    std::size_t next{0U};
    for (auto& id : active)
    {
        if (sorted(id))
        {
            id = moving[next++];
        }
    }
    return active;
}

// The order the shaders run in. Switched-off shaders keep their places, so
// their files are not read.
[[nodiscard]] inline std::vector<int> ShaderChainOrder(const UserShaderSettings& s, const bool automatic)
{
    std::vector<int> order(std::begin(s.order), std::end(s.order));
    if (!automatic)
    {
        return order;
    }
    std::vector<std::size_t> places;
    std::vector<int> active;
    for (std::size_t i{0U}; i < order.size(); ++i)
    {
        if (s.shaders[order[i]].enabled && ShaderListed(order[i]))
        {
            places.push_back(i);
            active.push_back(order[i]);
        }
    }
    active = AutomaticShaderChain(
        active, [](const int id) { return std::pair{ShaderStage(id), ShaderRole(id)}; }, ShaderAutoSorted);
    for (std::size_t i{0U}; i < places.size(); ++i)
    {
        order[places[i]] = active[i];
    }
    return order;
}
