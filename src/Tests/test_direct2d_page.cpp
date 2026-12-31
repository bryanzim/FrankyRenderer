// A build label as Tools/build_label.py writes it for a test build.
#if __has_include("BuildLabel.h")
#include "BuildLabel.h"
#endif
#ifndef FRANKY_BUILD_LABEL
#define FRANKY_BUILD_LABEL L"Test 20261114-1200 abc1234+"
#endif

#include "Settings/Settings.h"
#include "UI/Direct2DFrame.h"

#ifdef _WIN32
#include <Windows.h>
#include <ocidl.h>
#include <wrl/client.h>
#endif

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using Microsoft::WRL::ComPtr;

static void Check(const HRESULT hr, const char* const label)
{
    if (FAILED(hr))
    {
        std::printf("FAIL %s: %08X\n", label, static_cast<unsigned>(hr));
        std::exit(1);
    }
}

class SettingsMock final : public IPlaceboSettings
{
    std::atomic<ULONG> references{1U};

  public:
    PlaceboSettings settings;
    unsigned writes{0U};

    STDMETHODIMP QueryInterface(REFIID id, void** out) override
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

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++references;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        auto n{--references};
        if (!n)
        {
            delete this;
        }
        return n;
    }

    STDMETHODIMP GetSettings(PlaceboSettings* out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = settings;
        return S_OK;
    }

    STDMETHODIMP SetSettings(PlaceboSettings* const in) override
    {
        if (!in)
        {
            return E_POINTER;
        }
        settings = *in;
        ++writes;
        return S_OK;
    }

    STDMETHODIMP GetStatus([[maybe_unused]] PlaceboStatus* const out) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP ReadPixels([[maybe_unused]] const int width,
                            [[maybe_unused]] const int height,
                            [[maybe_unused]] BYTE* const rgba,
                            [[maybe_unused]] const SIZE_T bytes) override
    {
        return E_NOTIMPL;
    }
};

class Site final : public IPropertyPageSite
{
    std::atomic<ULONG> references{1U};

  public:
    STDMETHODIMP QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if ((id != IID_IUnknown) && (id != IID_IPropertyPageSite))
        {
            return E_NOINTERFACE;
        }
        *out = static_cast<IPropertyPageSite*>(this);
        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++references;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        auto n{--references};
        if (!n)
        {
            delete this;
        }
        return n;
    }

    STDMETHODIMP OnStatusChange([[maybe_unused]] const DWORD flags) override
    {
        return S_OK;
    }

    STDMETHODIMP GetLocaleID(LCID* out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = 0x409;
        return S_OK;
    }

    STDMETHODIMP GetPageContainer(IUnknown** out) override
    {
        if (out)
        {
            *out = nullptr;
        }
        return E_NOINTERFACE;
    }

    STDMETHODIMP TranslateAccelerator([[maybe_unused]] MSG* const message) override
    {
        return S_FALSE;
    }
};

int wmain(int argc, wchar_t** argv)
{
    Check(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED), "COM");
    {
        INITCOMMONCONTROLSEX common{sizeof(common), ICC_TAB_CLASSES};
        ::InitCommonControlsEx(&common);

        struct Template
        {
            DLGTEMPLATE dialog;
            WORD menu, cls, title;
        } resource = {};

        resource.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
        resource.dialog.cx = 600;
        resource.dialog.cy = 400;
        const HWND host{::CreateDialogIndirectParamW(
            ::GetModuleHandleW(nullptr),
            &resource.dialog,
            nullptr,
            [](const HWND window, const UINT message, [[maybe_unused]] const WPARAM w, const LPARAM data) -> INT_PTR
            {
                if ((message == WM_NOTIFY) && (reinterpret_cast<NMHDR*>(data)->code == TCN_SELCHANGING))
                {
                    const auto frame{reinterpret_cast<Direct2DFrame*>(::GetWindowLongPtrW(window, DWLP_USER))};
                    if (frame)
                    {
                        frame->Detach();
                    }
                }
                return FALSE;
            },
            0)};
        if (!host)
        {
            return 10;
        }
        ::SetWindowLongPtrW(host,
                            GWL_EXSTYLE,
                            ::GetWindowLongPtrW(host, GWL_EXSTYLE) | WS_EX_TOOLWINDOW | WS_EX_DLGMODALFRAME |
                                WS_EX_CLIENTEDGE);
        const HWND wrapper{::CreateWindowExW(
            0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 15, 40, 850, 620, host, nullptr, nullptr, nullptr)};
        const HWND child{::CreateWindowExW(
            0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, 8, 8, 800, 600, wrapper, nullptr, nullptr, nullptr)};
        Direct2DFrame frame;
        frame.Attach(child); // Controls do not exist yet.
        const HWND tabs{::CreateWindowExW(
            0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE, 10, 10, 900, 650, host, nullptr, nullptr, nullptr)};
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<wchar_t*>(L"FrankyRenderer");
        TabCtrl_InsertItem(tabs, 0, &item);
        for (const int id : {IDOK, IDCANCEL})
        {
            ::CreateWindowExW(0,
                              L"BUTTON",
                              id == IDOK ? L"OK" : L"Cancel",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                              10,
                              680,
                              80,
                              30,
                              host,
                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                              nullptr,
                              nullptr);
        }
        ::SetWindowPos(host, nullptr, 0, 0, 380, 310, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        frame.Attach(child, SIZE{1040, 720});
        RECT r;
        ::GetWindowRect(child, &r);
        ::MapWindowPoints(nullptr, host, reinterpret_cast<POINT*>(&r), 2);
        RECT client;
        ::GetClientRect(host, &client);
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        ::GetMonitorInfoW(::MonitorFromWindow(host, MONITOR_DEFAULTTONEAREST), &monitor);
        RECT frameBounds;
        ::GetWindowRect(host, &frameBounds);
        const UINT dpi{::GetDpiForWindow(host)};
        if ((client.right < 640) || (client.bottom < 400) || (client.right > ::MulDiv(960, dpi, 96)) ||
            (frameBounds.right - frameBounds.left > (monitor.rcWork.right - monitor.rcWork.left) * 9 / 10) ||
            (frameBounds.bottom - frameBounds.top > (monitor.rcWork.bottom - monitor.rcWork.top) * 9 / 10))
        {
            return 15;
        }
        if (::GetWindowLongPtrW(host, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)
        {
            return 17;
        }
        if (::GetWindowLongPtrW(host, GWL_EXSTYLE) & (WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE))
        {
            return 19;
        }
        if ((::GetWindowLongPtrW(tabs, GWL_STYLE) & WS_VISIBLE) || r.left ||
            (r.top != ::MulDiv(36, static_cast<int>(::GetDpiForWindow(host)), 96)) || (r.right != client.right) ||
            (r.bottom >= client.bottom))
        {
            return 11;
        }
        const HWND close{::GetDlgItem(host, 0x7f10)};
        RECT closeBounds;
        ::GetClientRect(close, &closeBounds);
        if (!close || (closeBounds.right < ::MulDiv(48, static_cast<int>(::GetDpiForWindow(host)), 96)))
        {
            return 18;
        }
        {
            const HDC dc{::CreateCompatibleDC(nullptr)};
            BITMAPINFO bitmap{};
            bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bitmap.bmiHeader.biWidth = closeBounds.right;
            bitmap.bmiHeader.biHeight = -closeBounds.bottom;
            bitmap.bmiHeader.biPlanes = 1;
            bitmap.bmiHeader.biBitCount = 32;
            bitmap.bmiHeader.biCompression = BI_RGB;
            void* pixels{nullptr};
            const HBITMAP image{::CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &pixels, nullptr, 0)};
            const auto old{::SelectObject(dc, image)};
            DRAWITEMSTRUCT draw{};
            draw.CtlType = ODT_BUTTON;
            draw.CtlID = 0x7f10;
            draw.hwndItem = close;
            draw.hDC = dc;
            draw.rcItem = closeBounds;
            ::SendMessageW(host, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&draw));
            // The frame follows the menu theme (default Indigo in the test root).
            const auto palette{CurrentMenuPalette()};
            const auto frameColor{MenuColorRef(palette.app)};
            if (::GetPixel(dc, 1, 1) != frameColor)
            {
                return 20;
            }
            ::SendMessageW(close, WM_MOUSEMOVE, 0, MAKELPARAM(10, 10));
            ::SendMessageW(host, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&draw));
            if (::GetPixel(dc, 1, 1) != MenuColorRef(MixColor(palette.app, palette.textMain, .1f)))
            {
                return 21;
            }
            draw.itemState = ODS_SELECTED;
            ::SendMessageW(host, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&draw));
            if (::GetPixel(dc, 1, 1) != MenuColorRef(MixColor(palette.app, palette.textMain, .2f)))
            {
                return 22;
            }
            draw.itemState = 0;
            ::SendMessageW(close, WM_MOUSELEAVE, 0, 0);
            ::SendMessageW(host, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&draw));
            if (::GetPixel(dc, 1, 1) != frameColor)
            {
                return 23;
            }
            ::SelectObject(dc, old);
            ::DeleteObject(image);
            ::DeleteDC(dc);
            std::puts("PASS neutral gray close-button hover, press and mouse-leave colors");
        }
        std::array<wchar_t, 80U> title{};
        ::GetWindowTextW(host, title.data(), static_cast<int>(title.size()));
        const std::wstring expectedTitle{FRANKY_BUILD_LABEL[0] ? std::wstring(L"FrankyRenderer ") + FRANKY_BUILD_LABEL
                                                               : L"FrankyRenderer"};
        if (title.data() != expectedTitle)
        {
            return 12;
        }
        if ((::GetWindowLongPtrW(::GetDlgItem(host, IDOK), GWL_STYLE) & BS_TYPEMASK) != BS_OWNERDRAW)
        {
            return 13;
        }
        RECT cancel;
        ::GetWindowRect(::GetDlgItem(host, IDCANCEL), &cancel);
        ::MapWindowPoints(nullptr, host, reinterpret_cast<POINT*>(&cancel), 2);
        if (cancel.right != client.right - ::MulDiv(36, static_cast<int>(::GetDpiForWindow(host)), 96))
        {
            return 16;
        }
        ::SetWindowPos(child, nullptr, 15, 40, 800, 600, SWP_NOZORDER | SWP_NOACTIVATE);
        frame.Refresh();
        ::GetWindowRect(child, &r);
        ::MapWindowPoints(nullptr, host, reinterpret_cast<POINT*>(&r), 2);
        if (r.left || (r.top != ::MulDiv(36, static_cast<int>(::GetDpiForWindow(host)), 96)))
        {
            return 14;
        }
        frame.Detach();
        item.pszText = const_cast<wchar_t*>(L"Pin Info");
        TabCtrl_InsertItem(tabs, 1, &item);
        frame.Attach(child, SIZE{1040, 720});
        ::GetWindowRect(child, &r);
        ::MapWindowPoints(nullptr, host, reinterpret_cast<POINT*>(&r), 2);
        if ((::GetWindowLongPtrW(tabs, GWL_STYLE) & WS_VISIBLE) || (TabCtrl_GetItemCount(tabs) != 2) ||
            (r.top != ::MulDiv(36, static_cast<int>(::GetDpiForWindow(host)), 96)) ||
            (::GetWindowLongPtrW(host, GWL_STYLE) & WS_CAPTION))
        {
            return 23;
        }
        RECT expected;
        ::GetWindowRect(host, &expected);
        TabCtrl_SetCurSel(tabs, 1);
        TabCtrl_SetCurFocus(tabs, 1);
        ::SendMessageW(tabs, WM_KEYDOWN, VK_RIGHT, 0);
        RECT pinTab;
        TabCtrl_GetItemRect(tabs, 1, &pinTab);
        const LPARAM point{MAKELPARAM((pinTab.left + pinTab.right) / 2, (pinTab.top + pinTab.bottom) / 2)};
        ::SendMessageW(tabs, WM_LBUTTONDOWN, MK_LBUTTON, point);
        ::SendMessageW(tabs, WM_LBUTTONUP, 0, point);
        if ((TabCtrl_GetCurSel(tabs) != 0) || ::SendMessageW(host, PSM_SETCURSEL, 1, 0))
        {
            return 24;
        }
        NMHDR changing{tabs, 0, TCN_SELCHANGING};
        if (!::SendMessageW(host, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&changing)))
        {
            return 25;
        }
        for (int i{0}; i < 3; ++i)
        {
            // Reproduce MPC-BE moving its property sheet after activation.
            ::SetWindowPos(host, nullptr, 0, 0, 560, 1400, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            RECT actual;
            ::GetWindowRect(host, &actual);
            if ((actual.right - actual.left != expected.right - expected.left) ||
                (actual.bottom - actual.top != expected.bottom - expected.top))
            {
                return 26;
            }
            ::GetWindowRect(child, &r);
            ::MapWindowPoints(nullptr, host, reinterpret_cast<POINT*>(&r), 2);
            ::GetClientRect(host, &client);
            if (r.left || (r.top != ::MulDiv(36, static_cast<int>(::GetDpiForWindow(host)), 96)) ||
                (r.right != client.right))
            {
                return 27;
            }
        }
        if (!(::GetWindowLongPtrW(host, GWL_STYLE) & WS_THICKFRAME))
        {
            return 29;
        }
        ::GetWindowRect(host, &expected);
        const int midX{(expected.left + expected.right) / 2};
        const int midY{(expected.top + expected.bottom) / 2};

        struct Edge
        {
            int x, y, hit;
        };

        const std::array<Edge, 8U> edges{{{expected.left + 1, midY, HTLEFT},
                                          {expected.right - 1, midY, HTRIGHT},
                                          {midX, expected.top + 1, HTTOP},
                                          {midX, expected.bottom - 1, HTBOTTOM},
                                          {expected.left + 1, expected.top + 1, HTTOPLEFT},
                                          {expected.right - 1, expected.top + 1, HTTOPRIGHT},
                                          {expected.left + 1, expected.bottom - 1, HTBOTTOMLEFT},
                                          {expected.right - 1, expected.bottom - 1, HTBOTTOMRIGHT}}};
        for (const auto& edge : edges)
        {
            if (::SendMessageW(host, WM_NCHITTEST, 0, MAKELPARAM(edge.x, edge.y)) != edge.hit)
            {
                return 32;
            }
        }
        std::puts("PASS mouse resize hit testing on all four edges and corners");
        const HWND grip{::GetDlgItem(host, 0x7f11)};
        if (!grip)
        {
            return 33;
        }
        const int gripWidth{static_cast<int>(expected.right - expected.left)};
        const int gripHeight{static_cast<int>(expected.bottom - expected.top)};
        ::SendMessageW(grip, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
        ::SendMessageW(grip, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(25, 20));
        ::SendMessageW(grip, WM_LBUTTONUP, 0, MAKELPARAM(25, 20));
        ::GetWindowRect(host, &expected);
        if ((expected.right - expected.left != gripWidth + 20) || (expected.bottom - expected.top != gripHeight + 15))
        {
            return 34;
        }
        std::puts("PASS resize grip handles mouse down, movement and release through the frame host");
        const std::array<int, 8U> directions{
            HTBOTTOMRIGHT, HTLEFT, HTRIGHT, HTTOP, HTBOTTOM, HTTOPLEFT, HTTOPRIGHT, HTBOTTOMLEFT};
        for (int index{0}; index < 8; ++index)
        {
            const HWND handle{::GetDlgItem(host, 0x7f11 + index)};
            if (!handle)
            {
                return 35;
            }
            RECT before;
            ::GetWindowRect(host, &before);
            RECT wanted{before};
            const int direction{directions[static_cast<std::size_t>(index)]};
            int dx{0}, dy{0};
            if ((direction == HTLEFT) || (direction == HTTOPLEFT) || (direction == HTBOTTOMLEFT))
            {
                wanted.left += dx = 10;
            }
            if ((direction == HTRIGHT) || (direction == HTTOPRIGHT) || (direction == HTBOTTOMRIGHT))
            {
                wanted.right += dx = -10;
            }
            if ((direction == HTTOP) || (direction == HTTOPLEFT) || (direction == HTTOPRIGHT))
            {
                wanted.top += dy = 10;
            }
            if ((direction == HTBOTTOM) || (direction == HTBOTTOMLEFT) || (direction == HTBOTTOMRIGHT))
            {
                wanted.bottom += dy = -10;
            }
            ::SendMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(2, 2));
            ::SendMessageW(handle, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(2 + dx, 2 + dy));
            ::SendMessageW(handle, WM_LBUTTONUP, 0, MAKELPARAM(2 + dx, 2 + dy));
            RECT actual;
            ::GetWindowRect(host, &actual);
            if (!EqualRect(&wanted, &actual))
            {
                std::printf("FAIL resize direction %d\n", direction);
                return 36;
            }
            // The real outer border sends non-client input to the frame,
            // rather than client input to one of the inner handle windows.
            before = actual;
            wanted = before;
            POINT start{(before.left + before.right) / 2, (before.top + before.bottom) / 2};
            if ((direction == HTLEFT) || (direction == HTTOPLEFT) || (direction == HTBOTTOMLEFT))
            {
                start.x = before.left + 1;
                wanted.left += dx;
            }
            if ((direction == HTRIGHT) || (direction == HTTOPRIGHT) || (direction == HTBOTTOMRIGHT))
            {
                start.x = before.right - 1;
                wanted.right += dx;
            }
            if ((direction == HTTOP) || (direction == HTTOPLEFT) || (direction == HTTOPRIGHT))
            {
                start.y = before.top + 1;
                wanted.top += dy;
            }
            if ((direction == HTBOTTOM) || (direction == HTBOTTOMLEFT) || (direction == HTBOTTOMRIGHT))
            {
                start.y = before.bottom - 1;
                wanted.bottom += dy;
            }
            const auto hit{::SendMessageW(host, WM_NCHITTEST, 0, MAKELPARAM(start.x, start.y))};
            if (hit != direction)
            {
                return 38;
            }
            ::SendMessageW(host, WM_NCLBUTTONDOWN, hit, MAKELPARAM(start.x, start.y));
            if (::GetCapture() != host)
            {
                return 39;
            }
            POINT moved{start.x + dx, start.y + dy};
            ::ScreenToClient(host, &moved);
            ::SendMessageW(host, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(moved.x, moved.y));
            ::SendMessageW(host, WM_LBUTTONUP, 0, 0);
            ::GetWindowRect(host, &actual);
            if (!EqualRect(&wanted, &actual))
            {
                std::printf("FAIL outer border resize direction %d\n", direction);
                return 40;
            }
        }
        ::GetWindowRect(host, &expected);
        std::puts("PASS all eight resize handles move only their own edges, keeping opposite edges anchored");
        std::puts("PASS outer border hit, mouse down, captured movement and release for all eight directions");
        {
            const HDC dc{::CreateCompatibleDC(nullptr)};
            const HBITMAP bitmap{::CreateBitmap(2, 2, 1, 32, nullptr)};
            const auto previous{::SelectObject(dc, bitmap)};
            const HWND titleControl{::FindWindowExW(host, nullptr, L"STATIC", L"FrankyRenderer")};
            if (!titleControl)
            {
                return 41;
            }
            for (const HWND container : {child,
                                         wrapper,
                                         ::GetDlgItem(host, 0x7f10),
                                         ::GetDlgItem(host, IDOK),
                                         ::GetDlgItem(host, IDCANCEL),
                                         titleControl})
            {
                ::SetPixel(dc, 0, 0, RGB(255, 255, 255));
                if ((!::SendMessageW(container, WM_ERASEBKGND, reinterpret_cast<WPARAM>(dc), 0)) ||
                    (::GetPixel(dc, 0, 0) != MenuColorRef(CurrentMenuPalette().app)))
                {
                    std::printf("FAIL erase background for %s control %d: %08lX\n",
                                container == titleControl ? "title"
                                : container == child      ? "page"
                                : container == wrapper    ? "wrapper"
                                                          : "button",
                                ::GetDlgCtrlID(container),
                                ::GetPixel(dc, 0, 0));
                    return 37;
                }
            }
            ::SelectObject(dc, previous);
            ::DeleteObject(bitmap);
            ::DeleteDC(dc);
        }
        std::puts("PASS intermediate page containers erase with the menu background");
        std::puts("PASS close, OK, Cancel and title erase with the menu background");
        {
            const HWND chromeTitle{::FindWindowExW(host, nullptr, L"STATIC", L"FrankyRenderer")};
            if (::GetWindowLongPtrW(chromeTitle, GWL_EXSTYLE) & WS_EX_TRANSPARENT)
            {
                return 42;
            }
            const auto pixelsFor{
                [](const HWND control)
                {
                    RECT rect;
                    ::GetClientRect(control, &rect);
                    BITMAPINFO info{};
                    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    info.bmiHeader.biWidth = rect.right;
                    info.bmiHeader.biHeight = -rect.bottom;
                    info.bmiHeader.biPlanes = 1;
                    info.bmiHeader.biBitCount = 32;
                    info.bmiHeader.biCompression = BI_RGB;
                    const HDC dc{::CreateCompatibleDC(nullptr)};
                    void* pixels{nullptr};
                    const HBITMAP image{::CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0)};
                    const auto previous{::SelectObject(dc, image)};
                    const std::size_t count{static_cast<std::size_t>(rect.right) * rect.bottom};
                    std::fill_n(static_cast<DWORD*>(pixels), count, 0x00ff00ffU);
                    ::SendMessageW(control, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
                    ::GdiFlush();
                    std::vector<DWORD> result(static_cast<DWORD*>(pixels), static_cast<DWORD*>(pixels) + count);
                    ::SelectObject(dc, previous);
                    ::DeleteObject(image);
                    ::DeleteDC(dc);
                    return result;
                }};
            const std::array<HWND, 4U> controls{
                ::GetDlgItem(host, IDOK), ::GetDlgItem(host, IDCANCEL), ::GetDlgItem(host, 0x7f10), chromeTitle};
            std::vector<std::vector<DWORD>> before;
            for (const HWND control : controls)
            {
                before.push_back(pixelsFor(control));
                if (std::find(before.back().begin(), before.back().end(), 0x00ff00ffU) != before.back().end())
                {
                    return 43;
                }
            }
            ::SendMessageW(host, WM_ENTERSIZEMOVE, 0, 0);
            RECT bounds;
            ::GetWindowRect(host, &bounds);
            ::SetWindowPos(
                host, nullptr, bounds.left + 2, bounds.top + 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            ::SendMessageW(host, WM_EXITSIZEMOVE, 0, 0);
            for (int i{0}; i < 4; ++i)
            {
                if (pixelsFor(controls[i]) != before[static_cast<std::size_t>(i)])
                {
                    return 44;
                }
            }
            const auto gripPixels{pixelsFor(::GetDlgItem(host, 0x7f11))};
            if (!std::all_of(gripPixels.begin(),
                             gripPixels.end(),
                             [&](const DWORD pixel) { return pixel == gripPixels.front(); }))
            {
                return 45;
            }
            std::puts(
                "PASS complete chrome rendering remains identical after movement; opaque title and no visible grip");
        }
        ::SendMessageW(host, WM_ENTERSIZEMOVE, 0, 0);
        const int resizedWidth{std::min(static_cast<int>(expected.right - expected.left) + 70,
                                        static_cast<int>(monitor.rcWork.right - monitor.rcWork.left))};
        const int resizedHeight{std::min(static_cast<int>(expected.bottom - expected.top) + 40,
                                         static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top))};
        ::SetWindowPos(host, nullptr, 0, 0, resizedWidth, resizedHeight, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        ::GetWindowRect(host, &expected);
        if ((expected.right - expected.left != resizedWidth) || (expected.bottom - expected.top != resizedHeight))
        {
            return 30;
        }
        ::SendMessageW(host, WM_EXITSIZEMOVE, 0, 0);
        frame.Detach();
        Direct2DFrame reopened;
        reopened.Attach(child, SIZE{1040, 720});
        RECT restored;
        ::GetWindowRect(host, &restored);
        if ((std::abs((restored.right - restored.left) - resizedWidth) > 1) ||
            (std::abs((restored.bottom - restored.top) - resizedHeight) > 1))
        {
            std::printf("FAIL restored window: wanted %d x %d, got %ld x %ld\n",
                        resizedWidth,
                        resizedHeight,
                        restored.right - restored.left,
                        restored.bottom - restored.top);
            return 31;
        }
        reopened.Detach();
        std::puts("PASS interactive resize survives host layout changes and restores in a new frame");
        TabCtrl_SetCurSel(tabs, 1);
        if (!(::GetWindowLongPtrW(tabs, GWL_STYLE) & WS_VISIBLE) || (TabCtrl_GetCurSel(tabs) != 1))
        {
            return 28;
        }
        ::DestroyWindow(host);
        std::puts(
            "PASS modal frame: hidden single tab, edge-to-edge page, dark buttons, correct title and layout refresh");
        std::puts("PASS shared frame: extra tabs hidden, page navigation blocked, stable host sizing and clean detach");
    }
    if ((argc > 1) && !std::wcscmp(argv[1], L"--registered"))
    {
        ComPtr<IPropertyPage> page;
        Check(::CoCreateInstance(CLSID_FrankyDirect2DPage, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&page)),
              "registered Direct2D property page");
        std::puts("PASS registered Direct2D settings page");
        return 0;
    }
    std::array<wchar_t, 32768U> exe{};
    ::GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    std::wstring path{exe.data()};
    path.resize(path.find_last_of(L'\\') + 1);
    path += L"FrankyRenderer.ax";
    for (int i{1}; i + 1 < argc; ++i)
    {
        if (!std::wcscmp(argv[i], L"--dll"))
        {
            path = argv[++i];
        }
    }
    // Other files stay under an empty APPDATA instead of the user's.
    std::array<wchar_t, MAX_PATH> temp{};
    ::GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
    const auto appData{std::wstring(temp.data()) + L"FrankyPageTest" + std::to_wstring(::GetCurrentProcessId())};
    ::SetEnvironmentVariableW(L"APPDATA", appData.c_str());
    // Content profiles live in the settings (the runner's own registry key).
    const auto profiles{SettingsStore::Root() + L"\\Profiles"};
    const auto text{[](const std::wstring& value)
                    {
                        const auto bytes{reinterpret_cast<const BYTE*>(value.c_str())};
                        return SettingsStore::Value{
                            REG_SZ, std::vector<BYTE>(bytes, bytes + (value.size() + 1U) * sizeof(wchar_t))};
                    }};
    SettingsStore::Node animeProfile;
    animeProfile.keys[L"Anime"].values[L"Folders"] = text(L"D:\\Anime");
    animeProfile.keys[L"Anime"].values[L"Monitors"] = text(L"");
    for (int repeat{0}; repeat < 3; ++repeat)
    {
        SettingsStore::ReplaceSubtree(profiles, animeProfile);
        const HMODULE dll{::LoadLibraryExW(
            path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)};
        if (!dll)
        {
            std::printf("FAIL load %lu\n", ::GetLastError());
            return 1;
        }
        using Getter = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
        const auto getter{reinterpret_cast<Getter>(::GetProcAddress(dll, "DllGetClassObject"))};
        ComPtr<IClassFactory> factory;
        Check(getter(CLSID_FrankyDirect2DPage, IID_PPV_ARGS(&factory)), "page factory");
        ComPtr<IPropertyPage> page;
        Check(factory->CreateInstance(nullptr, IID_PPV_ARGS(&page)), "page object");
        ComPtr<SettingsMock> mock;
        mock.Attach(new SettingsMock);
        ComPtr<Site> site;
        site.Attach(new Site);
        Check(page->SetPageSite(site.Get()), "page site");
        IUnknown* object{mock.Get()};
        Check(page->SetObjects(1, &object), "connect");
        PROPPAGEINFO info{};
        info.cb = sizeof(info);
        Check(page->GetPageInfo(&info), "resource and title");
        if (!info.pszTitle || (info.size.cx < 500))
        {
            return 2;
        }
        ::CoTaskMemFree(info.pszTitle);
        ::CoTaskMemFree(info.pszDocString);
        ::CoTaskMemFree(info.pszHelpFile);
        const HWND parent{::CreateWindowExW(0,
                                            L"STATIC",
                                            L"Hidden Direct2D integration test",
                                            WS_POPUP,
                                            -10000,
                                            -10000,
                                            1100,
                                            800,
                                            nullptr,
                                            nullptr,
                                            ::GetModuleHandleW(nullptr),
                                            nullptr)};
        if (!parent)
        {
            return 3;
        }
        RECT bounds{0, 0, 1100, 800};
        Check(page->Activate(parent, &bounds, FALSE), "activate hidden page");
        const HWND dialog{::GetWindow(parent, GW_CHILD)};
        const HWND view{::FindWindowExW(dialog, nullptr, L"FrankyDirect2DSettingsHost", nullptr)};
        if (!view)
        {
            return 4;
        }
        ::SendMessageW(dialog, WM_APP + 302, 0, 0);
        Check(page->Apply(), "apply settings before playback");
        if (!DisplayProfiles::ValidId(mock->settings.displayProfile.data()))
        {
            std::puts("FAIL pre-playback page applies unassigned settings");
            return 24;
        }
        std::puts("PASS pre-playback settings page applies a display profile");
        // Closing an uncommitted host must restore the captured opening state,
        // the content profiles included.
        auto changed{mock->settings};
        changed.brightness = .125f;
        Check(mock->SetSettings(&changed), "simulate settings preview through interface");
        auto changedProfiles{animeProfile};
        changedProfiles.keys[L"Anime"].values[L"Folders"] = text(L"");
        std::string saturation{"Renderer.saturation=1.5\n"};
        changedProfiles.keys[L"Anime"].values[L"Overrides"] = {REG_BINARY,
                                                               std::vector<BYTE>(saturation.begin(), saturation.end())};
        changedProfiles.keys[L"New"].values[L"Folders"] = text(L"");
        SettingsStore::ReplaceSubtree(profiles, changedProfiles);
        Check(page->Deactivate(), "deactivate");
        ::DestroyWindow(parent);
        if ((mock->settings.brightness != 0U) || (mock->writes < 2U))
        {
            std::puts("FAIL cancel restoration");
            return 5;
        }
        const auto restored{SettingsStore::Subtree(profiles)};
        if ((restored.keys.size() != 1U) || !restored.keys.count(L"Anime") ||
            (restored.keys.at(L"Anime").values != animeProfile.keys.at(L"Anime").values))
        {
            std::puts("FAIL cancel restores content profiles");
            return 25;
        }
        Check(page->SetObjects(0, nullptr), "disconnect");
        Check(page->SetPageSite(nullptr), "detach site");
        page.Reset();
        factory.Reset();
        ::FreeLibrary(dll);
    }
    ::CoUninitialize();
    std::error_code error;
    std::filesystem::remove_all(appData, error);
    std::puts(
        "PASS Direct2D page factory, resources, hidden activation, cancel restoration (profiles too) and repeated "
        "DLL unload/reload");
    return 0;
}
