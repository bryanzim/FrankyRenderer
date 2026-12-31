// Crash recovery of a live settings preview: restore an abandoned owner, keep a live one.

#include "Settings/Settings.h"
#include "Settings/SettingsBackup.h"
#include "Settings/SettingsJournal.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <string>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

[[nodiscard]] static bool HasValue(const std::wstring& name)
{
    return ::RegGetValueW(HKEY_CURRENT_USER,
                          DisplayProfiles::Root().c_str(),
                          name.c_str(),
                          RRF_RT_ANY,
                          nullptr,
                          nullptr,
                          nullptr) == ERROR_SUCCESS;
}

static void WriteBackup(const std::wstring& name, const std::string& text)
{
    Require(::RegSetKeyValueW(HKEY_CURRENT_USER,
                              DisplayProfiles::Root().c_str(),
                              name.c_str(),
                              REG_BINARY,
                              text.data(),
                              static_cast<DWORD>(text.size())) == ERROR_SUCCESS,
            "write pending session");
}

int wmain()
{
    const auto devices{DisplayProfiles::Connected()};
    Require(!devices.empty(), "a connected display");
    const auto& display{devices[0].id};
    PlaceboSettings settings{LoadSettings()};
    Require(SUCCEEDED(EnsureDisplayProfiles(devices, settings)), "display profiles");
    settings = LoadSettings(display);
    settings.brightness = .2f;
    Require(SUCCEEDED(SaveSettings(settings)), "seed brightness");

    SettingsJournal::Begin();
    Require(HasValue(SettingsJournal::CurrentName()), "live session is recorded");
    settings.brightness = .8f;
    Require(SUCCEEDED(SaveSettings(settings)), "preview brightness");
    SettingsJournal::Recover();
    Require(LoadSettings(display).brightness == .8f, "a live owner is left alone");
    SettingsJournal::End();
    Require(!HasValue(SettingsJournal::CurrentName()), "ending the session removes the record");

    settings.brightness = .2f;
    Require(SUCCEEDED(SaveSettings(settings)), "restore seed");
    const auto backup{SettingsBackup::Serialize(SettingsBackup::Capture(settings))};
    settings.brightness = .8f;
    Require(SUCCEEDED(SaveSettings(settings)), "changed after crash");
    const auto abandoned{SettingsJournal::ValueName(0x7FFFFFFEU, 1U)};
    WriteBackup(abandoned, backup);
    SettingsJournal::Recover();
    Require((LoadSettings(display).brightness == .2f) && !HasValue(abandoned),
            "abandoned owner restores the opening settings");

    settings.brightness = .8f;
    Require(SUCCEEDED(SaveSettings(settings)), "changed after recycled pid");
    const auto recycled{SettingsJournal::ValueName(::GetCurrentProcessId(), 1U)};
    WriteBackup(recycled, backup);
    Require(!SettingsJournal::OwnerAlive(recycled), "same pid with another creation time is not the owner");
    SettingsJournal::Recover();
    Require((LoadSettings(display).brightness == .2f) && !HasValue(recycled),
            "recycled pid restores the opening settings");

    std::puts("PASS settings journal: live owner kept, abandoned owner and recycled pid restored");
    return 0;
}
