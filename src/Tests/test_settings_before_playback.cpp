#include "Settings/Settings.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>

static void Require(const bool condition, const char* const message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}

int main()
{
    std::array<wchar_t, 128U> root{};
    ::swprintf_s(root.data(), root.size(), L"Software\\FrankyBeforePlaybackTest_%lu", ::GetCurrentProcessId());
    ::SetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", root.data());
    int result{0};
    try
    {
        const auto monitorHandle{reinterpret_cast<HMONITOR>(static_cast<ULONG_PTR>(1U))};
        const auto tvHandle{reinterpret_cast<HMONITOR>(static_cast<ULONG_PTR>(2U))};
        const auto extraHandle{reinterpret_cast<HMONITOR>(static_cast<ULONG_PTR>(3U))};
        const DisplayProfiles::Device monitor{
            DisplayProfiles::Hash(L"test:monitor"), L"Monitor", L"test:monitor", monitorHandle, true};
        const DisplayProfiles::Device tv{DisplayProfiles::Hash(L"test:tv"), L"TV", L"test:tv", tvHandle, true};
        const DisplayProfiles::Device extra{
            DisplayProfiles::Hash(L"test:new"), L"New display", L"test:new", extraHandle, true};
        std::vector<DisplayProfiles::Device> devices{monitor, tv};
        PlaceboSettings draft{LoadSettings()};
        Require(SUCCEEDED(PrepareDisplaySettings(draft, devices, monitorHandle)), "prepare pre-playback editor");
        Require(draft.displayProfile.data() == monitor.id, "editor must target its display before playback");
        ::strcpy_s(draft.scaling.filters[0].filter.data(), draft.scaling.filters[0].filter.size(), "ewa_lanczos");
        draft.scaling.antiringing = .3f;
        draft.smoothMotion = TRUE;
        Require(SUCCEEDED(SaveSettings(draft)), "save menu edits");
        auto playing{LoadSettings(monitor.id)};
        Require(!std::strcmp(playing.scaling.filters[0].filter.data(), "ewa_lanczos") &&
                    (playing.scaling.antiringing == .3f) && playing.smoothMotion,
                "playback must load the pre-playback menu edits");
        const auto legacy{LoadSettings()};
        Require(!legacy.displayProfile[0] && !legacy.smoothMotion &&
                    !std::strcmp(legacy.scaling.filters[0].filter.data(), "auto"),
                "editing a display must not write legacy/global values");
        Require(!LoadSettings(tv.id).smoothMotion &&
                    !std::strcmp(LoadSettings(tv.id).scaling.filters[0].filter.data(), "auto"),
                "other displays must keep their own settings");
        auto active{playing};
        Require(SUCCEEDED(PrepareDisplaySettings(active, devices, tvHandle)) &&
                    (active.displayProfile.data() == monitor.id) && active.smoothMotion,
                "active output profile must survive a dialog on another display");
        auto offline{playing};
        Require(SUCCEEDED(PrepareDisplaySettings(offline, {}, nullptr)) &&
                    (offline.displayProfile.data() == monitor.id),
                "explicit profiles must remain editable when disconnected");
        auto unknown{LoadSettings()};
        Require(FAILED(PrepareDisplaySettings(unknown, devices, extraHandle)) && !unknown.displayProfile[0],
                "unknown output must not silently expose the legacy editor");
        auto staleLegacy{legacy};
        staleLegacy.smoothMotion = TRUE;
        Require(SUCCEEDED(SaveSettings(staleLegacy)), "seed stale legacy value");
        auto fresh{LoadSettings()};
        Require(SUCCEEDED(PrepareDisplaySettings(fresh, {monitor, tv, extra}, extraHandle)) &&
                    (fresh.displayProfile.data() == extra.id) && !fresh.smoothMotion &&
                    !std::strcmp(fresh.scaling.filters[0].filter.data(), "auto"),
                "new displays must use factory defaults, not legacy or another display");
        const auto migrationRoot{std::wstring(root.data()) + L"\\LegacyMigration"};
        ::SetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", migrationRoot.c_str());
        Require(SUCCEEDED(SaveSettings(staleLegacy)), "seed initial legacy migration");
        auto migrated{LoadSettings()};
        Require(SUCCEEDED(PrepareDisplaySettings(migrated, devices, monitorHandle)) &&
                    (migrated.displayProfile.data() == monitor.id) && migrated.smoothMotion &&
                    LoadSettings(tv.id).smoothMotion,
                "first migration must preserve previous settings on attached displays");
        std::puts("PASS pre-playback settings: assigned display, scaling/motion persistence, separate profiles, active "
                  "output priority, disconnected profiles, factory defaults and legacy migration");
    }
    catch (std::exception& error)
    {
        std::printf("FAIL pre-playback settings: %s\n", error.what());
        result = 1;
    }
    ::RegDeleteTreeW(HKEY_CURRENT_USER, root.data());
    return result;
}
