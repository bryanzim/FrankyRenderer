// FrankyRenderer native registration integration test. GPL-3.0-or-later.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifdef _WIN32
#include <Windows.h>
#include <dshow.h>
#endif

#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>

static void Require(const bool ok, const char* const text)
{
    if (!ok)
    {
        throw std::runtime_error(text);
    }
}

[[nodiscard]] static std::wstring Read(const HKEY root, const std::wstring& key)
{
    std::array<wchar_t, 32768U> value{};
    DWORD size{static_cast<DWORD>(value.size() * sizeof(wchar_t))};
    const auto result{::RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, value.data(), &size)};
    return result == ERROR_SUCCESS ? value.data() : L"";
}

static void Write(const HKEY root, const std::wstring& key, const std::wstring& value)
{
    Require(::RegSetKeyValueW(root,
                              key.c_str(),
                              nullptr,
                              REG_SZ,
                              value.c_str(),
                              static_cast<DWORD>((value.size() + 1U) * sizeof(wchar_t))) == ERROR_SUCCESS,
            "write disposable registration fixture");
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2)
    {
        return 2;
    }
    Require(SUCCEEDED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize COM");
    IFilterMapper2* mapper{nullptr};
    Require(SUCCEEDED(::CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mapper))),
            "preload system filter mapper");
    const HMODULE module{
        ::LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)};
    if (!module)
    {
        return 3;
    }
    using Registration = HRESULT(WINAPI*)();
    const auto install{reinterpret_cast<Registration>(::GetProcAddress(module, "DllRegisterServer"))};
    const auto remove{reinterpret_cast<Registration>(::GetProcAddress(module, "DllUnregisterServer"))};
    if (!install || !remove)
    {
        return 4;
    }

    GUID unique;
    ::CoCreateGuid(&unique);
    std::array<wchar_t, 40U> id{};
    ::StringFromGUID2(unique, id.data(), static_cast<int>(id.size()));
    const std::wstring path{std::wstring(L"Software\\FrankyTests\\NativeRegistration-") + id.data()};
    HKEY fixture{nullptr}, classes{nullptr}, machine{nullptr}, user{nullptr};
    const auto create{
        [](const HKEY parent, const wchar_t* const key, HKEY* const out)
        {
            Require(::RegCreateKeyExW(parent, key, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, out, nullptr) ==
                        ERROR_SUCCESS,
                    "create disposable registry root");
        }};
    create(HKEY_CURRENT_USER, path.c_str(), &fixture);
    create(fixture, L"Classes", &classes);
    create(fixture, L"Machine", &machine);
    create(fixture, L"User", &user);
    const std::wstring own{L"{B864E92A-1BDF-4DA1-9004-CBF467DF239A}"};
    const std::wstring page{L"{19A4F3E2-F52E-4DBE-9167-332E7C38E80C}"};
    const std::wstring alias{L"{71F080AA-8661-4093-B15E-4F6903E77D0A}"};
    using Getter = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
    const auto getter{reinterpret_cast<Getter>(::GetProcAddress(module, "DllGetClassObject"))};
    Require(getter != nullptr, "class factory export");
    CLSID ownId{}, aliasId{};
    Require(SUCCEEDED(::CLSIDFromString(own.c_str(), &ownId)) && SUCCEEDED(::CLSIDFromString(alias.c_str(), &aliasId)),
            "renderer IDs");
    IClassFactory* factory{nullptr};
    Require((SUCCEEDED(getter(ownId, IID_IClassFactory, reinterpret_cast<void**>(&factory)))) && factory,
            "native renderer factory available");
    factory->Release();
    factory = nullptr;
    Require((getter(aliasId, IID_IClassFactory, reinterpret_cast<void**>(&factory)) == CLASS_E_CLASSNOTAVAILABLE) &&
                !factory,
            "MPCVR compatibility factory absent");
    const std::wstring original{L"C:\\OriginalMPCVR\\MpcVideoRenderer64.ax"};
    const std::wstring category{L"CLSID\\{083863F1-70DE-11D0-BD40-00A0C911CE86}\\Instance\\"};
    Write(classes, L"CLSID\\" + alias + L"\\InprocServer32", original);
    Write(classes, category + alias, L"Original MPCVR category marker");
    bool redirectedClasses{false}, redirectedMachine{false}, redirectedUser{false};
    int result{0};
    try
    {
        // Every standard registry root used by the DLL is redirected in this
        // process. The user's COM registrations cannot be changed by this test.
        Require(::RegOverridePredefKey(HKEY_CLASSES_ROOT, classes) == ERROR_SUCCESS, "redirect classes");
        redirectedClasses = true;
        Require(::RegOverridePredefKey(HKEY_LOCAL_MACHINE, machine) == ERROR_SUCCESS, "redirect machine");
        redirectedMachine = true;
        Require(::RegOverridePredefKey(HKEY_CURRENT_USER, user) == ERROR_SUCCESS, "redirect user");
        redirectedUser = true;
        for (int repeat{0}; repeat < 2; ++repeat)
        {
            const HRESULT hr{install()};
            std::printf("DllRegisterServer: %08lX\n", hr);
            Require(SUCCEEDED(hr), "register in disposable registry");
            Require(!::_wcsicmp(Read(classes, L"CLSID\\" + own + L"\\InprocServer32").c_str(), argv[1]),
                    "dedicated renderer registered to new AX filename");
            Require(!::_wcsicmp(Read(classes, L"CLSID\\" + page + L"\\InprocServer32").c_str(), argv[1]),
                    "settings page registered to new AX filename");
            Require(Read(classes, L"CLSID\\" + alias + L"\\InprocServer32") == original,
                    "original MPCVR registration unchanged");
            Require(Read(classes, category + alias) == L"Original MPCVR category marker",
                    "original MPCVR category unchanged");
            HKEY entry{nullptr};
            Require(::RegOpenKeyExW(classes, (category + own).c_str(), 0, KEY_READ, &entry) == ERROR_SUCCESS,
                    "dedicated renderer listed in DirectShow category");
            ::RegCloseKey(entry);
        }
        Require(SUCCEEDED(remove()), "unregister native renderer");
        Require(Read(classes, L"CLSID\\" + own + L"\\InprocServer32").empty(), "dedicated renderer removed");
        Require(Read(classes, L"CLSID\\" + page + L"\\InprocServer32").empty(), "settings page removed");
        Require(Read(classes, L"CLSID\\" + alias + L"\\InprocServer32") == original,
                "uninstall preserves original MPCVR");
        Require(Read(classes, category + alias) == L"Original MPCVR category marker",
                "uninstall preserves original MPCVR category");
        std::puts("PASS actual native registration/unregistration, new AX filename and original MPCVR coexistence");
    }
    catch (std::exception& error)
    {
        std::printf("FAIL native registration: %s\n", error.what());
        result = 1;
    }
    if (redirectedUser)
    {
        ::RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
    }
    if (redirectedMachine)
    {
        ::RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
    }
    if (redirectedClasses)
    {
        ::RegOverridePredefKey(HKEY_CLASSES_ROOT, nullptr);
    }
    ::RegCloseKey(user);
    ::RegCloseKey(machine);
    ::RegCloseKey(classes);
    ::RegCloseKey(fixture);
    ::RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    mapper->Release();
    ::FreeLibrary(module);
    ::CoUninitialize();
    return result;
}
