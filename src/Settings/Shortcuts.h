#pragma once

// Keyboard shortcuts for the playing video. One combination per action, the
// same for every display and profile, stored in HKCU\...\Shortcuts; a
// profile's own key is stored in that profile. Only Ctrl+J (statistics) is
// assigned by default: the players use most keys.

#include "Settings/ContentProfiles.h"
#include "Settings/DisplayProfiles.h"
#include "Settings/Settings.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>

namespace Shortcuts
{
// A combination: virtual key in the low word, modifiers above.
enum : DWORD
{
    Ctrl = 1U << 16,
    Alt = 1U << 17,
    Shift = 1U << 18,
};

[[nodiscard]] inline DWORD Combo(const UINT key, const bool ctrl, const bool alt, const bool shift)
{
    return (key & 0xffffU) | (ctrl ? Ctrl : 0U) | (alt ? Alt : 0U) | (shift ? Shift : 0U);
}

[[nodiscard]] inline UINT Key(const DWORD combo)
{
    return combo & 0xffffU;
}

// Keys that only modify another key cannot be a shortcut on their own.
[[nodiscard]] inline bool ModifierKey(const UINT key)
{
    switch (key)
    {
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_LWIN:
    case VK_RWIN:
    case VK_CAPITAL:
    case VK_NUMLOCK:
    case VK_SCROLL:
        return true;
    }
    return false;
}

[[nodiscard]] inline std::wstring KeyName(const UINT key)
{
    if (((key >= '0') && (key <= '9')) || ((key >= 'A') && (key <= 'Z')))
    {
        return std::wstring(1U, static_cast<wchar_t>(key));
    }
    if ((key >= VK_F1) && (key <= VK_F24))
    {
        return L"F" + std::to_wstring(key - VK_F1 + 1U);
    }
    if ((key >= VK_NUMPAD0) && (key <= VK_NUMPAD9))
    {
        return L"Num " + std::to_wstring(key - VK_NUMPAD0);
    }
    switch (key)
    {
    case VK_LEFT:
        return L"Left";
    case VK_RIGHT:
        return L"Right";
    case VK_UP:
        return L"Up";
    case VK_DOWN:
        return L"Down";
    case VK_PRIOR:
        return L"Page Up";
    case VK_NEXT:
        return L"Page Down";
    case VK_HOME:
        return L"Home";
    case VK_END:
        return L"End";
    case VK_INSERT:
        return L"Insert";
    case VK_DELETE:
        return L"Delete";
    case VK_SPACE:
        return L"Space";
    case VK_RETURN:
        return L"Enter";
    case VK_TAB:
        return L"Tab";
    case VK_BACK:
        return L"Backspace";
    case VK_ADD:
        return L"Num +";
    case VK_SUBTRACT:
        return L"Num -";
    case VK_MULTIPLY:
        return L"Num *";
    case VK_DIVIDE:
        return L"Num /";
    case VK_DECIMAL:
        return L"Num .";
    }
    // Punctuation follows the keyboard layout, e.g. "+" or "#".
    if (const UINT character{::MapVirtualKeyW(key, MAPVK_VK_TO_CHAR) & 0xffffU}; character > 32U)
    {
        return std::wstring(1U, static_cast<wchar_t>(character));
    }
    std::array<wchar_t, 64U> name{};
    const LONG scan{static_cast<LONG>(::MapVirtualKeyW(key, MAPVK_VK_TO_VSC)) << 16U};
    if (scan && (::GetKeyNameTextW(scan, name.data(), static_cast<int>(name.size())) > 0))
    {
        return name.data();
    }
    std::array<wchar_t, 16U> code{};
    ::swprintf_s(code.data(), code.size(), L"Key %u", key);
    return code.data();
}

// "Ctrl+Alt+J"; empty for no shortcut. name turns the English key names
// ("Ctrl", "Page Up") into the menu language.
[[nodiscard]] inline std::wstring Format(const DWORD combo, std::wstring (*name)(const std::wstring&) = nullptr)
{
    if (!Key(combo))
    {
        return {};
    }
    const auto shown{[name](const std::wstring& text) { return name ? name(text) : text; }};
    std::wstring text;
    if (combo & Ctrl)
    {
        text += shown(L"Ctrl") + L"+";
    }
    if (combo & Alt)
    {
        text += shown(L"Alt") + L"+";
    }
    if (combo & Shift)
    {
        text += shown(L"Shift") + L"+";
    }
    return text + shown(KeyName(Key(combo)));
}

// Actions of the renderer itself; every menu setting has its own keys in the
// tree on the Shortcuts page (Custom entries below).
enum class Action
{
    Statistics,
    Shaders,
    Quality,
    Profile,
    PictureReset,
    ResetStatistics,
    OpenSettings,
    // Main as a profile's own key: shown with the profiles, not the actions.
    MainProfile,
    Count
};

inline constexpr int Count{static_cast<int>(Action::Count)};

struct ActionInfo
{
    const wchar_t* id;   // registry value name, never translated
    const wchar_t* name; // menu text
    const wchar_t* help; // what a key press does
};

inline constexpr std::array<ActionInfo, Count> Actions{{
    {L"Statistics", L"Statistics", L"Shows or hides the statistics."},
    {L"Shaders", L"All Shaders Off / Back On", L"Turns all shaders off; pressed again, back on."},
    {L"Quality", L"Next Quality Preset", L"Switches to the next quality preset."},
    {L"Profile", L"Next Profile", L"Switches this file to the next profile."},
    {L"PictureReset", L"Reset Picture Controls", L"Sets brightness, contrast, saturation and gamma back to neutral."},
    {L"ResetStatistics", L"Reset Statistics", L"Counters, averages and peaks start from zero."},
    {L"OpenSettings", L"Open Settings", L"Opens the settings while a video plays."},
    {L"MainProfile", L"Main", L"Switches the playing video to Main; pressed again, back to automatic."},
}};

[[nodiscard]] inline DWORD DefaultCombo(const Action action)
{
    return action == Action::Statistics ? Combo('J', true, false, false) : 0U;
}

[[nodiscard]] inline std::wstring KeyPath()
{
    return DisplayProfiles::Root() + L"\\Shortcuts";
}

using Table = std::array<DWORD, Count>;

// Saved combinations; a missing value keeps the default, 0 means none.
[[nodiscard]] inline Table Load()
{
    Table table;
    const auto key{SettingsStore::At(KeyPath())};
    for (int i{0}; i < Count; ++i)
    {
        DWORD value{0U}, size{sizeof(value)}, type{0U};
        table[i] = (key.Query(Actions[i].id, &type, &value, &size) == ERROR_SUCCESS) && (type == REG_DWORD) &&
                           (size == sizeof(value)) && !ModifierKey(Key(value))
                       ? value
                       : DefaultCombo(Action(i));
    }
    return table;
}

// Load() at most once a second: the key hook and the menu read it often,
// and Assign() in this process refreshes it at once.
inline std::uint64_t g_cachedAt{0U};
inline Table g_cache{};

[[nodiscard]] inline const Table& Cached()
{
    const std::uint64_t now{::GetTickCount64()};
    if (!g_cachedAt || (now - g_cachedAt > 1000U))
    {
        g_cache = Load();
        g_cachedAt = now;
    }
    return g_cache;
}

// The action using a combination, or -1.
[[nodiscard]] inline int Find(const Table& table, const DWORD combo)
{
    if (!Key(combo))
    {
        return -1;
    }
    for (int i{0}; i < Count; ++i)
    {
        if (table[i] == combo)
        {
            return i;
        }
    }
    return -1;
}

// Keys for menu settings, found by page, card and English name in the
// settings model. Only assigned keys are stored, one registry value per entry
// under Shortcuts\Custom ("0", "1", ...): combo|mode|value|page|card|name.
enum class CustomMode
{
    Toggle, // a switch on/off
    Next,   // a choice: the next value
    Set,    // a choice: one value
    Up,     // a number: one step up
    Down,   // a number: one step down
};

struct Custom
{
    DWORD combo{0U};
    CustomMode mode{CustomMode::Toggle};
    float value{0};
    std::wstring page, card, name;
};

[[nodiscard]] inline std::wstring CustomPath()
{
    return KeyPath() + L"\\Custom";
}

[[nodiscard]] inline std::wstring Serialize(const Custom& c)
{
    std::array<wchar_t, 64U> head{};
    ::swprintf_s(
        head.data(), head.size(), L"%lu|%d|%.9g|", c.combo, static_cast<int>(c.mode), static_cast<double>(c.value));
    return std::wstring(head.data()) + c.page + L"|" + c.card + L"|" + c.name;
}

[[nodiscard]] inline bool Parse(const std::wstring& text, Custom& out)
{
    std::vector<std::wstring> parts;
    std::size_t start{0U};
    for (int i{0}; i < 5; ++i)
    {
        const auto bar{text.find(L'|', start)};
        if (bar == std::wstring::npos)
        {
            return false;
        }
        parts.push_back(text.substr(start, bar - start));
        start = bar + 1U;
    }
    parts.push_back(text.substr(start));
    const int mode{::_wtoi(parts[1].c_str())};
    if ((mode < 0) || (mode > static_cast<int>(CustomMode::Down)) || parts[3].empty() || parts[5].empty())
    {
        return false;
    }
    out.combo = std::wcstoul(parts[0U].c_str(), nullptr, 10U);
    if (ModifierKey(Key(out.combo)))
    {
        out.combo = 0U;
    }
    out.mode = CustomMode(mode);
    out.value = static_cast<float>(_wtof(parts[2U].c_str()));
    out.page = parts[3];
    out.card = parts[4];
    out.name = parts[5];
    return true;
}

[[nodiscard]] inline std::vector<Custom> LoadCustom()
{
    std::vector<Custom> list;
    const auto key{SettingsStore::At(CustomPath())};
    for (int i{0};; ++i)
    {
        std::array<wchar_t, 1024U> text{};
        DWORD size{static_cast<DWORD>(text.size() * sizeof(wchar_t))}, type{0U};
        if ((key.Query(std::to_wstring(i).c_str(), &type, text.data(), &size) != ERROR_SUCCESS) || (type != REG_SZ))
        {
            break;
        }
        text[std::min<std::size_t>(size / sizeof(wchar_t), 1023U)] = 0U;
        Custom entry;
        if (Parse(text.data(), entry))
        {
            list.push_back(entry);
        }
    }
    return list;
}

inline std::uint64_t g_customAt{0U};
inline std::vector<Custom> g_custom;

[[nodiscard]] inline const std::vector<Custom>& CachedCustom()
{
    const std::uint64_t now{::GetTickCount64()};
    if (!g_customAt || (now - g_customAt > 1000U))
    {
        g_custom = LoadCustom();
        g_customAt = now;
    }
    return g_custom;
}

inline bool SaveCustom(const std::vector<Custom>& list)
{
    SettingsStore::Batch batch;
    SettingsStore::DeleteTree(CustomPath());
    SettingsStore::Key key;
    if (SettingsStore::Create(CustomPath(), key) != ERROR_SUCCESS)
    {
        return false;
    }
    bool ok{true};
    for (std::size_t i{0U}; i < list.size(); ++i)
    {
        const auto text{Serialize(list[i])};
        ok &= key.Set(std::to_wstring(i).c_str(),
                      REG_SZ,
                      text.c_str(),
                      static_cast<DWORD>((text.size() + 1U) * sizeof(wchar_t))) == ERROR_SUCCESS;
    }
    g_customAt = 0U;
    return ok;
}

// Profile keys, stored in the profiles themselves (ContentProfiles). Their
// shortcut numbers start at ProfileBase, one per profile name, and stay the
// same while the process runs, so key fields and the key hook agree.
inline constexpr int ProfileBase{0x100000};

struct ProfileKeys
{
    std::mutex lock;
    std::vector<std::wstring> names;
};

[[nodiscard]] inline ProfileKeys& ProfileNames()
{
    static ProfileKeys keys;
    return keys;
}

[[nodiscard]] inline int ProfileShortcut(const std::wstring& name)
{
    auto& keys{ProfileNames()};
    std::lock_guard guard(keys.lock);
    for (std::size_t i{0U}; i < keys.names.size(); ++i)
    {
        if (!::_wcsicmp(keys.names[i].c_str(), name.c_str()))
        {
            return ProfileBase + static_cast<int>(i);
        }
    }
    keys.names.push_back(name);
    return ProfileBase + static_cast<int>(keys.names.size() - 1U);
}

// The profile name of a shortcut number, or empty.
[[nodiscard]] inline std::wstring ProfileName(const int shortcut)
{
    auto& keys{ProfileNames()};
    std::lock_guard guard(keys.lock);
    const std::size_t index{static_cast<std::size_t>(shortcut - ProfileBase)};
    return (shortcut >= ProfileBase) && (index < keys.names.size()) ? keys.names[index] : std::wstring();
}

// 0 makes the next CachedProfiles() read the profiles again.
inline std::atomic<std::uint64_t> g_profilesAt{0U};

// Profiles with keys, read at most once a second like the other keys. A copy:
// the key hook and the menu may ask from different threads.
[[nodiscard]] inline std::vector<std::pair<std::wstring, DWORD>> CachedProfiles()
{
    static std::mutex lock;
    static std::vector<std::pair<std::wstring, DWORD>> cache;
    std::lock_guard guard(lock);
    const std::uint64_t now{::GetTickCount64()};
    if (const std::uint64_t at{g_profilesAt}; !at || (now - at > 1000U))
    {
        cache.clear();
        for (const auto& profile : ContentProfiles::Load())
        {
            if (Key(profile.shortcut) && !ModifierKey(Key(profile.shortcut)))
            {
                cache.emplace_back(profile.name, profile.shortcut);
            }
        }
        g_profilesAt = now;
    }
    return cache;
}

[[nodiscard]] inline DWORD ProfileCombo(const std::wstring& name)
{
    for (auto& [profile, combo] : CachedProfiles())
    {
        if (!::_wcsicmp(profile.c_str(), name.c_str()))
        {
            return combo;
        }
    }
    return 0;
}

// The shortcut using a combination: a fixed action (0..Count-1), a custom
// entry (Count + its index), a profile (ProfileShortcut), or -1.
[[nodiscard]] inline int FindAny(const DWORD combo)
{
    if (int fixed{Find(Cached(), combo)}; fixed >= 0)
    {
        return fixed;
    }
    if (!Key(combo))
    {
        return -1;
    }
    const auto& list{CachedCustom()};
    for (std::size_t i{0U}; i < list.size(); ++i)
    {
        if (list[i].combo == combo)
        {
            return Count + static_cast<int>(i);
        }
    }
    for (const auto& [profile, keys] : CachedProfiles())
    {
        if (keys == combo)
        {
            return ProfileShortcut(profile);
        }
    }
    return -1;
}

// The same setting and the same effect, whatever the keys.
[[nodiscard]] inline bool SameTarget(const Custom& a, const Custom& b)
{
    return (a.mode == b.mode) && (a.value == b.value) && (a.page == b.page) && (a.card == b.card) && (a.name == b.name);
}

[[nodiscard]] inline DWORD CustomCombo(const Custom& target)
{
    for (const auto& entry : CachedCustom())
    {
        if (SameTarget(entry, target))
        {
            return entry.combo;
        }
    }
    return 0;
}

// Gives a menu setting's key a combination (0 removes it). Returns the index
// that already uses it (as FindAny), else -1 after saving.
inline int AssignTarget(const Custom& target, const DWORD combo)
{
    auto list{LoadCustom()};
    const auto at{std::find_if(list.begin(), list.end(), [&](Custom& c) { return SameTarget(c, target); })};
    const int self{at == list.end() ? -1 : Count + static_cast<int>(at - list.begin())};
    g_cachedAt = g_customAt = 0U;
    g_profilesAt = 0U;
    if (int other{FindAny(combo)}; (other >= 0) && (other != self))
    {
        return other;
    }
    if (!Key(combo))
    {
        if (at == list.end())
        {
            return -1;
        }
        list.erase(at);
    }
    else if (at != list.end())
    {
        at->combo = combo;
    }
    else
    {
        auto entry{target};
        entry.combo = combo;
        list.push_back(entry);
    }
    SaveCustom(list);
    return -1;
}

// Assigns a combination (0 removes it). A combination another action uses is
// refused: returns that action's index, else -1 after saving.
inline int Assign(const Action action, const DWORD combo)
{
    g_cachedAt = g_customAt = 0U;
    g_profilesAt = 0U;
    if (int other{FindAny(combo)}; (other >= 0) && (other != static_cast<int>(action)))
    {
        return other;
    }
    if (SettingsStore::At(KeyPath()).Set(Actions[static_cast<int>(action)].id, REG_DWORD, &combo, sizeof(combo)) !=
        ERROR_SUCCESS)
    {
        return -1;
    }
    g_cachedAt = 0U;
    return -1;
}

// Gives a profile keys (0 removes them), like Assign.
inline int AssignProfile(const std::wstring& name, const DWORD combo)
{
    g_cachedAt = g_customAt = 0U;
    g_profilesAt = 0U;
    if (int other{FindAny(combo)}; (other >= 0) && (other != ProfileShortcut(name)))
    {
        return other;
    }
    ContentProfiles::SetShortcut(name, combo);
    g_profilesAt = 0U;
    return -1;
}

// Reset Picture Controls: the neutral picture.
inline void ResetPicture(PlaceboSettings& s)
{
    const PlaceboSettings defaults;
    s.brightness = defaults.brightness;
    s.contrast = defaults.contrast;
    s.saturation = defaults.saturation;
    s.gamma = defaults.gamma;
    s.hue = defaults.hue;
    s.temperature = defaults.temperature;
}
} // namespace Shortcuts
