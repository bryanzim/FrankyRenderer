#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Settings/LiveSettings.h"
#include "Settings/SettingsBackup.h"
#include "Settings/SettingsIni.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cwchar>
#include <iterator>
#include <stdexcept>

static void Check(const bool ok, const char* const message)
{
    if (!ok)
    {
        throw std::runtime_error(message);
    }
}

[[nodiscard]] static DisplayProfiles::Device Device(const wchar_t* const name, const wchar_t* const identity)
{
    return {DisplayProfiles::Hash(identity), name, identity, nullptr, true};
}

[[nodiscard]] static std::vector<BYTE> Edid(const unsigned serial)
{
    std::vector<BYTE> bytes(128U);
    const std::array<BYTE, 8U> magic{0, 255, 255, 255, 255, 255, 255, 0};
    std::copy(std::begin(magic), std::end(magic), bytes.begin());
    bytes[8U] = 10U;
    bytes[9U] = 20U;
    bytes[10U] = 30U;
    bytes[11U] = 40U;
    for (int i{0}; i < 4; ++i)
    {
        bytes[12U + i] = static_cast<BYTE>(serial >> (8U * i));
    }
    unsigned checksum{0U};
    for (int i{0}; i < 127; ++i)
    {
        checksum += bytes[i];
    }
    bytes[127U] = static_cast<BYTE>(0U - checksum);
    return bytes;
}

class ProfileConfig final : public IPlaceboSettings
{
    ULONG references{1U};

  public:
    PlaceboSettings current;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if ((id != IID_IUnknown) && (id != __uuidof(IPlaceboSettings)))
        {
            return E_NOINTERFACE;
        }
        *out = static_cast<IPlaceboSettings*>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++references;
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        auto left{--references};
        if (!left)
        {
            delete this;
        }
        return left;
    }

    HRESULT STDMETHODCALLTYPE GetSettings(PlaceboSettings* out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = current;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetSettings(PlaceboSettings* const next) override
    {
        if (!next)
        {
            return E_POINTER;
        }
        auto result{SaveSettings(*next)};
        if (SUCCEEDED(result) && !std::wcscmp(next->displayProfile.data(), current.displayProfile.data()))
        {
            current = *next;
        }
        return result;
    }

    HRESULT STDMETHODCALLTYPE GetStatus([[maybe_unused]] PlaceboStatus* const out) override
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE ReadPixels([[maybe_unused]] const int width,
                                         [[maybe_unused]] const int height,
                                         [[maybe_unused]] BYTE* const rgba,
                                         [[maybe_unused]] const SIZE_T bytes) override
    {
        return E_NOTIMPL;
    }
};

int wmain(int argc, wchar_t** argv)
{
    try
    {
        if ((argc > 1) && !std::wcscmp(argv[1], L"--list"))
        {
            for (const auto& device : DisplayProfiles::Connected())
            {
                std::wprintf(L"Connected: %ls; identity=%ls; monitor=%p\n",
                             device.name.c_str(),
                             device.identity.c_str(),
                             device.monitor);
            }
            std::puts("Read-only display discovery; no profiles created.");
            return 0;
        }
        Check(::GetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", nullptr, 0) > 0,
              "isolated registry root required");
        auto serial{Edid(123456U)};
        Check(DisplayProfiles::Identity(serial, L"port A") == DisplayProfiles::Identity(serial, L"port B"),
              "serial survives port changes");
        Check(DisplayProfiles::Identity(Edid(123457U), L"port A") != DisplayProfiles::Identity(serial, L"port A"),
              "different serials separate devices");
        Check(DisplayProfiles::Identity(Edid(0U), L"port A") != DisplayProfiles::Identity(Edid(0U), L"port B"),
              "no serial uses path without merging devices");
        serial[30U] ^= 1U;
        Check(DisplayProfiles::Identity(serial, L"port A") == DisplayProfiles::CanonicalPath(L"port A"),
              "bad EDID checksum falls back to path");
        auto monitor{Device(L"Monitor", L"test:monitor")}, tv{Device(L"TV", L"test:tv")},
            newDevice{Device(L"New display", L"test:new")};
        Check(DisplayProfiles::ValidId(monitor.id) && (monitor.id != tv.id), "safe unique profile keys");
        Check(!DisplayProfiles::ValidId(L"..\\other"), "profile path traversal rejected");
        PlaceboSettings legacy;
        legacy.brightness = .123f;
        legacy.smoothMotion = TRUE;
        legacy.rtxSuperResolution = TRUE;
        legacy.hdrMode = 1;
        legacy.hdrPassthrough = TRUE;
        legacy.userShaders.shaders[0].enabled = TRUE;
        legacy.userShaders.shaders[0].overrides = 1;
        legacy.userShaders.shaders[0].values[0] = .37f;
        legacy.scaling.antiringing = .41f;
        legacy.tonal.exposure[2] = .5f;
        Check(SUCCEEDED(SaveSettings(legacy)), "legacy setup");
        Check(SUCCEEDED(EnsureDisplayProfiles({monitor, tv}, legacy)), "first migration");
        auto a{LoadSettings(monitor.id)}, b{LoadSettings(tv.id)};
        Check((SettingsIni::Serialize(a) == SettingsIni::Serialize(legacy)) &&
                  (SettingsIni::Serialize(b) == SettingsIni::Serialize(legacy)),
              "initial attached displays retain all legacy values");
        Check((a.displayProfile.data() == monitor.id) && (b.displayProfile.data() == tv.id),
              "context is separate from values");
        a.brightness = .25f;
        a.smoothMotion = FALSE;
        a.rtxSuperResolution = FALSE;
        a.hdrMode = 2;
        a.hdrPassthrough = FALSE;
        a.userShaders.shaders[0].enabled = FALSE;
        a.scaling.antiringing = .11f;
        b.brightness = -.25f;
        b.extras.values[0] = .7f;
        ::wcscpy_s(b.lutPath.data(), b.lutPath.size(), L"C:\\Calibration\\TV.cube");
        Check(SUCCEEDED(SaveSettings(a)) && SUCCEEDED(SaveSettings(b)), "save independent full profiles");
        Check(SettingsIni::Serialize(LoadSettings(monitor.id)) == SettingsIni::Serialize(a),
              "monitor settings retained");
        Check(SettingsIni::Serialize(LoadSettings(tv.id)) == SettingsIni::Serialize(b), "TV settings retained");
        Check(SettingsIni::Serialize(LoadSettings()) == SettingsIni::Serialize(legacy),
              "legacy global values unchanged");
        Check(SUCCEEDED(EnsureDisplayProfiles({monitor, tv, newDevice}, a)), "discover genuinely new device");
        Check(SettingsIni::Serialize(LoadSettings(newDevice.id)) == SettingsIni::Serialize(PlaceboSettings{}),
              "new device uses factory defaults, not another display's settings");
        Check(SUCCEEDED(EnsureDisplayProfiles({monitor}, a)) && SUCCEEDED(EnsureDisplayProfiles({tv}, a)),
              "disconnect and reconnect");
        Check(SettingsIni::Serialize(LoadSettings(tv.id)) == SettingsIni::Serialize(b),
              "reconnect preserves TV profile");
        Check(SUCCEEDED(DisplayProfiles::Rename(tv.id, L"  Wohnzimmer-TV  ")), "rename display");
        Check(FAILED(DisplayProfiles::Rename(tv.id, L"  ")) &&
                  FAILED(DisplayProfiles::Rename(tv.id, std::wstring(81, L'x'))),
              "invalid names rejected");
        Check(SUCCEEDED(EnsureDisplayProfiles({tv}, a)), "discovery refresh after rename");
        const auto all{DisplayProfiles::All()};
        const auto found{std::find_if(all.begin(), all.end(), [&](auto& d) { return d.id == tv.id; })};
        Check((found != all.end()) && (found->name == L"Wohnzimmer-TV") && !found->connected,
              "custom name survives detection; disconnected display stays listed");
        Check(SettingsIni::Serialize(LoadSettings(tv.id)) == SettingsIni::Serialize(b),
              "rename does not change picture values");
        const auto imported{SettingsIni::Parse(SettingsIni::Serialize(a))};
        Check(!imported.displayProfile[0], "INI remains portable without device identity");
        auto backup{SettingsBackup::Capture(a)};
        Check(backup.count(monitor.id) && backup.count(tv.id) && backup.count(newDevice.id),
              "full backup includes all saved disconnected displays");
        Check(backup.at(tv.id).metadata.text[2] == L"Wohnzimmer-TV", "full backup includes aliases");
        const auto backupText{SettingsBackup::Serialize(backup)};
        auto restored{SettingsBackup::Parse(backupText)};
        Check(SettingsBackup::Serialize(restored) == backupText, "all display metadata and settings round trip");
        Check((SettingsIni::Serialize(restored.at(monitor.id).settings) == SettingsIni::Serialize(a)) &&
                  (SettingsIni::Serialize(restored.at(tv.id).settings) == SettingsIni::Serialize(b)),
              "full backup preserves independent picture values and LUT paths");
        for (const auto& broken :
             {backupText + "\n[Unknown]\nvalue=1\n",
              backupText + "\n[Display." + SettingsIni::Utf8(tv.id.c_str()) + ".Renderer]\nbrightness=4\n"})
        {
            bool rejected{false};
            try
            {
                [[maybe_unused]] const auto parsed{SettingsBackup::Parse(broken)};
            }
            catch (std::exception&)
            {
                rejected = true;
            }
            Check(rejected, "malformed full backup rejected before writes");
        }
        auto altered{backup};
        altered.at(monitor.id).settings.brightness = .63f;
        altered.at(tv.id).settings.brightness = -.63f;
        altered.at(tv.id).metadata.text[2] = L"Neuer TV-Name";
        int writes{0};
        Check(FAILED(SettingsBackup::Apply(
                  altered, [&](const PlaceboSettings& next) { return ++writes == 2 ? E_FAIL : SaveSettings(next); })),
              "injected second-profile write failure");
        Check((SettingsIni::Serialize(LoadSettings(monitor.id)) == SettingsIni::Serialize(a)) &&
                  (SettingsIni::Serialize(LoadSettings(tv.id)) == SettingsIni::Serialize(b)) &&
                  (DisplayProfiles::ReadMetadata(tv.id).text[2] == L"Wohnzimmer-TV"),
              "failed bulk import rolls back settings and names");
        Check(SUCCEEDED(SettingsBackup::Apply(altered, {})) &&
                  (DisplayProfiles::ReadMetadata(tv.id).text[2] == L"Neuer TV-Name") &&
                  (LoadSettings(monitor.id).brightness == .63f),
              "bulk import restores profiles and names");
        Check(SUCCEEDED(SettingsBackup::Apply(backup, {})), "restore original profile fixtures");
        const auto config{new ProfileConfig};
        config->current = a;
        const HWND host{::CreateWindowW(L"STATIC",
                                        L"profile session",
                                        WS_POPUP,
                                        0,
                                        0,
                                        300,
                                        300,
                                        nullptr,
                                        nullptr,
                                        ::GetModuleHandleW(nullptr),
                                        nullptr)};
        const HWND page{::CreateWindowW(
            L"STATIC", L"profile page", WS_CHILD, 0, 0, 200, 200, host, nullptr, ::GetModuleHandleW(nullptr), nullptr)};
        LiveSettings::Attach(page, config, [] { return S_OK; });
        LiveSettings::RememberDisplay(page, b);
        auto changedA{a}, changedB{b};
        changedA.brightness = .5f;
        changedB.brightness = -.5f;
        Check(SUCCEEDED(config->SetSettings(&changedA)) && SUCCEEDED(config->SetSettings(&changedB)),
              "multi-device preview");
        const auto importedOnly{Device(L"Imported offline display", L"test:imported-only")};
        auto extra{restored.at(tv.id)};
        ::wcscpy_s(extra.settings.displayProfile.data(), extra.settings.displayProfile.size(), importedOnly.id.c_str());
        extra.metadata.text[0] = importedOnly.name;
        extra.metadata.text[1] = importedOnly.identity;
        restored.emplace(importedOnly.id, extra);
        restored.at(tv.id).metadata.text[2] = L"Imported name";
        for (const auto& [id, profile] : restored)
        {
            LiveSettings::RememberMetadata(page, id);
        }
        Check(SUCCEEDED(SettingsBackup::Apply(restored,
                                              [&](const PlaceboSettings& next)
                                              {
                                                  LiveSettings::RememberDisplay(page, next);
                                                  auto applied{next};
                                                  return config->SetSettings(&applied);
                                              })),
              "live bulk import with new disconnected profile");
        ::SendMessageW(host, WM_COMMAND, IDCANCEL, 0);
        ::DestroyWindow(host);
        Check((SettingsIni::Serialize(LoadSettings(monitor.id)) == SettingsIni::Serialize(a)) &&
                  (SettingsIni::Serialize(LoadSettings(tv.id)) == SettingsIni::Serialize(b)),
              "Cancel restores all edited display profiles");
        Check((DisplayProfiles::ReadMetadata(tv.id).text[2] == L"Wohnzimmer-TV") &&
                  !DisplayProfiles::ReadMetadata(importedOnly.id).exists,
              "Cancel restores imported aliases and removes newly imported profiles");
        config->Release();
        PlaceboSettings invalid;
        ::wcscpy_s(invalid.displayProfile.data(), invalid.displayProfile.size(), L"..\\other");
        Check(FAILED(SaveSettings(invalid)), "invalid profile key cannot write outside device root");
        // Linked displays: saving one writes the same values to every display;
        // unlinking keeps them and lets each change alone again.
        Check(SUCCEEDED(DisplayProfiles::SetLinked(true)) && DisplayProfiles::Linked(), "link displays");
        auto shared{LoadSettings(monitor.id)};
        shared.brightness = .42f;
        shared.smoothMotion = TRUE;
        Check(SUCCEEDED(SaveSettings(shared)), "save linked settings");
        auto mirrored{LoadSettings(tv.id)};
        Check((mirrored.brightness == .42f) && mirrored.smoothMotion && (mirrored.displayProfile.data() == tv.id),
              "linked save reaches the other display under its own key");
        const auto linkedNew{Device(L"Linked display", L"test:linked")};
        Check(SUCCEEDED(EnsureDisplayProfiles({monitor, linkedNew}, a)), "discover display while linked");
        Check(LoadSettings(linkedNew.id).brightness == .42f, "new display joins the linked settings");
        Check(LoadSettings(monitor.id).brightness == .42f, "discovery while linked leaves the others alone");
        Check(SUCCEEDED(DisplayProfiles::SetLinked(false)) && !DisplayProfiles::Linked(), "unlink displays");
        mirrored.brightness = .1f;
        Check(SUCCEEDED(SaveSettings(mirrored)), "save one display after unlinking");
        Check((LoadSettings(monitor.id).brightness == .42f) && (LoadSettings(tv.id).brightness == .1f),
              "unlinked displays keep the shared values and change alone");
        std::puts(
            "PASS display profiles: stable serial identity, path fallback, initial migration, all settings separated, "
            "factory defaults for new devices, reconnect, custom names, portable INI and key validation");
        return 0;
    }
    catch (std::exception& e)
    {
        std::printf("FAIL display profiles: %s\n", e.what());
        return 1;
    }
}
