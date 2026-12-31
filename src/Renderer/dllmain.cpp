#include "Renderer/Filter.h"
#include "UI/Direct2DSettingsPage.h"
#include "UI/LegacyPropertyPages.h"

#include <array>

template <class T> static CUnknown* WINAPI Create(IUnknown* const outer, HRESULT* hr)
{
    *hr = S_OK;
    auto object{new (std::nothrow) T(outer, hr)};
    if (!object)
    {
        *hr = E_OUTOFMEMORY;
    }
    return object;
}

static const std::array<AMOVIESETUP_MEDIATYPE, 1U> types{{{&MEDIATYPE_Video, &GUID_NULL}}};
static const std::array<AMOVIESETUP_PIN, 1U> pins{
    {{const_cast<LPWSTR>(L"Input"), FALSE, FALSE, FALSE, FALSE, &CLSID_NULL, nullptr, 1, types.data()}}};
static const AMOVIESETUP_FILTER filter{
    &CLSID_RegisteredRenderer, RendererFilterName, MERIT_DO_NOT_USE, 1, pins.data(), CLSID_LegacyAmFilterCategory};
CFactoryTemplate g_Templates[]{
    {L"FrankyRenderer Settings", &CLSID_FrankyDirect2DPage, Create<Direct2DSettingsPage>, nullptr, nullptr},
    {RendererFilterName, &CLSID_RegisteredRenderer, Create<Renderer>, nullptr, &filter}};

int g_cTemplates{static_cast<int>(std::size(g_Templates))};

[[nodiscard]] static HRESULT RemoveObsoleteFilterCategory()
{
    // Earlier builds omitted the explicit category required by these BaseClasses
    // and registered under GUID_NULL. MPC-BE enumerates LegacyAmFilterCategory.
    const HRESULT initialized{::CoInitialize(nullptr)};
    if (FAILED(initialized) && (initialized != RPC_E_CHANGED_MODE))
    {
        return initialized;
    }
    IFilterMapper2* mapper{nullptr};
    HRESULT hr{::CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mapper))};
    if (SUCCEEDED(hr))
    {
        hr = mapper->UnregisterFilter(&GUID_NULL, nullptr, CLSID_RegisteredRenderer);
        mapper->Release();
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        {
            hr = S_OK;
        }
    }
    if (SUCCEEDED(initialized))
    {
        ::CoUninitialize();
    }
    if (SUCCEEDED(hr))
    {
        std::array<wchar_t, 32768U> module{};
        const auto length{::GetModuleFileNameW(g_hInst, module.data(), static_cast<DWORD>(module.size()))};
        if (!length || (length >= module.size()))
        {
            return E_FAIL;
        }
        hr = LegacyPropertyPages::RemoveOwned(HKEY_CLASSES_ROOT, module.data());
    }
    return hr;
}

STDAPI DllRegisterServer()
{
    const HRESULT hr{::AMovieDllRegisterServer2(TRUE)};
    return FAILED(hr) ? hr : RemoveObsoleteFilterCategory();
}

STDAPI DllUnregisterServer()
{
    const HRESULT hr{::AMovieDllRegisterServer2(FALSE)};
    return FAILED(hr) ? hr : RemoveObsoleteFilterCategory();
}

extern "C" BOOL WINAPI DllEntryPoint(const HINSTANCE instance, const ULONG reason, const LPVOID reserved);

BOOL WINAPI DllMain(const HINSTANCE instance, const DWORD reason, const LPVOID reserved)
{
    return DllEntryPoint(instance, reason, reserved);
}
