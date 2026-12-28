#pragma once

#pragma comment(lib, "advapi32.lib")

#ifdef _WIN32
#include <Windows.h>
#endif

#include <array>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace Diagnostics
{
[[nodiscard]] inline std::wstring SettingsKey()
{
    std::array<wchar_t, 512U> test{};
    const auto size{
        ::GetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", test.data(), static_cast<DWORD>(test.size()))};
    return size && (size < test.size()) ? test.data() : L"Software\\PlaceboRenderer";
}

inline const constexpr wchar_t* ArmedValue{L"DiagnosticLogNextStart"};

[[nodiscard]] inline bool Armed()
{
    DWORD value{0U}, size{sizeof(value)};
    return (::RegGetValueW(
                HKEY_CURRENT_USER, SettingsKey().c_str(), ArmedValue, RRF_RT_REG_DWORD, nullptr, &value, &size) ==
            ERROR_SUCCESS) &&
           (value == 1U);
}

inline void SetArmed(const bool armed)
{
    HKEY key;
    if (::RegCreateKeyExW(
            HKEY_CURRENT_USER, SettingsKey().c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS)
    {
        return;
    }
    DWORD value{1U};
    if (armed)
    {
        ::RegSetValueExW(key, ArmedValue, 0U, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    }
    else
    {
        ::RegDeleteValueW(key, ArmedValue);
    }
    ::RegCloseKey(key);
}

// One switch-on covers one start of the player, also if it crashes.
[[nodiscard]] inline bool ConsumeArmed()
{
    if (!Armed())
    {
        return false;
    }
    SetArmed(false);
    return true;
}

[[nodiscard]] inline std::wstring LogFile(const wchar_t* const name = L"FrankyRenderer.log")
{
    std::array<wchar_t, MAX_PATH> folder{};
    const DWORD count{::GetEnvironmentVariableW(L"LOCALAPPDATA", folder.data(), static_cast<DWORD>(folder.size()))};
    if (!count || (count >= folder.size()))
    {
        return {};
    }
    const std::wstring path{std::wstring(folder.data()) + L"\\FrankyRenderer"};
    ::CreateDirectoryW(path.c_str(), nullptr);
    return path + L"\\" + name;
}

// What the playing renderer reports for the bug report.
[[nodiscard]] inline std::mutex& LiveLock()
{
    static std::mutex lock;
    return lock;
}

[[nodiscard]] inline std::function<std::wstring()>& LiveSource()
{
    static std::function<std::wstring()> source;
    return source;
}

inline void SetLive(std::function<std::wstring()> source)
{
    std::lock_guard guard(LiveLock());
    LiveSource() = std::move(source);
}

[[nodiscard]] inline std::wstring LiveText()
{
    std::lock_guard guard(LiveLock());
    return LiveSource() ? LiveSource()() : std::wstring();
}
} // namespace Diagnostics

// Explicit opt-in only: nothing is recorded unless the user switched on
// Diagnostic Log for this start, or PLACEBO_RENDERER_DEBUG_LOG=1 is set.
// No frame polling or network activity.
[[nodiscard]] inline bool TraceEnabled()
{
    static const bool enabled{
        []()
        {
            if (::GetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", nullptr, 0))
            {
                return false;
            }
            std::array<wchar_t, 2U> value{};
            if ((::GetEnvironmentVariableW(
                     L"PLACEBO_RENDERER_DEBUG_LOG", value.data(), static_cast<DWORD>(value.size())) == 1U) &&
                (value[0U] == L'1'))
            {
                return true;
            }
            if (!Diagnostics::ConsumeArmed())
            {
                return false;
            }
            // A report describes this session alone.
            ::DeleteFileW(Diagnostics::LogFile().c_str());
            ::DeleteFileW(Diagnostics::LogFile(L"FrankyRenderer.old.log").c_str());
            return true;
        }()};
    return enabled;
}

inline void Trace(const char* const format, ...)
{
    if (!TraceEnabled())
    {
        return;
    }
    static std::mutex lock;
    std::lock_guard guard(lock);
    const auto path{Diagnostics::LogFile()};
    if (path.empty())
    {
        return;
    }
    FILE* file{nullptr};
    if (::_wfopen_s(&file, path.c_str(), L"ab") || !file)
    {
        return;
    }
    // Two files of 4 MB at most, so a long session cannot fill the disk.
    _fseeki64(file, 0, SEEK_END);
    if (_ftelli64(file) > 4 * 1024 * 1024)
    {
        std::fclose(file);
        MoveFileExW(path.c_str(), Diagnostics::LogFile(L"FrankyRenderer.old.log").c_str(), MOVEFILE_REPLACE_EXISTING);
        file = nullptr;
        if (::_wfopen_s(&file, path.c_str(), L"ab") || !file)
        {
            return;
        }
    }
    SYSTEMTIME now;
    ::GetLocalTime(&now);
    std::fprintf(file,
                 "%04u-%02u-%02u %02u:%02u:%02u.%03u PID=%lu ",
                 now.wYear,
                 now.wMonth,
                 now.wDay,
                 now.wHour,
                 now.wMinute,
                 now.wSecond,
                 now.wMilliseconds,
                 ::GetCurrentProcessId());
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    std::fclose(file);
}

inline void TraceInterface(const char* const object, REFIID id)
{
    if (!TraceEnabled())
    {
        return;
    }

    struct Seen
    {
        std::string object;
        GUID id;
    };

    static std::mutex mutex;
    static std::vector<Seen> seen;
    bool fresh{false};
    {
        std::lock_guard guard(mutex);
        bool found{false};
        for (auto& entry : seen)
        {
            if ((entry.object == object) && (entry.id == id))
            {
                found = true;
                break;
            }
        }
        if (!found && (seen.size() < 80))
        {
            seen.push_back({object, id});
            fresh = true;
        }
    }
    if (fresh)
    {
        std::array<wchar_t, 40U> text{};
        ::StringFromGUID2(id, text.data(), static_cast<int>(text.size()));
        Trace("Interface query on %s: %ls", object, text.data());
    }
}
