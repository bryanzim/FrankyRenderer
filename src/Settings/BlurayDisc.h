#pragma once
// Recognises a Blu-ray by its content, so a profile can belong to one ISO:
// mounted ISOs all share a drive letter and may have been renamed.

#include "Settings/DisplayProfiles.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace BlurayDisc
{
// id: 64 hex digits, empty = no Blu-ray. name: the volume's label.
struct Disc
{
    std::wstring id, name;
};

// The BDMV folder a playing file belongs to, with a trailing separator.
[[nodiscard]] inline std::wstring Folder(std::wstring file)
{
    std::replace(file.begin(), file.end(), L'/', L'\\');
    auto upper{file};
    ::CharUpperBuffW(upper.data(), static_cast<DWORD>(upper.size()));
    const auto at{upper.rfind(L"\\BDMV\\")};
    return at == std::wstring::npos ? L"" : file.substr(0, at + 6);
}

// The label of a mounted ISO or disc, else the name of the folder copied to.
[[nodiscard]] inline std::wstring Name(const std::wstring& bdmv)
{
    const auto root{std::filesystem::path(bdmv).parent_path().parent_path()};
    std::wstring name{root.filename().wstring()};
    if (name.empty())
    {
        std::array<wchar_t, MAX_PATH + 1U> label{};
        ::GetVolumeInformationW(root.root_path().c_str(),
                                label.data(),
                                static_cast<DWORD>(label.size()),
                                nullptr,
                                nullptr,
                                nullptr,
                                nullptr,
                                0);
        name = label.data();
    }
    // Both characters separate entries in the stored list.
    std::replace_if(name.begin(), name.end(), [](const wchar_t c) { return (c == L';') || (c == L'|'); }, L' ');
    name.erase(0, name.find_first_not_of(L' '));
    name.erase(name.find_last_not_of(L' ') + 1);
    return name.empty() ? L"Blu-ray" : name;
}

// The index files' content plus name and size of every playlist and stream.
// The exact stream sizes tell discs of one series apart, and no large file is
// read.
[[nodiscard]] inline Disc Identify(const std::wstring& file)
{
    const auto bdmv{Folder(file)};
    if (bdmv.empty())
    {
        return {};
    }
    try
    {
        std::wstring identity;
        for (auto* const name : {L"index.bdmv", L"MovieObject.bdmv"})
        {
            std::ifstream in(bdmv + name, std::ios::binary);
            if (!in)
            {
                return {};
            }
            std::string data(4 << 20, '\0');
            in.read(data.data(), std::streamsize(data.size()));
            data.resize(static_cast<std::size_t>(in.gcount()));
            identity.append(data.begin(), data.end());
            identity += L'\n';
        }
        std::vector<std::wstring> files;
        for (const auto* folder : {L"PLAYLIST", L"STREAM"})
        {
            for (const auto& entry : std::filesystem::directory_iterator(bdmv + folder))
            {
                auto name{entry.path().filename().wstring()};
                ::CharUpperBuffW(name.data(), static_cast<DWORD>(name.size()));
                if (name.ends_with(L".MPLS") || name.ends_with(L".M2TS"))
                {
                    files.push_back(name + L" " + std::to_wstring(entry.file_size()) + L"\n");
                }
            }
        }
        if (files.empty())
        {
            return {};
        }
        std::sort(files.begin(), files.end());
        for (const auto& entry : files)
        {
            identity += entry;
        }
        const auto id{DisplayProfiles::Hash(identity)};
        return id.empty() ? Disc{} : Disc{id, Name(bdmv)};
    }
    catch (std::exception&)
    {
        return {}; // ejected, or not a complete Blu-ray
    }
}
} // namespace BlurayDisc
