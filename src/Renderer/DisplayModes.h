#pragma once

// madVR-style display mode switching. The list names the modes a display may
// use, e.g. "2160p23, 2160p24, 2160p50, 2160p60" or just "23, 24, 60". Rates
// follow the Windows/madVR convention: 23 means 23.976 Hz, 24 means 24.000 Hz.

#include "Settings/DisplayProfiles.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <initializer_list>
#include <string>
#include <vector>

namespace DisplayModes
{
struct Mode
{
    int height{0}; // 0 keeps the current resolution
    int code{0};   // integer rate as Windows lists it
    double hz{0};  // exact rate

    [[nodiscard]] bool operator==(const Mode& o) const
    {
        return (height == o.height) && (code == o.code);
    }
};

// 23, 29, 47, 59, 119 ... stand for the NTSC rates just below 24, 30, 48, 60, 120.
[[nodiscard]] inline double RateOf(const int code)
{
    const int next{code + 1};
    return ((next % 24 == 0) || (next % 30 == 0)) ? next * 1000.0 / 1001.0 : static_cast<double>(code);
}

[[nodiscard]] inline std::wstring Name(const Mode& mode)
{
    return (mode.height ? std::to_wstring(mode.height) + L"p" : std::wstring()) + std::to_wstring(mode.code);
}

// Parses the list; false for any malformed entry. An empty list is valid.
inline bool Parse(const wchar_t* const text, std::vector<Mode>& out)
{
    out.clear();
    std::wstring token;
    const auto flush{[&]
                     {
                         if (token.empty())
                         {
                             return true;
                         }
                         Mode mode;
                         std::size_t at{0U};
                         const auto number{
                             [&](int& value)
                             {
                                 const std::size_t begin{at};
                                 value = 0;
                                 while ((at < token.size()) && std::iswdigit(token[at]) && (at - begin < 5U))
                                 {
                                     value = value * 10U + (token[at++] - L'0');
                                 }
                                 return at > begin;
                             }};
                         int first{0};
                         if (!number(first))
                         {
                             return false;
                         }
                         if ((at < token.size()) && ((token[at] == L'p') || (token[at] == L'P')))
                         {
                             ++at;
                             mode.height = first;
                             if (!number(mode.code))
                             {
                                 return false;
                             }
                         }
                         else
                         {
                             mode.code = first;
                         }
                         if ((at != token.size()) || (mode.height && ((mode.height < 240) || (mode.height > 4320))) ||
                             (mode.code < 23) || (mode.code > 240))
                         {
                             return false;
                         }
                         mode.hz = RateOf(mode.code);
                         if (std::find(out.begin(), out.end(), mode) == out.end())
                         {
                             out.push_back(mode);
                         }
                         token.clear();
                         return true;
                     }};
    for (const wchar_t* p{text}; p && *p; ++p)
    {
        if ((*p == L',') || (*p == L';') || std::iswspace(*p))
        {
            if (!flush())
            {
                return false;
            }
        }
        else
        {
            token.push_back(*p);
        }
    }
    return flush() && (out.size() <= 32U);
}

// The list entry whose rate is a whole multiple of the content rate; the
// lowest multiple wins and list order breaks ties. -1 when none fits.
[[nodiscard]] inline int Choose(const std::vector<Mode>& list, const double contentHz)
{
    if (!(contentHz > 1))
    {
        return -1;
    }
    int best{-1};
    double bestMultiple{0};
    for (std::size_t i{0U}; i < list.size(); ++i)
    {
        const double ratio{list[i].hz / contentHz}, multiple{std::round(ratio)};
        if ((multiple < 1) || (std::abs(ratio - multiple) > multiple * 0.0005))
        {
            continue;
        }
        if ((best < 0) || (multiple < bestMultiple))
        {
            best = static_cast<int>(i);
            bestMultiple = multiple;
        }
    }
    return best;
}

// Distinct modes the display offers at its current colour depth, for the menu.
[[nodiscard]] inline std::vector<Mode> Available(const wchar_t* const device)
{
    std::vector<Mode> modes;
    DEVMODEW current{};
    current.dmSize = sizeof(current);
    if (!::EnumDisplaySettingsW(device, ENUM_CURRENT_SETTINGS, &current))
    {
        return modes;
    }
    DEVMODEW candidate{};
    candidate.dmSize = sizeof(candidate);
    for (DWORD i{0U}; ::EnumDisplaySettingsExW(device, i, &candidate, 0U); ++i)
    {
        if ((candidate.dmBitsPerPel != current.dmBitsPerPel) || (candidate.dmDisplayFrequency < 23) ||
            (candidate.dmDisplayFrequency > 240))
        {
            continue;
        }
        const Mode mode{static_cast<int>(candidate.dmPelsHeight),
                        static_cast<int>(candidate.dmDisplayFrequency),
                        RateOf(candidate.dmDisplayFrequency)};
        if (std::find(modes.begin(), modes.end(), mode) == modes.end())
        {
            modes.push_back(mode);
        }
    }
    std::sort(modes.begin(),
              modes.end(),
              [](Mode& a, Mode& b) { return a.height != b.height ? a.height > b.height : a.code < b.code; });
    return modes;
}

// Replaces each %s in order; the menu translates the sentences first.
[[nodiscard]] inline std::wstring FillText(std::wstring text, const std::initializer_list<std::wstring> values)
{
    std::size_t at{0U};
    for (const auto& value : values)
    {
        at = text.find(L"%s", at);
        if (at == std::wstring::npos)
        {
            break;
        }
        text.replace(at, 2U, value);
        at += value.size();
    }
    return text;
}

// A short summary of Available() for the menu: the rates at the current
// resolution, then the other resolutions from 720p up. `translate` maps the
// English sentences (listed in the menu's translatable texts).
template <class Translate>
[[nodiscard]] inline std::wstring Describe(const wchar_t* const device, const Translate translate)
{
    DEVMODEW current{};
    current.dmSize = sizeof(current);
    if (!::EnumDisplaySettingsW(device, ENUM_CURRENT_SETTINGS, &current))
    {
        return {};
    }
    const int height{static_cast<int>(current.dmPelsHeight)};
    std::wstring rates, others;
    bool film{false};
    for (const auto& mode : Available(device))
    {
        if (mode.height == height)
        {
            rates += (rates.empty() ? L"" : L", ") + std::to_wstring(mode.code);
            film |= (mode.code == 23) || (mode.code == 24);
        }
        else if ((mode.height >= 720) && (others.find(std::to_wstring(mode.height) + L"p") == std::wstring::npos))
        {
            others += (others.empty() ? L"" : L", ") + std::to_wstring(mode.height) + L"p";
        }
    }
    if (rates.empty())
    {
        return {};
    }
    std::wstring text{FillText(translate(L"At %sp this display offers %s Hz."), {std::to_wstring(height), rates})};
    if (!film)
    {
        text += L" " + std::wstring(translate(L"No 23 or 24 Hz mode, so films cannot switch here."));
    }
    if (!others.empty())
    {
        text += L"\n" + FillText(translate(L"Other resolutions: %s."), {others});
    }
    return text;
}

[[nodiscard]] inline std::wstring Describe(const wchar_t* const device)
{
    return Describe(device, [](const wchar_t* const text) { return std::wstring(text); });
}

// Crash safety: a temporary mode survives a crashed player. Record each switch
// so a later renderer restores displays whose switching process is gone.
inline constexpr auto PendingPrefix{std::to_array(L"PendingDisplayMode.")};

[[nodiscard]] inline std::uint64_t ProcessCreation(const HANDLE process)
{
    FILETIME created{}, exited, kernel, user;
    if (!::GetProcessTimes(process, &created, &exited, &kernel, &user))
    {
        return 0;
    }
    return (static_cast<std::uint64_t>(created.dwHighDateTime) << 32U) | created.dwLowDateTime;
}

[[nodiscard]] inline std::wstring PendingName(const wchar_t* const prefix, const wchar_t* const device)
{
    std::array<wchar_t, 160U> name{};
    ::swprintf_s(name.data(),
                 name.size(),
                 L"%ls%08lX.%016llX.%ls",
                 prefix,
                 ::GetCurrentProcessId(),
                 static_cast<unsigned long long>(ProcessCreation(::GetCurrentProcess())),
                 device);
    return name.data();
}

// Calls recover(device) for each entry with this prefix whose process is gone.
template <class Recover> void ForEachAbandoned(const wchar_t* const prefix, const Recover recover)
{
    HKEY key;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, DisplayProfiles::Root().c_str(), 0, KEY_READ | KEY_SET_VALUE, &key) !=
        ERROR_SUCCESS)
    {
        return;
    }
    std::vector<std::wstring> abandoned;
    for (DWORD i{0U};; ++i)
    {
        std::array<wchar_t, 256U> name{};
        DWORD length{static_cast<DWORD>(name.size())};
        const auto result{::RegEnumValueW(key, i, name.data(), &length, nullptr, nullptr, nullptr, nullptr)};
        if (result == ERROR_NO_MORE_ITEMS)
        {
            break;
        }
        if ((result != ERROR_SUCCESS) || std::wcsncmp(name.data(), prefix, std::wcslen(prefix)))
        {
            continue;
        }
        unsigned long pid{0};
        unsigned long long created{0};
        std::array<wchar_t, 64U> device{};
        if (swscanf_s(name.data() + std::wcslen(prefix),
                      L"%8lX.%16llX.%63ls",
                      &pid,
                      &created,
                      device.data(),
                      static_cast<unsigned>(device.size())) != 3)
        {
            continue;
        }
        const HANDLE process{::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
        bool alive{!process && (::GetLastError() == ERROR_ACCESS_DENIED)};
        if (process)
        {
            DWORD code{0U};
            alive =
                ::GetExitCodeProcess(process, &code) && (code == STILL_ACTIVE) && (ProcessCreation(process) == created);
            ::CloseHandle(process);
        }
        if (!alive)
        {
            recover(device.data());
            abandoned.emplace_back(name.data());
        }
    }
    for (const auto& name : abandoned)
    {
        ::RegDeleteValueW(key, name.c_str());
    }
    ::RegCloseKey(key);
}

inline void RecoverAbandoned()
{
    // Reload the display's registry (desktop) mode.
    ForEachAbandoned(PendingPrefix.data(),
                     [](const wchar_t* const device)
                     { ::ChangeDisplaySettingsExW(device, nullptr, nullptr, 0, nullptr); });
}

// Switches one display temporarily (CDS_FULLSCREEN never touches the saved
// desktop mode) and restores it. Use from a single thread without renderer locks:
// a mode change broadcasts WM_DISPLAYCHANGE synchronously.
class Switcher
{
    std::wstring device;
    Mode active;

    void Record(const bool pending)
    {
        HKEY key;
        if (::RegCreateKeyExW(HKEY_CURRENT_USER,
                              DisplayProfiles::Root().c_str(),
                              0,
                              nullptr,
                              0,
                              KEY_SET_VALUE,
                              nullptr,
                              &key,
                              nullptr) != ERROR_SUCCESS)
        {
            return;
        }
        const auto name{PendingName(PendingPrefix.data(), device.c_str())};
        if (pending)
        {
            ::RegSetValueExW(key, name.c_str(), 0U, REG_SZ, reinterpret_cast<const BYTE*>(L""), sizeof(wchar_t));
        }
        else
        {
            ::RegDeleteValueW(key, name.c_str());
        }
        ::RegCloseKey(key);
    }

  public:
    ~Switcher()
    {
        Restore();
    }

    [[nodiscard]] bool Active() const
    {
        return !device.empty();
    }

    [[nodiscard]] const std::wstring& Device() const
    {
        return device;
    }

    [[nodiscard]] const Mode& Current() const
    {
        return active;
    }

    // True when the display already runs this mode.
    [[nodiscard]] static bool Matches(const wchar_t* const display, const Mode& mode)
    {
        DEVMODEW current{};
        current.dmSize = sizeof(current);
        return ::EnumDisplaySettingsW(display, ENUM_CURRENT_SETTINGS, &current) &&
               (static_cast<int>(current.dmDisplayFrequency) == mode.code) &&
               (!mode.height || (static_cast<int>(current.dmPelsHeight) == mode.height));
    }

    // Changes the display to mode; false if the display offers no such mode.
    [[nodiscard]] bool Switch(const wchar_t* const display, const Mode& mode)
    {
        if (Active() && (device != display))
        {
            Restore();
        }
        DEVMODEW current{};
        current.dmSize = sizeof(current);
        if (!::EnumDisplaySettingsW(display, ENUM_CURRENT_SETTINGS, &current))
        {
            return false;
        }
        const int height{mode.height ? mode.height : static_cast<int>(current.dmPelsHeight)};
        DEVMODEW chosen{}, candidate{};
        candidate.dmSize = sizeof(candidate);
        bool found{false};
        for (DWORD i{0U}; ::EnumDisplaySettingsExW(display, i, &candidate, 0U); ++i)
        {
            if ((static_cast<int>(candidate.dmPelsHeight) != height) ||
                (static_cast<int>(candidate.dmDisplayFrequency) != mode.code) ||
                (candidate.dmBitsPerPel != current.dmBitsPerPel))
            {
                continue;
            }
            // Keep the current width when the display offers it, else the widest.
            const bool better{
                !found || (candidate.dmPelsWidth == current.dmPelsWidth) ||
                ((chosen.dmPelsWidth != current.dmPelsWidth) && (candidate.dmPelsWidth > chosen.dmPelsWidth))};
            if (better)
            {
                chosen = candidate;
                found = true;
            }
        }
        if (!found)
        {
            return false;
        }
        chosen.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
        const bool first{!Active()};
        device = display;
        if (first)
        {
            Record(true);
        }
        if (::ChangeDisplaySettingsExW(display, &chosen, nullptr, CDS_FULLSCREEN, nullptr) != DISP_CHANGE_SUCCESSFUL)
        {
            Restore();
            return false;
        }
        active = mode;
        return true;
    }

    void Restore()
    {
        if (!Active())
        {
            return;
        }
        ::ChangeDisplaySettingsExW(device.c_str(), nullptr, nullptr, 0, nullptr);
        Record(false);
        device.clear();
        active = {};
    }
};
} // namespace DisplayModes
