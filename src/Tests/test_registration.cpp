#include "UI/LegacyPropertyPages.h"

#include <array>
#include <cstdio>
#include <cwchar>
#include <stdexcept>

static void Require(const bool ok, const char* const text)
{
    if (!ok)
    {
        throw std::runtime_error(text);
    }
}

int main()
{
    GUID unique;
    if (FAILED(::CoCreateGuid(&unique)))
    {
        return 1;
    }
    std::array<wchar_t, 40U> guid{};
    ::StringFromGUID2(unique, guid.data(), static_cast<int>(guid.size()));
    const auto path{std::wstring(L"Software\\FrankyTests\\Registration-") + guid.data()};
    HKEY root{nullptr};
    if (::RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &root, nullptr))
    {
        return 1;
    }
    int result{0};
    try
    {
        const wchar_t* const own{L"C:\\Renderer\\FrankyRenderer.ax"};
        const wchar_t* const foreign{L"C:\\OtherInstallation\\FrankyRenderer.ax"};
        for (int i{0}; i < 9; ++i)
        {
            ::StringFromGUID2(LegacyPropertyPages::Ids[i], guid.data(), static_cast<int>(guid.size()));
            const auto key{std::wstring(L"CLSID\\") + guid.data() + L"\\InprocServer32"};
            const auto value{i == 1 ? foreign : own};
            Require(::RegSetKeyValueW(root,
                                      key.c_str(),
                                      nullptr,
                                      REG_SZ,
                                      value,
                                      static_cast<DWORD>((std::wcslen(value) + 1U) * sizeof(wchar_t))) == ERROR_SUCCESS,
                    "create fixture");
        }
        Require(SUCCEEDED(LegacyPropertyPages::RemoveOwned(root, L"c:\\renderer\\frankyrenderer.ax")),
                "remove owned registrations case insensitively");
        Require(SUCCEEDED(LegacyPropertyPages::RemoveOwned(root, own)), "idempotent cleanup");
        for (int i{0}; i < 9; ++i)
        {
            ::StringFromGUID2(LegacyPropertyPages::Ids[i], guid.data(), static_cast<int>(guid.size()));
            const auto key{std::wstring(L"CLSID\\") + guid.data()};
            HKEY found{nullptr};
            const auto status{::RegOpenKeyExW(root, key.c_str(), 0, KEY_READ, &found)};
            if (found)
            {
                ::RegCloseKey(found);
            }
            Require((status == ERROR_SUCCESS) == (i == 1), "retain foreign installation, remove only own old pages");
        }
        std::puts("PASS obsolete registration migration: ownership check, case insensitive paths, all nine pages, "
                  "repeat cleanup");
    }
    catch (std::exception& error)
    {
        std::printf("FAIL registration migration: %s\n", error.what());
        result = 1;
    }
    ::RegCloseKey(root);
    ::RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    return result;
}
