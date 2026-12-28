#pragma once
// What the settings window shows beside its name: the version of a stable
// release, or the build of a Nightly or test build (Tools/build_label.py).
#if __has_include("BuildLabel.h")
#include "BuildLabel.h"
#endif

#ifdef _WIN32
#include <Windows.h>
#endif

#include <array>
#include <string>
#include <vector>
#ifndef FRANKY_BUILD_LABEL
#define FRANKY_BUILD_LABEL L""
#endif
#pragma comment(lib, "version.lib")

extern "C" IMAGE_DOS_HEADER __ImageBase;

// "1.2.1" from the version resource of this module; empty without one.
[[nodiscard]] inline std::wstring ModuleVersion()
{
    std::array<wchar_t, MAX_PATH> path{};
    const DWORD length{
        ::GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), path.data(), static_cast<DWORD>(path.size()))};
    if (!length || (length >= path.size()))
    {
        return {};
    }
    DWORD handle{0U};
    const DWORD size{::GetFileVersionInfoSizeW(path.data(), &handle)};
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* info{nullptr};
    UINT infoSize{0U};
    if (!size || !::GetFileVersionInfoW(path.data(), 0U, size, data.data()) ||
        (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &infoSize)) || !info)
    {
        return {};
    }
    auto version{std::to_wstring(HIWORD(info->dwFileVersionMS)) + L"." +
                 std::to_wstring(LOWORD(info->dwFileVersionMS)) + L"." +
                 std::to_wstring(HIWORD(info->dwFileVersionLS))};
    if (LOWORD(info->dwFileVersionLS))
    {
        version += L"." + std::to_wstring(LOWORD(info->dwFileVersionLS));
    }
    return version;
}

[[nodiscard]] inline const std::wstring& BuildLabel()
{
    // Built at run time: MSVC 14.51 turned the same choice written as one
    // constant expression into an empty text.
    static const std::wstring label{[]
                                    {
                                        std::wstring text{FRANKY_BUILD_LABEL};
                                        return text.empty() ? ModuleVersion() : text;
                                    }()};
    return label;
}
