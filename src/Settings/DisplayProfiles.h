#pragma once
#pragma comment(lib, "bcrypt.lib")

#include "Settings/SettingsStore.h"

#ifdef _WIN32
#include <Windows.h>
#include <bcrypt.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cwctype>
#include <stdexcept>
#include <string>
#include <vector>

namespace DisplayProfiles
{
struct Device
{
    std::wstring id, name, identity;
    HMONITOR monitor{nullptr};
    bool connected{false};
};

[[nodiscard]] inline std::wstring Root()
{
    return SettingsStore::Root();
}

[[nodiscard]] inline bool ValidId(const std::wstring& id)
{
    return (id.size() == 64U) &&
           (std::all_of(id.begin(),
                        id.end(),
                        [](const wchar_t c) { return ((c >= L'0') && (c <= L'9')) || ((c >= L'a') && (c <= L'f')); }));
}

[[nodiscard]] inline std::wstring Hash(const std::wstring& identity)
{
    BCRYPT_ALG_HANDLE algorithm{nullptr};
    if (::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
    {
        return {};
    }
    std::array<BYTE, 32U> hash{};
    const auto result{::BCryptHash(algorithm,
                                   nullptr,
                                   0U,
                                   reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(identity.data())),
                                   static_cast<ULONG>(identity.size() * sizeof(wchar_t)),
                                   hash.data(),
                                   static_cast<ULONG>(hash.size()))};
    ::BCryptCloseAlgorithmProvider(algorithm, 0);
    if (result < 0)
    {
        return {};
    }
    const std::array<wchar_t, 17U> digits{
        L'0', L'1', L'2', L'3', L'4', L'5', L'6', L'7', L'8', L'9', L'a', L'b', L'c', L'd', L'e', L'f', L'\0'};
    std::wstring id;
    for (BYTE byte : hash)
    {
        id += digits[byte >> 4U];
        id += digits[byte & 15U];
    }
    return id;
}

[[nodiscard]] inline std::wstring CanonicalPath(std::wstring path)
{
    std::transform(path.begin(), path.end(), path.begin(), [](const wchar_t c) { return towupper(c); });
    return L"path:" + path;
}

[[nodiscard]] inline std::wstring Identity(const std::vector<BYTE>& edid, const std::wstring& path)
{
    if (edid.size() >= 128U)
    {
        unsigned checksum{0U};
        for (std::size_t i{0U}; i < 128U; ++i)
        {
            checksum += edid[i];
        }
        const std::array<BYTE, 8U> magic{0, 255, 255, 255, 255, 255, 255, 0};
        if (!(checksum & 255U) && std::equal(magic.begin(), magic.end(), edid.begin()))
        {
            std::array<wchar_t, 32U> model{};
            ::swprintf_s(
                model.data(), model.size(), L"edid:%02x%02x:%02x%02x:", edid[8U], edid[9U], edid[10U], edid[11U]);
            unsigned serial{0U};
            for (int i{0}; i < 4; ++i)
            {
                serial |= static_cast<unsigned>(edid[12U + i]) << (8U * i);
            }
            if (serial && (serial != 0xffffffffU))
            {
                return std::wstring(model.data()) + std::to_wstring(serial);
            }
            for (int offset{54}; offset <= 108; offset += 18)
            {
                if (!edid[offset] && !edid[offset + 1U] && !edid[offset + 2U] && (edid[offset + 3U] == 0xffU))
                {
                    std::wstring text;
                    for (int i{5}; (i < 18) && (edid[offset + i] >= 32U) && (edid[offset + i] < 127U); ++i)
                    {
                        text += static_cast<wchar_t>(edid[offset + i]);
                    }
                    while (!text.empty() && (text.back() == L' '))
                    {
                        text.pop_back();
                    }
                    if (!text.empty() && (text.find_first_not_of(L"0 ") != std::wstring::npos))
                    {
                        return std::wstring(model.data()) + text;
                    }
                }
            }
        }
    }
    return CanonicalPath(path);
}

[[nodiscard]] inline std::vector<BYTE> ReadEdid(const std::wstring& path)
{
    const auto first{path.find(L'#')}, second{path.find(L'#', first == path.npos ? first : first + 1)};
    const auto third{path.find(L'#', second == path.npos ? second : second + 1)};
    if ((first == path.npos) || (second == path.npos) || (third == path.npos))
    {
        return {};
    }
    const auto key{L"SYSTEM\\CurrentControlSet\\Enum\\DISPLAY\\" + path.substr(first + 1, second - first - 1) + L"\\" +
                   path.substr(second + 1, third - second - 1) + L"\\Device Parameters"};
    std::array<BYTE, 512U> bytes{};
    DWORD size{static_cast<DWORD>(bytes.size())}, type{0U};
    if (::RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"EDID", RRF_RT_REG_BINARY, &type, bytes.data(), &size) !=
        ERROR_SUCCESS)
    {
        return {};
    }
    return {bytes.data(), bytes.data() + size};
}

[[nodiscard]] inline std::vector<Device> Connected()
{
    UINT32 pc{0U}, mc{0U};
    if (::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pc, &mc))
    {
        return {};
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pc);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mc);
    if (::QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pc, paths.data(), &mc, modes.data(), nullptr))
    {
        return {};
    }

    struct Screen
    {
        HMONITOR monitor;
        std::wstring name;
    };

    std::vector<Screen> screens;
    ::EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](const HMONITOR monitor,
           [[maybe_unused]] const HDC dc,
           [[maybe_unused]] const LPRECT bounds,
           const LPARAM value) -> BOOL
        {
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (::GetMonitorInfoW(monitor, &info))
            {
                reinterpret_cast<std::vector<Screen>*>(value)->push_back({monitor, info.szDevice});
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&screens));
    std::vector<Device> result;
    std::vector<std::wstring> devicePaths;
    for (UINT32 i{0U}; i < pc; ++i)
    {
        const auto& p{paths[i]};
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header = {
            DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target), p.targetInfo.adapterId, p.targetInfo.id};
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {
            DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), p.sourceInfo.adapterId, p.sourceInfo.id};
        if (::DisplayConfigGetDeviceInfo(&target.header) || ::DisplayConfigGetDeviceInfo(&source.header) ||
            !target.monitorDevicePath[0])
        {
            continue;
        }
        Device device;
        device.identity = Identity(ReadEdid(target.monitorDevicePath), target.monitorDevicePath);
        device.name = target.monitorFriendlyDeviceName[0] ? target.monitorFriendlyDeviceName : L"Display";
        device.connected = true;
        for (const auto& screen : screens)
        {
            if (!::_wcsicmp(screen.name.c_str(), source.viewGdiDeviceName))
            {
                device.monitor = screen.monitor;
            }
        }
        devicePaths.push_back(target.monitorDevicePath);
        result.push_back(std::move(device));
    }
    // Identical/missing serials must not merge two connected physical units.
    for (std::size_t i{0U}; i < result.size(); ++i)
    {
        const auto original{result[i].identity};
        bool duplicate{false};
        for (std::size_t j{0U}; j < result.size(); ++j)
        {
            if ((i != j) && (Identity(ReadEdid(devicePaths[j]), devicePaths[j]) == original))
            {
                duplicate = true;
            }
        }
        // Once identical units received path-based IDs, preserve those IDs
        // when only one unit remains connected.
        const bool usedPath{SettingsStore::Exists(Root() + L"\\Displays\\" + Hash(CanonicalPath(devicePaths[i])))};
        if (duplicate || usedPath)
        {
            result[i].identity = CanonicalPath(devicePaths[i]);
        }
        result[i].id = Hash(result[i].identity);
    }
    result.erase(std::remove_if(result.begin(), result.end(), [](Device& d) { return !ValidId(d.id); }), result.end());
    return result;
}

[[nodiscard]] inline std::wstring Key(const std::wstring& id)
{
    return Root() + L"\\Displays\\" + id;
}

// While displays are linked, saving one display's settings writes the same
// values to every display. Unlinking keeps them, so each starts from that
// shared state and can then be changed alone.
[[nodiscard]] inline bool Linked()
{
    DWORD value{0U}, bytes{sizeof(value)};
    return (SettingsStore::Get(Root(), L"LinkDisplays", REG_DWORD, &value, &bytes) == ERROR_SUCCESS) && value;
}

inline HRESULT SetLinked(const bool linked)
{
    DWORD value{linked};
    return HRESULT_FROM_WIN32(SettingsStore::Put(Root(), L"LinkDisplays", REG_DWORD, &value, sizeof(value)));
}

// Every display that has stored settings, without querying the hardware.
[[nodiscard]] inline std::vector<std::wstring> StoredIds()
{
    std::vector<std::wstring> ids;
    SettingsStore::Key root;
    if (SettingsStore::Open(Root() + L"\\Displays", root) != ERROR_SUCCESS)
    {
        return ids;
    }
    for (const auto& id : root.SubKeys())
    {
        if (ValidId(id))
        {
            ids.push_back(id);
        }
    }
    return ids;
}

[[nodiscard]] inline std::wstring ReadString(const SettingsStore::Key& key, const wchar_t* const name)
{
    std::array<wchar_t, 2048U> text{};
    DWORD bytes{static_cast<DWORD>(text.size() * sizeof(wchar_t))}, type{0U};
    return (key.Query(name, &type, text.data(), &bytes) == ERROR_SUCCESS) && (type == REG_SZ) &&
                   (bytes >= sizeof(wchar_t)) && !text[bytes / sizeof(wchar_t) - 1U]
               ? text.data()
               : L"";
}

struct Metadata
{
    bool exists{false};
    std::array<std::wstring, 3> text;
};

inline constexpr std::array<const wchar_t*, 3> MetadataKeys{L"DeviceName", L"DeviceIdentity", L"DisplayName"};

[[nodiscard]] inline Metadata ReadMetadata(const std::wstring& id)
{
    if (!ValidId(id))
    {
        throw std::runtime_error("Invalid display profile identity.");
    }
    Metadata metadata;
    SettingsStore::Key key;
    const auto result{SettingsStore::Open(Key(id), key)};
    if ((result == ERROR_FILE_NOT_FOUND) || (result == ERROR_PATH_NOT_FOUND))
    {
        return metadata;
    }
    if (result != ERROR_SUCCESS)
    {
        throw std::runtime_error("Could not read display profile.");
    }
    metadata.exists = true;
    for (int i{0}; i < 3; ++i)
    {
        metadata.text[i] = ReadString(key, MetadataKeys[i]);
    }
    return metadata;
}

// Counts deleted profile keys; settings written before no longer match the registry.
inline std::atomic<unsigned> KeysDeleted{0};

inline HRESULT WriteMetadata(const std::wstring& id, const Metadata& metadata)
{
    if (!ValidId(id))
    {
        return E_INVALIDARG;
    }
    if (!metadata.exists)
    {
        ++KeysDeleted;
        return HRESULT_FROM_WIN32(SettingsStore::DeleteTree(Key(id)));
    }
    SettingsStore::Batch batch;
    SettingsStore::Key key;
    auto result{SettingsStore::Create(Key(id), key)};
    for (int i{0}; (i < 3) && (result == ERROR_SUCCESS); ++i)
    {
        const auto& value{metadata.text[i]};
        result = value.empty() ? key.Delete(MetadataKeys[i])
                               : key.Set(MetadataKeys[i],
                                         REG_SZ,
                                         value.c_str(),
                                         static_cast<DWORD>((value.size() + 1U) * sizeof(wchar_t)));
    }
    return HRESULT_FROM_WIN32(result);
}

[[nodiscard]] inline std::vector<Device> All()
{
    auto devices{Connected()};
    for (const auto& id : StoredIds())
    {
        if (std::any_of(devices.begin(), devices.end(), [&](Device& d) { return d.id == id; }))
        {
            continue;
        }
        SettingsStore::Key key(L"Displays\\" + id);
        devices.push_back({id, ReadString(key, L"DeviceName"), ReadString(key, L"DeviceIdentity"), nullptr, false});
    }
    for (auto& device : devices)
    {
        SettingsStore::Key key;
        if (SettingsStore::Open(Key(device.id), key) == ERROR_SUCCESS)
        {
            const auto alias{ReadString(key, L"DisplayName")};
            if (!alias.empty())
            {
                device.name = alias;
            }
        }
    }
    return devices;
}

[[nodiscard]] inline HRESULT Rename(const std::wstring& id, std::wstring name)
{
    if (!ValidId(id))
    {
        return E_INVALIDARG;
    }
    const auto first{name.find_first_not_of(L" \t\r\n")};
    if (first == name.npos)
    {
        return E_INVALIDARG;
    }
    name = name.substr(first, name.find_last_not_of(L" \t\r\n") - first + 1);
    if ((name.size() > 80U) || (std::any_of(name.begin(), name.end(), [](const wchar_t c) { return c < 32; })))
    {
        return E_INVALIDARG;
    }
    SettingsStore::Key key;
    auto result{SettingsStore::Open(Key(id), key)};
    if (result == ERROR_SUCCESS)
    {
        result =
            key.Set(L"DisplayName", REG_SZ, name.c_str(), static_cast<DWORD>((name.size() + 1U) * sizeof(wchar_t)));
    }
    return HRESULT_FROM_WIN32(result);
}
} // namespace DisplayProfiles
