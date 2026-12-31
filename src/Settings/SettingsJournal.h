#pragma once

// Live preview persists every change, and Cancel restores the opening state
// when the dialog closes. If the player dies while the dialog is open, that
// restore never runs. Each process records the profiles as they were when its
// first dialog opened; a later renderer restores records whose owner is gone.

#include "Settings/SettingsBackup.h"

#include <array>
#include <cstdint>
#include <cwchar>
#include <mutex>

namespace SettingsJournal
{
inline constexpr std::array<wchar_t, 16U> Prefix{
    L'P', L'e', L'n', L'd', L'i', L'n', L'g', L'S', L'e', L's', L's', L'i', L'o', L'n', L'.', L'\0'};

[[nodiscard]] inline std::uint64_t CreationTime(const HANDLE process)
{
    FILETIME created{}, exited, kernel, user;
    if (!::GetProcessTimes(process, &created, &exited, &kernel, &user))
    {
        return 0;
    }
    return (static_cast<std::uint64_t>(created.dwHighDateTime) << 32U) | created.dwLowDateTime;
}

[[nodiscard]] inline std::wstring ValueName(const DWORD pid, const std::uint64_t created)
{
    std::array<wchar_t, 64U> name{};
    ::swprintf_s(
        name.data(), name.size(), L"%ls%08lX.%016llX", Prefix.data(), pid, static_cast<unsigned long long>(created));
    return name.data();
}

[[nodiscard]] inline std::wstring CurrentName()
{
    return ValueName(::GetCurrentProcessId(), CreationTime(::GetCurrentProcess()));
}

[[nodiscard]] inline bool OwnerAlive(const std::wstring& name)
{
    unsigned long pid{0};
    unsigned long long created{0};
    if (swscanf_s(name.c_str() + std::wcslen(Prefix.data()), L"%8lX.%16llX", &pid, &created) != 2U)
    {
        return false;
    }
    const HANDLE process{::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)};
    if (!process)
    {
        return ::GetLastError() == ERROR_ACCESS_DENIED;
    }
    DWORD code{0U};
    const bool alive{::GetExitCodeProcess(process, &code) && (code == STILL_ACTIVE) &&
                     (CreationTime(process) == created)};
    ::CloseHandle(process);
    return alive;
}

struct State
{
    std::mutex lock;
    int sessions{0};
};

[[nodiscard]] inline State& Shared()
{
    static State state;
    return state;
}

inline void Begin()
{
    auto& state{Shared()};
    std::lock_guard guard(state.lock);
    if (state.sessions++)
    {
        return;
    }
    try
    {
        const auto text{SettingsBackup::Serialize(SettingsBackup::Capture(PlaceboSettings{}))};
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
        ::RegSetValueExW(key,
                         CurrentName().c_str(),
                         0U,
                         REG_BINARY,
                         reinterpret_cast<const BYTE*>(text.data()),
                         static_cast<DWORD>(text.size()));
        ::RegCloseKey(key);
    }
    catch (std::exception&)
    {
        // No display profiles yet: Cancel still works, only crash recovery is unavailable.
    }
}

inline void End()
{
    auto& state{Shared()};
    std::lock_guard guard(state.lock);
    if ((state.sessions <= 0) || --state.sessions)
    {
        return;
    }
    ::RegDeleteKeyValueW(HKEY_CURRENT_USER, DisplayProfiles::Root().c_str(), CurrentName().c_str());
}

inline void Recover()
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
        if ((result == ERROR_SUCCESS) && !std::wcsncmp(name.data(), Prefix.data(), std::wcslen(Prefix.data())) &&
            !OwnerAlive(name.data()))
        {
            abandoned.emplace_back(name.data());
        }
    }
    for (const auto& name : abandoned)
    {
        DWORD type{0U}, bytes{0U};
        if ((::RegQueryValueExW(key, name.c_str(), nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS) &&
            (type == REG_BINARY) && (bytes <= 16U * 1024U * 1024U))
        {
            std::string text(bytes, '\0');
            if (::RegQueryValueExW(key, name.c_str(), nullptr, &type, reinterpret_cast<BYTE*>(text.data()), &bytes) ==
                ERROR_SUCCESS)
            {
                try
                {
                    text.resize(bytes);
                    SettingsBackup::Apply(SettingsBackup::Parse(text), nullptr);
                }
                catch (std::exception&)
                {
                }
            }
        }
        ::RegDeleteValueW(key, name.c_str());
    }
    ::RegCloseKey(key);
}
} // namespace SettingsJournal
