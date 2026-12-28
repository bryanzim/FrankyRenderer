// Plays a file through unregistered LAV Filters (src/deps/lavfilters) into the
// renderer and reports Ctrl+J and the picture at several places. Only via
// Tests/run_tests.py --play FILE, which gives it disposable settings.
//   test_file_playback FILE [--at 10,50,90] [--seconds 3] [--hw d3d11|dxva2|none]
//     [--dll FrankyRenderer.ax] [--lav DIR] [--pause-redraw] [--frame-modes] [--scenarios | --script STEPS]
// --scenarios checks the picture after fixed player steps; --script replays
// the steps run_tests.py --replay takes from a reporter's log.
#include "Renderer/Diagnostics.h"

#ifdef _WIN32
#include <Windows.h>
#include <d3d9.h>
#include <dshow.h>
#include <dvdmedia.h>
#include <dxgi1_4.h>
#include <dxva2api.h>
#include <evr9.h>
#include <initguid.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <wrl/client.h>
#endif

#include "DirectShow/Include/FilterInterfaces.h"
#include "deps/lavfilters/include/LAVSplitterSettings.h"
#include "deps/lavfilters/include/LAVVideoSettings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "strmiids.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "psapi.lib")

using Microsoft::WRL::ComPtr;

static constexpr CLSID CLSID_FrankyRenderer{
    0xb864e92a, 0x1bdf, 0x4da1, {0x90, 0x04, 0xcb, 0xf4, 0x67, 0xdf, 0x23, 0x9a}};
static constexpr CLSID CLSID_LAVSplitterSource{
    0xb98d13e7, 0x55db, 0x4385, {0xa3, 0x3d, 0x09, 0xfd, 0x1b, 0xa2, 0x63, 0x38}};
static constexpr CLSID CLSID_LAVVideo{0xee30215d, 0x164f, 0x4a92, {0xa4, 0xeb, 0x9d, 0x4c, 0x13, 0x39, 0x0f, 0x9f}};

static void Fail(const char* const what, const HRESULT hr = E_FAIL)
{
    std::printf("FAIL %s (%08lX)\n", what, static_cast<unsigned long>(hr));
    std::exit(1);
}

static void Check(const HRESULT hr, const char* const what)
{
    if (FAILED(hr))
    {
        Fail(what, hr);
    }
}

[[nodiscard]] static std::wstring Folder(const std::wstring& path)
{
    return path.substr(0, path.find_last_of(L"\\/") + 1);
}

// UTF-8 for the output: printf's %ls stops at the first character outside
// the C locale, such as the arrows and dots in the statistics.
[[nodiscard]] static std::string Utf8(const std::wstring& text)
{
    std::string out(
        ::WideCharToMultiByte(CP_UTF8, 0U, text.c_str(), static_cast<int>(text.size()), nullptr, 0U, nullptr, nullptr),
        0U);
    ::WideCharToMultiByte(CP_UTF8,
                          0U,
                          text.c_str(),
                          static_cast<int>(text.size()),
                          out.data(),
                          static_cast<int>(out.size()),
                          nullptr,
                          nullptr);
    return out;
}

[[nodiscard]] static std::wstring FullPath(const std::wstring& path)
{
    std::array<wchar_t, MAX_PATH> full{};
    const DWORD size{::GetFullPathNameW(path.c_str(), static_cast<DWORD>(full.size()), full.data(), nullptr)};
    return size && (size < full.size()) ? full.data() : path;
}

// A filter from a DLL that is not registered: its class factory directly.
// Subtitle streams of LAV Splitter (MEDIATYPE_Subtitle of the MPC sources).
static constexpr GUID MEDIATYPE_SubtitleStream{
    0xe487eb08, 0x6b26, 0x4be9, {0x9d, 0xd3, 0x99, 0x34, 0x34, 0xd3, 0x13, 0xfd}};
// Filters a player puts between decoder and renderer, as diagnostic logs name
// them: auto-loading DirectVobSub first (VSFilter, VSFilterMod, xy-VSFilter),
// then the plain DirectVobSub and XySubFilter.
static constexpr std::array<CLSID, 3U> BetweenFilters{
    {{0x9852a670, 0xf845, 0x491b, {0x9b, 0xe6, 0xeb, 0xd8, 0x41, 0xb8, 0xa6, 0x13}},
     {0x93a22e7a, 0x5091, 0x45ef, {0xba, 0x61, 0x6d, 0xa2, 0x61, 0x56, 0xa5, 0xd0}},
     {0x2dfcb782, 0xec20, 0x4a7c, {0xb5, 0x30, 0x45, 0x77, 0xad, 0xb3, 0x3f, 0x21}}}};

[[nodiscard]] static ComPtr<IBaseFilter> Create(const std::wstring& dll, const CLSID& id, const char* const name)
{
    // LAV loads its own FFmpeg next to it; players load LAV before the
    // renderer, so the renderer uses those as well, as here.
    const HMODULE module{::LoadLibraryExW(FullPath(dll).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)};
    if (!module)
    {
        std::printf("FAIL load %s from %s (%lu)\n", name, Utf8(dll).c_str(), ::GetLastError());
        std::exit(1);
    }
    using Getter = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
    const auto getter{reinterpret_cast<Getter>(::GetProcAddress(module, "DllGetClassObject"))};
    if (!getter)
    {
        Fail(name);
    }
    ComPtr<IClassFactory> factory;
    Check(getter(id, IID_PPV_ARGS(&factory)), name);
    ComPtr<IBaseFilter> filter;
    Check(factory->CreateInstance(nullptr, IID_PPV_ARGS(&filter)), name);
    return filter;
}

[[nodiscard]] static ComPtr<IPin>
FindPin(IBaseFilter* const filter, const PIN_DIRECTION direction, const GUID* const major)
{
    ComPtr<IEnumPins> pins;
    Check(filter->EnumPins(&pins), "pins");
    ComPtr<IPin> pin;
    while (pins->Next(1, &pin, nullptr) == S_OK)
    {
        PIN_DIRECTION found;
        pin->QueryDirection(&found);
        if (found == direction)
        {
            if (!major)
            {
                return pin;
            }
            ComPtr<IEnumMediaTypes> types;
            if (SUCCEEDED(pin->EnumMediaTypes(&types)))
            {
                AM_MEDIA_TYPE* type{nullptr};
                while (types->Next(1, &type, nullptr) == S_OK)
                {
                    const bool match{type->majortype == *major};
                    if (type->cbFormat)
                    {
                        ::CoTaskMemFree(type->pbFormat);
                    }
                    if (type->pUnk)
                    {
                        type->pUnk->Release();
                    }
                    ::CoTaskMemFree(type);
                    if (match)
                    {
                        return pin;
                    }
                }
            }
        }
        pin.Reset();
    }
    return nullptr;
}

// The next input pin of a filter that nothing is connected to yet.
[[nodiscard]] static ComPtr<IPin> FreeInput(IBaseFilter* const filter)
{
    ComPtr<IEnumPins> pins;
    Check(filter->EnumPins(&pins), "pins");
    for (ComPtr<IPin> pin; pins->Next(1, &pin, nullptr) == S_OK; pin.Reset())
    {
        PIN_DIRECTION direction;
        ComPtr<IPin> peer;
        pin->QueryDirection(&direction);
        if ((direction == PINDIR_INPUT) && (pin->ConnectedTo(&peer) == VFW_E_NOT_CONNECTED))
        {
            return pin;
        }
    }
    return nullptr;
}

// The next filter from DLL that implements one of BetweenFilters, from
// BetweenFilters[next] on; nullptr when there is none left.
[[nodiscard]] static ComPtr<IBaseFilter> CreateBetween(const std::wstring& dll, std::size_t& next)
{
    const HMODULE module{::LoadLibraryExW(FullPath(dll).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)};
    using Getter = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);
    const auto getter{module ? reinterpret_cast<Getter>(::GetProcAddress(module, "DllGetClassObject")) : nullptr};
    if (!getter)
    {
        std::printf("FAIL load %s (%lu)\n", Utf8(dll).c_str(), ::GetLastError());
        std::exit(1);
    }
    for (; next < std::size(BetweenFilters); ++next)
    {
        const auto& id{BetweenFilters[next]};
        ComPtr<IClassFactory> factory;
        ComPtr<IBaseFilter> filter;
        if (SUCCEEDED(getter(id, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateInstance(nullptr, IID_PPV_ARGS(&filter))))
        {
            std::array<wchar_t, 64U> text{};
            ::StringFromGUID2(id, text.data(), static_cast<int>(text.size()));
            std::printf("Filter between decoder and renderer: %s %s\n", Utf8(dll).c_str(), Utf8(text.data()).c_str());
            ++next;
            return filter;
        }
    }
    return nullptr;
}

static void Pump(const DWORD milliseconds, IMediaEventEx* const events)
{
    const DWORD start{::GetTickCount()};
    while (::GetTickCount() - start < milliseconds)
    {
        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        long code;
        LONG_PTR a, b;
        while (events && (events->GetEvent(&code, &a, &b, 0U) == S_OK))
        {
            if ((code == EC_ERRORABORT) || (code == EC_ERRORABORTEX))
            {
                std::printf("FAIL graph aborted (%08lX)\n", static_cast<unsigned long>(a));
            }
            events->FreeEventParams(code, a, b);
            if ((code == EC_ERRORABORT) || (code == EC_ERRORABORTEX))
            {
                std::exit(1);
            }
        }
        ::Sleep(10);
    }
}

[[nodiscard]] static HWND SettingsWindow()
{
    HWND found{nullptr};
    ::EnumWindows(
        [](const HWND window, const LPARAM result) -> BOOL
        {
            DWORD process{0U};
            ::GetWindowThreadProcessId(window, &process);
            if ((process != ::GetCurrentProcessId()) || !::IsWindowVisible(window) || !::GetDlgItem(window, IDOK) ||
                !::GetDlgItem(window, IDCANCEL))
            {
                return TRUE;
            }
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
}

// The Open Settings key while playing: the window opens over the player and
// stays open, with its unsaved changes, when the key is pressed again in the
// player or (key) in the window itself.
// Windows takes the page from the installed renderer: install this build first.
[[nodiscard]] static bool SettingsKey(const HWND host, const UINT key, IMediaEventEx* const events)
{
    constexpr UINT ActionMessage{WM_APP + 0x4b1};
    constexpr WPARAM OpenSettings{6};
    const HWND video{::GetWindow(host, GW_CHILD)};
    if (!video)
    {
        Fail("settings key: video window");
    }
    std::atomic<int> opened{0};
    std::atomic<int> over{0};
    std::atomic<int> usable{0};
    std::atomic<int> kept{0};
    std::atomic<int> closed{0};
    std::atomic<bool> done{false};
    // The window runs its own loop on this thread; another one presses the keys.
    std::thread user(
        [&]
        {
            const auto until = [](const auto ready)
            {
                for (int i{0}; i < 100; ++i)
                {
                    if (ready())
                    {
                        return true;
                    }
                    ::Sleep(50);
                }
                return false;
            };
            for (int round{0}; round < 3; ++round)
            {
                // The second press arrives before the window is ready.
                ::PostMessageW(video, ActionMessage, OpenSettings, 0);
                if (round == 1)
                {
                    ::PostMessageW(video, ActionMessage, OpenSettings, 0);
                }
                HWND menu{nullptr};
                if (!until([&] { return (menu = SettingsWindow()) != nullptr; }))
                {
                    break;
                }
                ++opened;
                ::Sleep(700);
                over += (::GetWindow(menu, GW_OWNER) == host);
                usable += (::IsWindowEnabled(host) != FALSE);
                if ((key != 0U) && (round == 2))
                {
                    GUITHREADINFO focus{};
                    focus.cbSize = sizeof(focus);
                    ::GetGUIThreadInfo(::GetWindowThreadProcessId(menu, nullptr), &focus);
                    const bool inside{(focus.hwndFocus != nullptr) &&
                                      (::GetAncestor(focus.hwndFocus, GA_ROOT) == menu)};
                    ::PostMessageW(inside ? focus.hwndFocus : menu, WM_KEYDOWN, key, 1);
                }
                else
                {
                    ::PostMessageW(video, ActionMessage, OpenSettings, 0);
                }
                ::Sleep(700);
                kept += (SettingsWindow() == menu);
                ::PostMessageW(menu, WM_CLOSE, 0, 0);
                if (!until([] { return !SettingsWindow(); }))
                {
                    ::PostMessageW(menu, WM_CLOSE, 0, 0);
                    break;
                }
                ++closed;
            }
            done = true;
        });
    while (!done)
    {
        Pump(50U, events);
    }
    user.join();
    std::printf("  settings key: opened %d, over the player %d, player usable %d, kept open %d, closed %d\n",
                opened.load(),
                over.load(),
                usable.load(),
                kept.load(),
                closed.load());
    if ((opened == 3) && (over == 3) && (usable == 3) && (kept == 3) && (closed == 3))
    {
        return true;
    }
    std::puts("FAIL the Open Settings key does not open and keep the settings window");
    return false;
}

// What the picture looks like: average colour and how much of it is black.
struct Picture
{
    int width{0}, height{0};
    double red{0}, green{0}, blue{0}, black{0};
    // Spread of the brightness: near 0 for a flat picture (issue 76: one
    // colour where the paused picture lost a plane).
    double spread{0};
    // Average colour of 32x18 blocks, to tell a held picture from a changed one.
    static constexpr int GridW{32}, GridH{18};
    std::vector<float> grid;
};

// The blocks of a picture turned upside down.
[[nodiscard]] static Picture Mirrored(Picture picture)
{
    auto& grid{picture.grid};
    const std::size_t row{Picture::GridW * 3U};
    for (int y{0}; (y < Picture::GridH / 2) && (grid.size() == row * Picture::GridH); ++y)
    {
        std::swap_ranges(grid.begin() + y * row, grid.begin() + (y + 1U) * row, grid.end() - (y + 1U) * row);
    }
    return picture;
}

// Average difference of two pictures' blocks, 0..255.
[[nodiscard]] static double Difference(const Picture& a, const Picture& b)
{
    if ((a.grid.size() != b.grid.size()) || a.grid.empty())
    {
        return 255;
    }
    double sum{0};
    for (std::size_t i{0U}; i < a.grid.size(); ++i)
    {
        sum += std::abs(a.grid[i] - b.grid[i]);
    }
    return sum / a.grid.size();
}

// trimBars: the blocks cover only the rows between black bars, so pictures
// with added bars (VSFilter "Extend to 4:3") compare with the plain one.
[[nodiscard]] static Picture Look(IBasicVideo* video, const bool trimBars = false)
{
    Picture result;
    long size{0};
    if (FAILED(video->GetCurrentImage(&size, nullptr)) || (size <= static_cast<long>(sizeof(BITMAPINFOHEADER))))
    {
        return result;
    }
    std::vector<long> image((size + sizeof(long) - 1U) / sizeof(long));
    if (FAILED(video->GetCurrentImage(&size, image.data())))
    {
        return result;
    }
    const auto* const header{reinterpret_cast<const BITMAPINFOHEADER*>(image.data())};
    const auto* pixels{reinterpret_cast<const BYTE*>(image.data()) + header->biSize};
    result.width = header->biWidth;
    result.height = std::abs(header->biHeight);
    const std::size_t count{static_cast<std::size_t>(result.width) * result.height};
    if ((header->biBitCount != 32U) || !count)
    {
        return result;
    }
    int top{0}, bottom{result.height - 1};
    if (trimBars)
    {
        // A bar row is dark on average; subtitles in a bar stay sparse.
        const auto content{[&](const int row)
                           {
                               double sum{0};
                               const BYTE* const line{pixels + static_cast<std::size_t>(row) * result.width * 4U};
                               for (int x{0}; x < result.width; x += 4)
                               {
                                   sum += std::max({line[x * 4U], line[x * 4U + 1U], line[x * 4U + 2U]});
                               }
                               return sum / ((result.width + 3U) / 4U) > 10U;
                           }};
        while ((top < bottom) && !content(top))
        {
            ++top;
        }
        while ((bottom > top) && !content(bottom))
        {
            --bottom;
        }
        if (bottom - top < result.height / 4)
        {
            top = 0U, bottom = result.height - 1U;
        }
    }
    const int rows{bottom - top + 1};
    double black{0}, luma{0}, squares{0};
    std::vector<double> cells(Picture::GridW * Picture::GridH * 3U);
    std::vector<int> filled(Picture::GridW * Picture::GridH);
    for (std::size_t i{0U}; i < count; ++i)
    {
        const BYTE b{pixels[i * 4U]}, g{pixels[i * 4U + 1U]}, r{pixels[i * 4U + 2U]};
        const int column{static_cast<int>(i % result.width)}, row{static_cast<int>(i / result.width)};
        if ((row >= top) && (row <= bottom))
        {
            const int cell{(row - top) * Picture::GridH / rows * Picture::GridW +
                           column * Picture::GridW / result.width};
            cells[cell * 3] += r;
            cells[cell * 3 + 1] += g;
            cells[cell * 3U + 2U] += b;
            ++filled[cell];
        }
        result.red += r;
        result.green += g;
        result.blue += b;
        black += (r < 16U) && (g < 16U) && (b < 16U);
        const double y{.2126 * r + .7152 * g + .0722 * b};
        luma += y;
        squares += y * y;
    }
    result.red /= count;
    result.green /= count;
    result.blue /= count;
    result.black = black / count;
    luma /= count;
    result.spread = std::sqrt(std::max(0.0, squares / count - luma * luma));
    result.grid.resize(cells.size());
    for (std::size_t i{0U}; i < cells.size(); ++i)
    {
        result.grid[i] = static_cast<float>(cells[i] / std::max(1, filled[i / 3U]));
    }
    return result;
}

[[nodiscard]] static std::wstring StatisticsText(IExFilterConfig* const config)
{
    void* data{nullptr};
    unsigned size{0U};
    if (FAILED(config->Flt_GetBin("statsText", &data, &size)) || !data)
    {
        return L"(no statistics)";
    }
    std::wstring text(static_cast<const wchar_t*>(data), size / sizeof(wchar_t));
    ::LocalFree(data);
    while (!text.empty() && !text.back())
    {
        text.pop_back();
    }
    // A stray NUL inside would cut the printed text short; make it visible.
    for (auto& c : text)
    {
        if (!c)
        {
            c = L'\x2400';
        }
    }
    return text;
}

// One player call of a scenario or of a reporter's log, in the player's order:
//   wait MS | run | pause | stop | step | seek SECONDS | seekby SECONDS | rate R
//   window LEFT TOP WIDTH HEIGHT | dest LEFT TOP RIGHT BOTTOM | dest default
//   source LEFT TOP RIGHT BOTTOM | source default | bool NAME 0|1 | int NAME N
//   visible 0|1 | windowstate SW_N | procamp FLAGS BRIGHTNESS CONTRAST HUE SATURATION
//   screenshot (every step ends with one)
struct Step
{
    std::string what, name;
    std::vector<double> values;
    std::string line;
};

[[nodiscard]] static std::vector<Step> ParseSteps(std::istream& in)
{
    std::vector<Step> steps;
    std::string line;
    while (std::getline(in, line))
    {
        // A comment ends the step (the replay notes the log line there).
        line = line.substr(0U, line.find('#'));
        std::istringstream words(line);
        Step step;
        if (!(words >> step.what))
        {
            continue;
        }
        if ((step.what == "bool") || (step.what == "int") || (step.what == "screenshot"))
        {
            words >> step.name;
        }
        for (std::string word; words >> word;)
        {
            if (word == "default")
            {
                step.name = word;
            }
            else
            {
                step.values.push_back(std::atof(word.c_str()));
            }
        }
        while (!line.empty() && ((line.back() == '\r') || (line.back() == '\n') || (line.back() == ' ')))
        {
            line.pop_back();
        }
        step.line = line;
        steps.push_back(step);
    }
    return steps;
}

// MPC-HC's Video Frame settings for every rotation (issue 113): it takes the
// rectangle from the size and aspect ratio reported to it, and the picture
// must fill exactly that. With Crop Black Bars the renderer decides itself.
[[nodiscard]] static bool VideoFrameModes(IBasicVideo2* const picture,
                                          IExFilterConfig* const config,
                                          IMediaEventEx* const events,
                                          const RECT& window)
{
    static constexpr std::array<const char*, 8U> names{
        "half", "normal", "double", "stretch", "inside", "outside", "zoom 1", "zoom 2"};
    const double windowW{static_cast<double>(window.right)}, windowH{static_cast<double>(window.bottom)};
    long uprightW{0}, uprightH{0U};
    int checked{0};
    bool passed{true};
    for (const int rotation : {0, 90, 180, 270})
    {
        config->Flt_SetInt("rotation", rotation);
        long sizeW{0}, sizeH{0U}, aspectX{0U}, aspectY{0U}, left{0U}, top{0U}, sourceW{0U}, sourceH{0U};
        if (FAILED(picture->GetVideoSize(&sizeW, &sizeH)) ||
            FAILED(picture->GetPreferredAspectRatio(&aspectX, &aspectY)) || !sizeH || !aspectY ||
            FAILED(picture->GetSourcePosition(&left, &top, &sourceW, &sourceH)))
        {
            return false;
        }
        if (!rotation)
        {
            uprightW = sizeW, uprightH = sizeH;
        }
        const bool turned{rotation % 180 != 0};
        if ((sizeW != (turned ? uprightH : uprightW)) || (sizeH != (turned ? uprightW : uprightH)) || left || top ||
            (sourceW != sizeW) || (sourceH != sizeH))
        {
            std::printf("FAIL turned %d: size %ldx%ld, source %ld,%ld %ldx%ld\n",
                        rotation,
                        sizeW,
                        sizeH,
                        left,
                        top,
                        sourceW,
                        sourceH);
            passed = false;
        }
        // A chosen part comes back as it was set.
        const std::array<long, 4U> part{sizeW / 8, sizeH / 4, sizeW / 2, sizeH / 2};
        picture->SetSourcePosition(part[0], part[1], part[2], part[3]);
        picture->GetSourcePosition(&left, &top, &sourceW, &sourceH);
        picture->SetDefaultSourcePosition();
        if ((std::abs(left - part[0]) > 1) || (std::abs(top - part[1]) > 1) || (std::abs(sourceW - part[2]) > 1) ||
            (std::abs(sourceH - part[3]) > 1))
        {
            std::printf(
                "FAIL turned %d: source part came back as %ld,%ld %ldx%ld\n", rotation, left, top, sourceW, sourceH);
            passed = false;
        }
        const double shape{static_cast<double>(aspectX) / aspectY}, normalW{sizeH * shape}, fitW{windowH * shape};
        const double insideW{std::min(windowW, fitW)}, outsideW{std::max(windowW, fitW)};
        for (int mode{0}; mode < 8; ++mode)
        {
            double w{windowW}, h{windowH};
            if (mode < 3)
            {
                w = normalW * (mode == 0U ? .5 : mode), h = sizeH * (mode == 0U ? .5 : mode);
            }
            else if (mode > 3)
            {
                w = mode == 4 ? insideW : mode == 5 ? outsideW : insideW + (outsideW - insideW) * (mode - 5) / 3;
                h = w / shape;
            }
            const long wide{lround(w)}, high{lround(h)};
            picture->SetDestinationPosition(lround((windowW - w) / 2U), lround((windowH - h) / 2U), wide, high);
            int drawnW{0}, drawnH{0}, fileW{0}, fileH{0};
            for (int wait{0}; (wait < 20) && ((std::abs(drawnW - wide) > 1) || (std::abs(drawnH - high) > 1)); ++wait)
            {
                config->Flt_SetBool("cmd_redraw", true);
                Pump(100U, events);
                const auto text{StatisticsText(config)};
                const auto row{text.find(L"Size: ")};
                if (row != std::wstring::npos)
                {
                    swscanf_s(text.c_str() + row, L"Size: %d×%d → %d×%d", &fileW, &fileH, &drawnW, &drawnH);
                }
            }
            ++checked;
            if ((std::abs(drawnW - wide) > 1) || (std::abs(drawnH - high) > 1))
            {
                std::printf("FAIL turned %d, %s: drawn %dx%d, player asked for %ldx%ld\n",
                            rotation,
                            names[mode],
                            drawnW,
                            drawnH,
                            wide,
                            high);
                passed = false;
            }
        }
    }
    config->Flt_SetInt("rotation", 0);
    picture->SetDefaultDestinationPosition();
    std::printf(
        "%s Video Frame settings: %d combinations of size and rotation checked\n", passed ? "PASS" : "FAIL", checked);
    return passed;
}

// Fixed player sequences, in a window of WIDTH x HEIGHT and a picture of
// VIDEO_W x VIDEO_H.
[[nodiscard]] static std::string Scenarios(const long width, const long height, const long videoW, const long videoH)
{
    std::array<char, 2048U> text{};
    std::snprintf(text.data(),
                  text.size(),
                  "run\nwait 1300\npause\nwait 250\n"
                  "# MPC-HC fullscreen controls while paused (issue 76)\n"
                  "dest 40 0 %ld %ld\nbool cmd_redraw 1\ndest default\nbool cmd_redraw 1\n"
                  "window 0 0 %ld %ld\nbool cmd_redraw 1\nwindow 0 0 %ld %ld\nbool cmd_redraw 1\n"
                  "# zoom and pan while paused\n"
                  "dest %ld %ld %ld %ld\nsource %ld %ld %ld %ld\nsource default\ndest default\n"
                  "# Ctrl+J, rotation, display change\n"
                  "bool statsEnable 1\nbool statsEnable 0\nint rotation 90\nint rotation 0\nbool displayChange 1\n"
                  "# frame step and seeking while paused\n"
                  "step\nstep\nseekby 10\nwait 250\n"
                  "# playing: fullscreen, window, seek, stop and start\n"
                  "run\nwait 1300\ndest 40 0 %ld %ld\nwait 250\ndest default\nwait 250\n"
                  "window 0 0 %ld %ld\nwait 250\nwindow 0 0 %ld %ld\nwait 250\n"
                  "seekby 20\nwait 1300\n"
                  "# MPC-HC's window thread while playing: showing its controls (issue 82)\n"
                  "hostcalls 120\n"
                  "stop\nwait 200\nrun\nwait 1300\npause\nwait 200\nrun\nwait 800\n",
                  width - 40U,
                  height,
                  width * 3U / 4U,
                  height * 3U / 4U,
                  width,
                  height,
                  -width / 4U,
                  -height / 4U,
                  width * 5U / 4U,
                  height * 5U / 4U,
                  videoW / 4U,
                  videoH / 4U,
                  videoW * 3U / 4U,
                  videoH * 3U / 4U,
                  width - 40U,
                  height,
                  width * 3U / 4U,
                  height * 3U / 4U,
                  width,
                  height);
    return text.data();
}

// What this process holds: grows from round to round when the renderer
// leaves something behind on close (a player like PotPlayer opens many files
// in one process).
struct Holdings
{
    double gpuMb{0}, privateMb{0};
    DWORD handles{0U}, threads{0U}, gdi{0U}, user{0U};
};

[[nodiscard]] static Holdings Measure()
{
    Holdings h;
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIAdapter3> adapter3;
    if (SUCCEEDED(::CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
    {
        for (UINT i{0U}; factory->EnumAdapters1(i, &adapter) == S_OK; ++i, adapter.Reset())
        {
            if (SUCCEEDED(adapter.As(&adapter3)))
            {
                DXGI_QUERY_VIDEO_MEMORY_INFO local{}, shared{};
                adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
                adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared);
                h.gpuMb += (local.CurrentUsage + shared.CurrentUsage) / 1048576.0;
            }
        }
    }
    PROCESS_MEMORY_COUNTERS_EX memory{};
    ::GetProcessMemoryInfo(::GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    h.privateMb = memory.PrivateUsage / 1048576.0;
    ::GetProcessHandleCount(::GetCurrentProcess(), &h.handles);
    h.gdi = ::GetGuiResources(::GetCurrentProcess(), GR_GDIOBJECTS);
    h.user = ::GetGuiResources(::GetCurrentProcess(), GR_USEROBJECTS);
    const HANDLE snapshot{::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)};
    THREADENTRY32 thread{};
    thread.dwSize = sizeof(thread);
    for (BOOL more{Thread32First(snapshot, &thread)}; more; more = Thread32Next(snapshot, &thread))
    {
        h.threads += thread.th32OwnerProcessID == ::GetCurrentProcessId();
    }
    ::CloseHandle(snapshot);
    return h;
}

// One file opened, played and closed again, as a player does it.
struct RoundResult
{
    unsigned long long frames{0};
    double cpuMs{0}, gpuMs{0}, playingGpuMb{0};
    int dropped{0};
    HRESULT result{S_OK};
};

[[nodiscard]] static RoundResult PlayOnce(const std::wstring& file,
                                          const std::wstring& lav,
                                          const std::wstring& renderer,
                                          const LAVHWAccel accel,
                                          const HWND host,
                                          const double place,
                                          const DWORD milliseconds)
{
    RoundResult round;
    ComPtr<IGraphBuilder> graph;
    Check(::CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph)), "graph");
    {
        auto source{Create(lav + L"LAVSplitter.ax", CLSID_LAVSplitterSource, "LAV Splitter Source")};
        auto video{Create(lav + L"LAVVideo.ax", CLSID_LAVVideo, "LAV Video")};
        auto franky{Create(renderer, CLSID_FrankyRenderer, "FrankyRenderer")};
        ComPtr<ILAVFSettings> splitterSettings;
        if (SUCCEEDED(source.As(&splitterSettings)))
        {
            splitterSettings->SetRuntimeConfig(TRUE);
        }
        ComPtr<ILAVVideoSettings> videoSettings;
        Check(video.As(&videoSettings), "LAV Video settings");
        videoSettings->SetRuntimeConfig(TRUE);
        videoSettings->SetHWAccel(accel);
        Check(graph->AddFilter(source.Get(), L"LAV Splitter Source"), "add source");
        ComPtr<IFileSourceFilter> load;
        Check(source.As(&load), "file source");
        Check(load->Load(file.c_str(), nullptr), "open file");
        Check(graph->AddFilter(video.Get(), L"LAV Video Decoder"), "add decoder");
        Check(graph->AddFilter(franky.Get(), L"FrankyRenderer"), "add renderer");
        Check(graph->ConnectDirect(FindPin(source.Get(), PINDIR_OUTPUT, &MEDIATYPE_Video).Get(),
                                   FindPin(video.Get(), PINDIR_INPUT, nullptr).Get(),
                                   nullptr),
              "connect decoder");
        Check(graph->ConnectDirect(FindPin(video.Get(), PINDIR_OUTPUT, nullptr).Get(),
                                   FindPin(franky.Get(), PINDIR_INPUT, nullptr).Get(),
                                   nullptr),
              "connect renderer");
        RECT client;
        ::GetClientRect(host, &client);
        ComPtr<IVideoWindow> window;
        Check(graph.As(&window), "video window");
        window->put_Owner(reinterpret_cast<OAHWND>(host));
        window->put_WindowStyle(WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
        window->SetWindowPosition(0, 0, client.right, client.bottom);
        ComPtr<IExFilterConfig> config;
        Check(franky.As(&config), "renderer host interface");
        config->Flt_SetBool("statsEnable", true);
        ComPtr<IPlaceboDiagnostics> diagnostics;
        Check(franky.As(&diagnostics), "renderer diagnostics");
        ComPtr<IMediaControl> control;
        ComPtr<IMediaSeeking> seeking;
        ComPtr<IMediaEventEx> events;
        graph.As(&control);
        graph.As(&seeking);
        graph.As(&events);
        LONGLONG duration{0}, position{0};
        seeking->GetDuration(&duration);
        position = static_cast<LONGLONG>(duration * place / 100);
        seeking->SetPositions(&position, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning);
        Check(control->Run(), "play");
        Pump(milliseconds, events.Get());
        PlaceboDiagnostics after;
        diagnostics->GetDiagnostics(&after);
        round.frames = after.frames;
        round.playingGpuMb = Measure().gpuMb;
        round.result = after.result;
        const auto text{StatisticsText(config.Get())};
        if (const auto at{text.find(L"Render: ")}; at != std::wstring::npos)
        {
            swscanf_s(text.c_str() + at, L"Render: %lf ms CPU · %lf ms GPU", &round.cpuMs, &round.gpuMs);
        }
        if (const auto at{text.find(L"Drops: ")}; at != std::wstring::npos)
        {
            swscanf_s(text.c_str() + at, L"Drops: %d", &round.dropped);
        }
        control->Stop();
        window->put_Visible(OAFALSE);
        window->put_Owner(0);
        // Players take the filters out of the graph before letting it go.
        graph->RemoveFilter(franky.Get());
        graph->RemoveFilter(video.Get());
        graph->RemoveFilter(source.Get());
    }
    graph.Reset();
    ::CoFreeUnusedLibraries();
    return round;
}

// Opens and closes the files ROUNDS times in this one process and reports
// whether memory, handles, threads or render time keep growing.
[[nodiscard]] static int Soak(const std::vector<std::wstring>& files,
                              const std::wstring& lav,
                              const std::wstring& renderer,
                              const LAVHWAccel accel,
                              const int rounds,
                              const double place,
                              const double seconds)
{
    WNDCLASSW cls{};
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = ::GetModuleHandleW(nullptr);
    cls.lpszClassName = L"FrankyFileSoak";
    cls.hbrBackground = static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH));
    ::RegisterClassW(&cls);
    const HWND host{::CreateWindowExW(0,
                                      cls.lpszClassName,
                                      L"FrankyRenderer open and close check",
                                      WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                      40,
                                      40,
                                      1280,
                                      720,
                                      nullptr,
                                      nullptr,
                                      cls.hInstance,
                                      nullptr)};
    std::printf("%d rounds over %zu file(s), %.1f s each\n\n", rounds, files.size(), seconds);
    std::printf("%5s %-28s %7s %8s %8s %8s %7s %7s %5s %5s %8s %8s %6s\n",
                "round",
                "file",
                "frames",
                "GPU play",
                "GPU MB",
                "priv MB",
                "handles",
                "threads",
                "GDI",
                "USER",
                "CPU ms",
                "GPU ms",
                "drops");
    std::vector<Holdings> held;
    std::vector<RoundResult> played;
    bool failed{false};
    for (int i{0}; i < rounds; ++i)
    {
        const auto& file{files[i % files.size()]};
        const auto round{PlayOnce(file, lav, renderer, accel, host, place, static_cast<DWORD>(seconds * 1000U))};
        Pump(300, nullptr);
        const auto now{Measure()};
        held.push_back(now);
        played.push_back(round);
        const auto name{Utf8(file.substr(file.find_last_of(L"\\/") + 1))};
        std::printf("%5d %-28.28s %7llu %8.0f %8.0f %8.0f %7lu %7lu %5lu %5lu %8.2f %8.2f %6d\n",
                    i + 1U,
                    name.c_str(),
                    round.frames,
                    round.playingGpuMb,
                    now.gpuMb,
                    now.privateMb,
                    now.handles,
                    now.threads,
                    now.gdi,
                    now.user,
                    round.cpuMs,
                    round.gpuMs,
                    round.dropped);
        if (!round.frames || FAILED(round.result))
        {
            std::printf("FAIL round %d: no playback (%08lX)\n", i + 1U, static_cast<unsigned long>(round.result));
            failed = true;
        }
    }
    ::DestroyWindow(host);
    // After warming up (shader cache, first allocations) the values must stay
    // flat: compare the second fifth with the last fifth of the rounds.
    const std::size_t fifth{std::max<std::size_t>(1U, held.size() / 5U)};
    if (held.size() >= 10U)
    {
        // The lowest value: pools that come and go do not count, a leak
        // raises the floor.
        const auto average{[&](const std::size_t from, const auto value)
                           {
                               double lowest{value(from)};
                               for (std::size_t i{from}; i < from + fifth; ++i)
                               {
                                   lowest = std::min(lowest, value(i));
                               }
                               return lowest;
                           }};

        struct Limit
        {
            const char* what;
            const double limit;
            std::function<double(std::size_t)> value;
        };

        const std::array<Limit, 6U> checks{
            {{"GPU memory (MB)", 64U, [&](const std::size_t i) { return held[i].gpuMb; }},
             {"private memory (MB)", 64U, [&](const std::size_t i) { return held[i].privateMb; }},
             {"handles", 50U, [&](const std::size_t i) { return static_cast<double>(held[i].handles); }},
             {"threads", 4U, [&](const std::size_t i) { return static_cast<double>(held[i].threads); }},
             {"GDI objects", 20U, [&](const std::size_t i) { return static_cast<double>(held[i].gdi); }},
             {"USER objects", 20U, [&](const std::size_t i) { return static_cast<double>(held[i].user); }}}};
        std::printf("\nGrowth from rounds %zu-%zu to %zu-%zu:\n",
                    fifth + 1U,
                    2U * fifth,
                    held.size() - fifth + 1U,
                    held.size());
        for (const auto& c : checks)
        {
            const double early{average(fifth, c.value)}, late{average(held.size() - fifth, c.value)};
            std::printf("  %-20s %10.1f -> %10.1f\n", c.what, early, late);
            if (late - early > c.limit)
            {
                std::printf("FAIL %s grows by %.1f\n", c.what, late - early);
                failed = true;
            }
        }
        // Render time of the same file early and late.
        for (std::size_t f{0U}; f < files.size(); ++f)
        {
            double early{0}, late{0};
            int earlyCount{0}, lateCount{0};
            for (std::size_t i{fifth}; i < held.size(); ++i)
            {
                if ((i % files.size() == f) && (played[i].gpuMs > 0U))
                {
                    if (i < 2U * fifth + files.size())
                    {
                        early += played[i].gpuMs + played[i].cpuMs, ++earlyCount;
                    }
                    else if (i >= held.size() - fifth - files.size())
                    {
                        late += played[i].gpuMs + played[i].cpuMs, ++lateCount;
                    }
                }
            }
            if (earlyCount && lateCount)
            {
                early /= earlyCount;
                late /= lateCount;
                const auto name{Utf8(files[f].substr(files[f].find_last_of(L"\\/") + 1U))};
                std::printf("  render %-.28s %6.2f -> %6.2f ms\n", name.c_str(), early, late);
                if (late > early * 1.5 + 1)
                {
                    std::printf("FAIL render time grows for %s\n", name.c_str());
                    failed = true;
                }
            }
        }
    }
    if (failed)
    {
        return 1;
    }
    std::printf("\nPASS open and close: %d rounds, nothing grows\n", rounds);
    return 0;
}

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::array<wchar_t, 8U> root{};
    if (!::GetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", root.data(), static_cast<DWORD>(root.size())))
    {
        std::puts("FAIL run through Tests/run_tests.py --play FILE: on its own it would use the real settings");
        return 2;
    }
    std::array<wchar_t, MAX_PATH> executable{};
    ::GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    std::wstring file, renderer{Folder(executable.data()) + L"FrankyRenderer.ax"},
        lav{Folder(executable.data()) + L"..\\..\\deps\\lavfilters\\"};
    std::vector<double> places{10, 50, 90};
    std::vector<std::wstring> also;
    int soak{0};
    double seconds{3};
    bool pauseRedraw{false}, frameModes{false}, scenarios{false}, stillOnly{false}, followBars{false},
        startGiven{false};
    int slot{-1};
    std::wstring between, stillOut, stillIn;
    std::wstring script;
    LAVHWAccel accel{HWAccel_D3D11};
    for (int i{1}; i < argc; ++i)
    {
        const std::wstring a{argv[i]};
        const bool more{i + 1 < argc};
        if ((a == L"--dll") && more)
        {
            renderer = argv[++i];
        }
        else if ((a == L"--lav") && more)
        {
            lav = std::wstring(argv[++i]) + L"\\";
        }
        else if (a == L"--pause-redraw")
        {
            pauseRedraw = true;
        }
        else if (a == L"--frame-modes")
        {
            frameModes = true;
        }
        else if (a == L"--scenarios")
        {
            scenarios = true;
        }
        else if ((a == L"--slot") && more)
        {
            slot = ::_wtoi(argv[++i]);
        }
        else if ((a == L"--between") && more)
        {
            between = argv[++i];
        }
        else if ((a == L"--still-out") && more)
        {
            stillOut = argv[++i];
        }
        else if ((a == L"--still-in") && more)
        {
            stillIn = argv[++i];
        }
        else if (a == L"--still-only")
        {
            stillOnly = true;
        }
        else if ((a == L"--script") && more)
        {
            script = argv[++i];
        }
        else if ((a == L"--seconds") && more)
        {
            seconds = _wtof(argv[++i]);
        }
        else if ((a == L"--hw") && more)
        {
            const std::wstring mode{argv[++i]};
            accel = mode == L"none" ? HWAccel_None : mode == L"dxva2" ? HWAccel_DXVA2CopyBack : HWAccel_D3D11;
        }
        else if (a == L"--follow-bars")
        {
            followBars = true;
        }
        else if ((a == L"--at") && more)
        {
            startGiven = true;
            places.clear();
            for (wchar_t* next{argv[++i]}; *next;)
            {
                places.push_back(std::wcstod(next, &next));
                next += *next == L',';
            }
        }
        else if ((a == L"--soak") && more)
        {
            soak = ::_wtoi(argv[++i]);
        }
        else if ((a == L"--also") && more)
        {
            also.push_back(argv[++i]);
        }
        else
        {
            file = a;
        }
    }
    if (file.empty() || (::GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES))
    {
        std::printf("FAIL no such file: %s\n", Utf8(file).c_str());
        return 2;
    }
    Check(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED), "COM");
    if (soak > 0)
    {
        also.insert(also.begin(), file);
        return Soak(also, lav, renderer, accel, soak, places.front(), seconds);
    }

    auto source{Create(lav + L"LAVSplitter.ax", CLSID_LAVSplitterSource, "LAV Splitter Source")};
    auto video{Create(lav + L"LAVVideo.ax", CLSID_LAVVideo, "LAV Video")};
    auto franky{Create(renderer, CLSID_FrankyRenderer, "FrankyRenderer")};
    // Runtime settings only: the user's LAV settings stay as they are.
    ComPtr<ILAVFSettings> splitterSettings;
    if (SUCCEEDED(source.As(&splitterSettings)))
    {
        splitterSettings->SetRuntimeConfig(TRUE);
    }
    ComPtr<ILAVVideoSettings> videoSettings;
    Check(video.As(&videoSettings), "LAV Video settings");
    videoSettings->SetRuntimeConfig(TRUE);
    videoSettings->SetHWAccel(accel);

    ComPtr<IGraphBuilder> graph;
    Check(::CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph)), "graph");
    Check(graph->AddFilter(source.Get(), L"LAV Splitter Source"), "add source");
    ComPtr<IFileSourceFilter> load;
    Check(source.As(&load), "file source");
    Check(load->Load(file.c_str(), nullptr), "open file");
    Check(graph->AddFilter(video.Get(), L"LAV Video Decoder"), "add decoder");
    Check(graph->AddFilter(franky.Get(), L"FrankyRenderer"), "add renderer");
    const auto stream{FindPin(source.Get(), PINDIR_OUTPUT, &MEDIATYPE_Video)};
    if (!stream)
    {
        Fail("no video stream");
    }
    Check(graph->ConnectDirect(stream.Get(), FindPin(video.Get(), PINDIR_INPUT, nullptr).Get(), nullptr),
          "connect decoder");
    // DirectVobSub sits between decoder and renderer; XySubFilter only takes
    // the subtitles and hands them to the renderer. The auto-loading
    // DirectVobSub refuses when it sees no reason to load: then the plain one.
    ComPtr<IBaseFilter> middle;
    ComPtr<IPin> middleOut;
    for (std::size_t next{0U}; !between.empty();)
    {
        middle = CreateBetween(between, next);
        if (!middle)
        {
            Fail("no subtitle filter of the DLL connects");
        }
        Check(graph->AddFilter(middle.Get(), L"Between"), "add the filter between");
        middleOut = FindPin(middle.Get(), PINDIR_OUTPUT, nullptr);
        if (!middleOut)
        {
            break;
        }
        const HRESULT in{graph->ConnectDirect(
            FindPin(video.Get(), PINDIR_OUTPUT, nullptr).Get(), FreeInput(middle.Get()).Get(), nullptr)};
        if (SUCCEEDED(in))
        {
            Check(graph->ConnectDirect(middleOut.Get(), FindPin(franky.Get(), PINDIR_INPUT, nullptr).Get(), nullptr),
                  "connect the filter between to the renderer");
            break;
        }
        std::printf("  refused the decoder (%08lX)\n", static_cast<unsigned long>(in));
        graph->RemoveFilter(middle.Get());
        middleOut.Reset();
    }
    if (!middleOut)
    {
        Check(graph->ConnectDirect(FindPin(video.Get(), PINDIR_OUTPUT, nullptr).Get(),
                                   FindPin(franky.Get(), PINDIR_INPUT, nullptr).Get(),
                                   nullptr),
              "connect renderer");
    }
    if (middle)
    {
        auto subtitles{FindPin(source.Get(), PINDIR_OUTPUT, &MEDIATYPE_SubtitleStream)};
        if (!subtitles)
        {
            subtitles = FindPin(source.Get(), PINDIR_OUTPUT, &MEDIATYPE_Text);
        }
        auto input{FreeInput(middle.Get())};
        if (subtitles && input)
        {
            std::printf("Subtitle stream to the filter: %08lX\n",
                        static_cast<unsigned long>(graph->ConnectDirect(subtitles.Get(), input.Get(), nullptr)));
        }
        else
        {
            std::printf("No subtitle stream connected to the filter\n");
        }
        AM_MEDIA_TYPE type{};
        const ComPtr<IPin> rendererIn{FindPin(franky.Get(), PINDIR_INPUT, nullptr)};
        if (SUCCEEDED(rendererIn->ConnectionMediaType(&type)) && (type.formattype == FORMAT_VideoInfo2))
        {
            const auto* info{reinterpret_cast<const VIDEOINFOHEADER2*>(type.pbFormat)};
            std::printf("Renderer input %.4s %ldx%ld\n",
                        reinterpret_cast<const char*>(&info->bmiHeader.biCompression),
                        info->bmiHeader.biWidth,
                        info->bmiHeader.biHeight);
        }
        else if (type.formattype == FORMAT_VideoInfo)
        {
            const auto* info{reinterpret_cast<const VIDEOINFOHEADER*>(type.pbFormat)};
            std::printf("Renderer input %.4s %ldx%ld\n",
                        reinterpret_cast<const char*>(&info->bmiHeader.biCompression),
                        info->bmiHeader.biWidth,
                        info->bmiHeader.biHeight);
        }
        if (type.cbFormat)
        {
            ::CoTaskMemFree(type.pbFormat);
        }
        if (type.pUnk)
        {
            type.pUnk->Release();
        }
    }

    WNDCLASSW cls{};
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = ::GetModuleHandleW(nullptr);
    cls.lpszClassName = L"FrankyFilePlayback";
    cls.hbrBackground = static_cast<HBRUSH>(::GetStockObject(BLACK_BRUSH));
    ::RegisterClassW(&cls);
    // Several runs side by side (run_tests.py --player-matrix): one quarter
    // of the screen each, so no window covers another.
    int windowX{40}, windowY{40}, windowW{1280}, windowH{720};
    if (slot >= 0)
    {
        RECT work;
        ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        windowW = std::min(1280L, (work.right - work.left) / 2 - 20);
        windowH =
            static_cast<int>(std::min(static_cast<long>(windowW * 9 / 16 + 40), (work.bottom - work.top) / 2 - 20));
        windowX = work.left + (slot % 2) * ((work.right - work.left) / 2) + 10;
        windowY = work.top + (slot / 2 % 2) * ((work.bottom - work.top) / 2) + 10;
    }
    const HWND host{::CreateWindowExW(0,
                                      cls.lpszClassName,
                                      L"FrankyRenderer file playback check",
                                      WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                      windowX,
                                      windowY,
                                      windowW,
                                      windowH,
                                      nullptr,
                                      nullptr,
                                      cls.hInstance,
                                      nullptr)};
    RECT client;
    ::GetClientRect(host, &client);
    ComPtr<IVideoWindow> window;
    Check(graph.As(&window), "video window");
    Check(window->put_Owner(reinterpret_cast<OAHWND>(host)), "owner");
    Check(window->put_WindowStyle(WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN), "style");
    Check(window->SetWindowPosition(0, 0, client.right, client.bottom), "position");

    ComPtr<IExFilterConfig> config;
    Check(franky.As(&config), "renderer host interface");
    Check(config->Flt_SetBool("statsEnable", true), "Ctrl+J");
    ComPtr<IPlaceboDiagnostics> diagnostics;
    Check(franky.As(&diagnostics), "renderer diagnostics");
    ComPtr<IBasicVideo2> picture;
    Check(franky.As(&picture), "renderer picture");
    ComPtr<IMediaControl> control;
    ComPtr<IMediaSeeking> seeking;
    ComPtr<IMediaEventEx> events;
    Check(graph.As(&control), "control");
    Check(graph.As(&seeking), "seeking");
    Check(graph.As(&events), "events");
    LONGLONG duration{0};
    seeking->GetDuration(&duration);
    std::printf("File %s, %.1f s, LAV hardware decoding %s\n",
                Utf8(file).c_str(),
                duration / 1e7,
                accel == HWAccel_None    ? "off"
                : accel == HWAccel_D3D11 ? "D3D11"
                                         : "DXVA2 copy-back");

    bool failed{false};
    if (followBars)
    {
        // Every change of the crop with its place in the file.
        // From the start, or from the first place of --at.
        LONGLONG position{startGiven ? static_cast<LONGLONG>(duration * places.front() / 100) : 0};
        if (position)
        {
            seeking->SetPositions(&position, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning);
        }
        Check(control->Run(), "run");
        int top{-1}, bottom{-1};
        const DWORD start{::GetTickCount()};
        while ((::GetTickCount() - start < seconds * 1000U) && (position < duration - 3000000U))
        {
            Pump(50U, events.Get());
            seeking->GetCurrentPosition(&position);
            const auto text{StatisticsText(config.Get())};
            int x0{0}, y0{0}, x1{0}, y1{0}, sourceW{0}, sourceH{0};
            const auto sizeRow{text.find(L"Size: ")}, cropRow{text.find(L"Crop: ")};
            if ((sizeRow == std::wstring::npos) || (cropRow == std::wstring::npos) ||
                (swscanf_s(text.c_str() + sizeRow, L"Size: %d×%d", &sourceW, &sourceH) != 2) ||
                (swscanf_s(text.c_str() + cropRow, L"Crop: %d,%d,%d,%d", &x0, &y0, &x1, &y1) != 4))
            {
                continue;
            }
            if ((std::abs(y0 - top) <= sourceH / 100) && (std::abs(sourceH - y1 - bottom) <= sourceH / 100))
            {
                continue;
            }
            top = y0;
            bottom = sourceH - y1;
            std::printf("%7.1f s  bars %d/%d, sides %d/%d\n", position / 1e7, top, bottom, x0, sourceW - x1);
        }
        PlaceboDiagnostics now;
        diagnostics->GetDiagnostics(&now);
        std::printf("%llu frames, result %08lX\n", now.frames, static_cast<unsigned long>(now.result));
        control->Stop();
        window->put_Visible(OAFALSE);
        window->put_Owner(0);
        ::DestroyWindow(host);
        return FAILED(now.result) || !now.frames ? 1U : 0U;
    }
    if (scenarios || !script.empty())
    {
        std::vector<Step> steps;
        if (scenarios)
        {
            long videoW{0}, videoH{0U};
            picture->GetVideoSize(&videoW, &videoH);
            std::istringstream in(Scenarios(client.right, client.bottom, videoW, videoH));
            steps = ParseSteps(in);
        }
        else
        {
            std::ifstream in(script.c_str());
            if (!in)
            {
                Fail("open the step file");
            }
            steps = ParseSteps(in);
        }
        // A player window larger than this screen keeps its shape, smaller.
        double scale{1};
        RECT work;
        ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        for (auto& step : steps)
        {
            if ((step.what == "window") && (step.values.size() == 4U))
            {
                scale = std::min({scale,
                                  (work.right - work.left - 40U) / std::max(1.0, step.values[0U] + step.values[2U]),
                                  (work.bottom - work.top - 80U) / std::max(1.0, step.values[1U] + step.values[3U])});
            }
        }
        if (scale < 1)
        {
            std::printf("Player windows scaled to %.0f%% to fit this screen\n", scale * 100);
        }
        const auto scaled{[scale](const double value) { return static_cast<long>(std::lround(value * scale)); }};
        const auto seekTo{
            [&](double seconds)
            {
                if ((seconds * 1e7 > duration - 30000000LL) || (seconds < 0))
                {
                    std::printf(
                        "  (position %.1f s is outside this file: %.1f s instead)\n", seconds, duration * .3 / 1e7);
                    seconds = duration * .3 / 1e7;
                }
                LONGLONG position{static_cast<LONGLONG>(seconds * 1e7)};
                seeking->SetPositions(&position, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning);
            }};
        // Without a start in the steps: the first place of --at.
        if (steps.empty() || (steps.front().what != "seek"))
        {
            seekTo(duration * places.front() / 100 / 1e7);
        }
        else if (!steps.front().values.empty())
        {
            seekTo(steps.front().values[0]);
        }
        if (!stillOut.empty() || !stillIn.empty())
        {
            // Which way up: the first picture against the same picture
            // without the filter between (run_tests.py --between).
            config->Flt_SetBool("statsEnable", false);
            Check(control->Pause(), "pause for the still picture");
            Pump(500U, events.Get());
            auto still{Look(picture.Get(), true)};
            for (int i{0}; i < 20; ++i)
            {
                Pump(150U, events.Get());
                const auto next{Look(picture.Get(), true)};
                const bool stable{Difference(still, next) < 1U};
                still = next;
                if (stable)
                {
                    break;
                }
            }
            if (!stillOut.empty())
            {
                FILE* out{nullptr};
                if (::_wfopen_s(&out, stillOut.c_str(), L"wb") || !out)
                {
                    Fail("write the still picture");
                }
                std::fwrite(still.grid.data(), sizeof(float), still.grid.size(), out);
                std::fclose(out);
                std::printf("Still picture %dx%d saved\n", still.width, still.height);
            }
            if (!stillIn.empty())
            {
                Picture plain;
                plain.grid.resize(still.grid.size());
                FILE* in{nullptr};
                if (::_wfopen_s(&in, stillIn.c_str(), L"rb") || !in ||
                    (std::fread(plain.grid.data(), sizeof(float), plain.grid.size(), in) != plain.grid.size()))
                {
                    Fail("read the still picture");
                }
                std::fclose(in);
                const double upright{Difference(still, plain)}, turned{Difference(Mirrored(still), plain)};
                std::printf("Still picture %dx%d: difference %.1f upright, %.1f turned over\n",
                            still.width,
                            still.height,
                            upright,
                            turned);
                if (turned < upright * .6)
                {
                    std::puts("FAIL the picture is upside down");
                    failed = true;
                }
            }
            control->Stop();
            Pump(200U, events.Get());
            if (stillOnly)
            {
                window->put_Visible(OAFALSE);
                window->put_Owner(0);
                ::DestroyWindow(host);
                return failed ? 1 : 0;
            }
        }
        // The statistics are part of the still image; off while comparing.
        config->Flt_SetBool("statsEnable", false);
        ComPtr<IVideoFrameStep> stepper;
        graph.As(&stepper);
        ComPtr<IMFVideoProcessor> procAmp;
        franky.As(&procAmp);

        enum
        {
            Stopped,
            Paused,
            Running
        } state = Stopped;

        Picture held, played;
        bool hasHeld{false}, hasPlayed{false}, runChecked{true};
        DWORD runTick{0U};
        unsigned long long runFrames{0};
        int number{0};
        std::printf("\n%-44s %5s %5s %5s %6s %6s %5s\n", "step", "R", "G", "B", "black", "spread", "diff");
        for (auto& step : steps)
        {
            ++number;
            const DWORD start{::GetTickCount()};
            DWORD settle{120U};
            // A new still picture: wait until it stops changing.
            bool newStill{false};
            auto& v{step.values};
            if ((step.what == "wait") && !v.empty())
            {
                settle = static_cast<DWORD>(v[0U]);
            }
            else if (step.what == "run")
            {
                Check(control->Run(), "run");
                PlaceboDiagnostics now;
                diagnostics->GetDiagnostics(&now);
                state = Running;
                runTick = ::GetTickCount();
                runFrames = now.frames;
                runChecked = false;
                hasHeld = false;
            }
            else if (step.what == "pause")
            {
                Check(control->Pause(), "pause");
                state = Paused;
                hasHeld = false;
                newStill = true;
            }
            else if (step.what == "stop")
            {
                control->Stop();
                state = Stopped;
                hasHeld = false;
            }
            else if ((step.what == "step") && stepper)
            {
                stepper->Step(1, nullptr);
                state = Paused;
                hasHeld = false;
                newStill = true;
            }
            else if ((step.what == "rate") && !v.empty())
            {
                Check(seeking->SetRate(v[0]), "playback rate");
            }
            else if (((step.what == "seek") || (step.what == "seekby")) && !v.empty())
            {
                LONGLONG now{0};
                seeking->GetCurrentPosition(&now);
                seekTo(step.what == "seek" ? v[0] : now / 1e7 + v[0]);
                hasHeld = false;
                runTick = ::GetTickCount();
                newStill = true;
            }
            else if ((step.what == "window") && (v.size() == 4U))
            {
                RECT outer{0, 0, scaled(v[0] + v[2]), scaled(v[1] + v[3])};
                ::AdjustWindowRect(&outer, WS_OVERLAPPEDWINDOW, FALSE);
                ::SetWindowPos(host,
                               nullptr,
                               0,
                               0,
                               outer.right - outer.left,
                               outer.bottom - outer.top,
                               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                window->SetWindowPosition(scaled(v[0]), scaled(v[1]), scaled(v[2]), scaled(v[3]));
            }
            else if (step.what == "settingskey")
            {
                failed |= !SettingsKey(host, v.empty() ? 0U : static_cast<UINT>(v[0U]), events.Get());
            }
            else if ((step.what == "hostcalls") && !v.empty())
            {
                // MPC-HC sets the window and destination on its window thread
                // while the video plays. A call that waited for the next
                // picture left its full screen controls black (issue 82).
                RECT area{};
                ::GetClientRect(host, &area);
                LARGE_INTEGER frequency{};
                ::QueryPerformanceFrequency(&frequency);
                double worst{0}, total{0};
                const int calls{static_cast<int>(v[0])};
                for (int i{0}; i < calls; ++i)
                {
                    LARGE_INTEGER before{}, after{};
                    ::QueryPerformanceCounter(&before);
                    window->SetWindowPosition(0, 0, area.right, area.bottom);
                    picture->SetDefaultDestinationPosition();
                    ::QueryPerformanceCounter(&after);
                    const double took{1000.0 * static_cast<double>(after.QuadPart - before.QuadPart) /
                                      static_cast<double>(frequency.QuadPart)};
                    worst = std::max(worst, took);
                    total += took;
                    Pump(static_cast<DWORD>(5U + i % 7U), events.Get());
                }
                std::printf("  host window calls while playing: %d, average %.1f ms, longest %.1f ms\n",
                            calls,
                            total / std::max(calls, 1),
                            worst);
                if (worst > 15)
                {
                    Fail("host window calls wait for the next picture (issue 82)");
                }
            }
            else if ((step.what == "dest") && (step.name == "default"))
            {
                picture->SetDefaultDestinationPosition();
            }
            else if ((step.what == "dest") && (v.size() == 4U))
            {
                picture->SetDestinationPosition(
                    scaled(v[0]), scaled(v[1]), scaled(v[2]) - scaled(v[0]), scaled(v[3]) - scaled(v[1]));
            }
            else if ((step.what == "source") && (step.name == "default"))
            {
                // The still image shows the chosen part of the picture.
                picture->SetDefaultSourcePosition();
                hasHeld = false;
            }
            else if ((step.what == "source") && (v.size() == 4U))
            {
                picture->SetSourcePosition(static_cast<long>(v[0U]),
                                           static_cast<long>(v[1U]),
                                           static_cast<long>(v[2U] - v[0U]),
                                           static_cast<long>(v[3U] - v[1U]));
                hasHeld = false;
            }
            else if ((step.what == "bool") && !v.empty())
            {
                config->Flt_SetBool(step.name.c_str(), v[0] != 0);
                // The statistics are part of the still image.
                hasHeld = hasHeld && (step.name != "statsEnable");
            }
            else if ((step.what == "int") && !v.empty())
            {
                // Rotation turns the still image as well.
                config->Flt_SetInt(step.name.c_str(), static_cast<int>(v[0]));
                hasHeld = false;
            }
            else if ((step.what == "visible") && !v.empty())
            {
                window->put_Visible(v[0] ? OATRUE : OAFALSE);
            }
            else if ((step.what == "windowstate") && !v.empty())
            {
                window->put_WindowState(static_cast<long>(v[0U]));
            }
            else if ((step.what == "procamp") && (v.size() == 5U) && procAmp)
            {
                DXVA2_ProcAmpValues values{::DXVA2FloatToFixed(static_cast<float>(v[1])),
                                           ::DXVA2FloatToFixed(static_cast<float>(v[2])),
                                           ::DXVA2FloatToFixed(static_cast<float>(v[3])),
                                           ::DXVA2FloatToFixed(static_cast<float>(v[4]))};
                procAmp->SetProcAmpValues(static_cast<DWORD>(v[0U]), &values);
                hasHeld = false;
            }
            else if ((step.what == "screenshot") && !step.name.empty())
            {
                // The window's client area as composed on screen, as a BMP file.
                RECT area{};
                ::GetClientRect(host, &area);
                const int w{area.right}, h{area.bottom};
                HDC screen{::GetDC(host)}, memory{::CreateCompatibleDC(screen)};
                HBITMAP shot{::CreateCompatibleBitmap(screen, w, h)};
                const auto old{::SelectObject(memory, shot)};
                ::PrintWindow(host, memory, PW_CLIENTONLY | PW_RENDERFULLCONTENT);
                BITMAPINFOHEADER info{};
                info.biSize = sizeof(info);
                info.biWidth = w;
                info.biHeight = -h;
                info.biPlanes = 1U;
                info.biBitCount = 32U;
                info.biCompression = BI_RGB;
                std::vector<BYTE> pixels(static_cast<std::size_t>(w) * h * 4U);
                ::GetDIBits(memory, shot, 0U, h, pixels.data(), reinterpret_cast<BITMAPINFO*>(&info), DIB_RGB_COLORS);
                ::SelectObject(memory, old);
                ::DeleteObject(shot);
                ::DeleteDC(memory);
                ::ReleaseDC(host, screen);
                FILE* out{nullptr};
                if (!fopen_s(&out, step.name.c_str(), "wb") && out)
                {
                    BITMAPFILEHEADER headerFile{0x4D42U,
                                                static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(info) +
                                                                   pixels.size()),
                                                0U,
                                                0U,
                                                static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(info))};
                    std::fwrite(&headerFile, sizeof(headerFile), 1U, out);
                    std::fwrite(&info, sizeof(info), 1U, out);
                    std::fwrite(pixels.data(), 1U, pixels.size(), out);
                    std::fclose(out);
                }
            }
            else
            {
                std::printf("  (step not understood: %s)\n", step.line.c_str());
            }
            Pump(settle, events.Get());
            if (newStill && (state == Paused))
            {
                for (auto last{Look(picture.Get())}; ::GetTickCount() - start < 3000U;)
                {
                    Pump(150U, events.Get());
                    const auto now{Look(picture.Get())};
                    if (Difference(last, now) < 1)
                    {
                        break;
                    }
                    last = now;
                }
            }

            PlaceboDiagnostics now;
            diagnostics->GetDiagnostics(&now);
            auto look{state == Stopped ? Picture() : Look(picture.Get())};
            if (state == Stopped)
            {
                std::printf("%3d %-40.40s (stopped)\n", number, step.line.c_str());
            }
            else
            {
                std::printf("%3d %-40.40s %5.0f %5.0f %5.0f %5.0f%% %6.1f %5.1f\n",
                            number,
                            step.line.c_str(),
                            look.red,
                            look.green,
                            look.blue,
                            look.black * 100U,
                            look.spread,
                            (state == Paused) && hasHeld ? Difference(held, look) : 0.0);
            }
            const auto problem{[&](const char* const what)
                               {
                                   std::printf("FAIL step %d (%s): %s\n", number, step.line.c_str(), what);
                                   failed = true;
                               }};
            if (FAILED(now.result))
            {
                problem("renderer error");
            }
            if (state == Running)
            {
                if (!runChecked && (::GetTickCount() - runTick >= 1200U))
                {
                    runChecked = true;
                    if (now.frames <= runFrames)
                    {
                        problem("no new frames while playing");
                    }
                }
                if (look.width)
                {
                    played = look;
                    hasPlayed = true;
                }
            }
            else if ((state == Paused) && look.width)
            {
                const auto flat{[](const Picture& was, const Picture& is)
                                { return (was.spread > 4) && (is.spread < 1); }};
                if (!hasHeld)
                {
                    held = look;
                    hasHeld = true;
                    if (hasPlayed && flat(played, look))
                    {
                        problem("the paused picture is flat");
                    }
                }
                else if (flat(held, look))
                {
                    problem("the paused picture turned flat");
                }
                else if ((held.black < .9) && (look.black > .98))
                {
                    problem("the paused picture turned black");
                }
                else if (Difference(held, look) > 3)
                {
                    problem("the paused picture changed");
                }
            }
        }
        config->Flt_SetBool("statsEnable", true);
        control->Run();
        Pump(1000U, events.Get());
        std::printf("\n%s\n", Utf8(StatisticsText(config.Get())).c_str());
        control->Stop();
        window->put_Visible(OAFALSE);
        window->put_Owner(0);
        ::DestroyWindow(host);
        if (failed)
        {
            return 1;
        }
        std::printf("\nPASS player steps: %d step(s), picture checked after each\n", number);
        return 0;
    }
    for (const double place : places)
    {
        LONGLONG position{static_cast<LONGLONG>(duration * place / 100)};
        Check(seeking->SetPositions(&position, AM_SEEKING_AbsolutePositioning, nullptr, AM_SEEKING_NoPositioning),
              "seek");
        PlaceboDiagnostics before;
        diagnostics->GetDiagnostics(&before);
        Check(control->Run(), "play");
        Pump(static_cast<DWORD>(seconds * 1000U), events.Get());
        PlaceboDiagnostics after;
        diagnostics->GetDiagnostics(&after);
        // Ctrl+J first: the still image is drawn off screen, and the
        // statistics would then briefly describe that drawing.
        if (pauseRedraw)
        {
            // Issue 76: pause, then the player shows its controls and asks for
            // redraws with the same window position (MPC-HC fullscreen).
            const auto playing{Look(picture.Get())};
            std::printf("Playing: average R %.0f G %.0f B %.0f, black %.0f%%\n",
                        playing.red,
                        playing.green,
                        playing.blue,
                        playing.black * 100);
            Check(control->Pause(), "pause");
            Pump(400U, events.Get());
            for (int i{0}; i < 6; ++i)
            {
                window->SetWindowPosition(0, 0, client.right, client.bottom);
                // MPC-HC sends a new video rectangle when its fullscreen
                // controls appear (issue 76: the held picture lost a plane).
                const long inset{i % 2 ? 40 : 0};
                picture->SetDestinationPosition(inset, 0, client.right - 2 * inset, client.bottom);
                config->Flt_SetBool("cmd_redraw", true);
                Pump(250U, events.Get());
                auto paused{Look(picture.Get())};
                std::printf("Paused redraw %d: average R %.0f G %.0f B %.0f, black %.0f%%\n",
                            i,
                            paused.red,
                            paused.green,
                            paused.blue,
                            paused.black * 100U);
                if (((playing.black < .9) && (paused.black > .98)) ||
                    (std::abs(paused.red - playing.red) + std::abs(paused.green - playing.green) +
                         std::abs(paused.blue - playing.blue) >
                     30))
                {
                    std::printf("FAIL paused redraw %d lost the picture\n", i);
                    failed = true;
                }
            }
            picture->SetDefaultDestinationPosition();
            Check(control->Run(), "resume");
            Pump(1000U, events.Get());
        }
        const auto text{StatisticsText(config.Get())};
        const auto look{Look(picture.Get())};
        std::printf("\n== at %.0f%% (%.1f s): %llu new frames, result %08lX\n",
                    place,
                    position / 1e7,
                    static_cast<unsigned long long>(after.frames - before.frames),
                    static_cast<unsigned long>(after.result));
        std::printf("Picture %dx%d: average R %.0f G %.0f B %.0f, black %.0f%%\n",
                    look.width,
                    look.height,
                    look.red,
                    look.green,
                    look.blue,
                    look.black * 100);
        std::printf("%s\n", Utf8(text).c_str());
        if ((after.frames <= before.frames) || FAILED(after.result))
        {
            std::printf("FAIL no playback at %.0f%%\n", place);
            failed = true;
        }
        // Player, still image and Ctrl+J must agree on the visible size
        // (decoder rows wider than the picture, issue #70).
        long width{0}, height{0U};
        picture->GetVideoSize(&width, &height);
        const std::wstring size{L"Size: " + std::to_wstring(width) + L"×" + std::to_wstring(height) + L" "};
        if ((width != look.width) || (height != look.height) || (text.find(size) == std::wstring::npos))
        {
            std::printf(
                "FAIL sizes differ: player %ldx%ld, still image %dx%d\n", width, height, look.width, look.height);
            failed = true;
        }
        // The drawn picture keeps the file's shape, also with cropped black
        // bars and wider decoder rows: expected = aspect x crop share.
        long aspectX{0}, aspectY{0U};
        int sourceW{0}, sourceH{0}, drawnW{0}, drawnH{0}, x0{0}, y0{0}, x1{0}, y1{0};
        const auto sizeRow{text.find(L"Size: ")}, cropRow{text.find(L"Crop: ")};
        if (FAILED(picture->GetPreferredAspectRatio(&aspectX, &aspectY)) || (sizeRow == std::wstring::npos) ||
            (cropRow == std::wstring::npos) ||
            (swscanf_s(text.c_str() + sizeRow, L"Size: %d×%d → %d×%d", &sourceW, &sourceH, &drawnW, &drawnH) != 4) ||
            (swscanf_s(text.c_str() + cropRow, L"Crop: %d,%d,%d,%d", &x0, &y0, &x1, &y1) != 4) || (aspectY <= 0) ||
            (sourceW <= 0) || (sourceH <= 0) || (drawnH <= 0) || (y1 <= y0))
        {
            std::printf("FAIL aspect ratio not readable\n");
            failed = true;
        }
        else
        {
            const double expected{static_cast<double>(aspectX) / aspectY * (static_cast<double>(x1 - x0) / sourceW) /
                                  (static_cast<double>(y1 - y0) / sourceH)};
            const double drawn{static_cast<double>(drawnW) / drawnH};
            std::printf("Aspect: drawn %.4f, expected %.4f (file %ld:%ld)\n", drawn, expected, aspectX, aspectY);
            if (std::abs(drawn / expected - 1) > .005)
            {
                std::printf("FAIL picture %.1f %% too %s\n",
                            std::abs(drawn / expected - 1) * 100,
                            drawn < expected ? "narrow" : "wide");
                failed = true;
            }
        }
    }
    {
        // MPC-HC sizes the video frame from the original size and aspect
        // ratio; turned by 90 degrees both swap, as MPC Video Renderer
        // reports them, or the turned picture is letterboxed.
        const auto ask{[&](long& x, long& y, SIZE& size)
                       {
                           __int64 packed{0};
                           const bool ok{SUCCEEDED(picture->GetPreferredAspectRatio(&x, &y)) &&
                                         SUCCEEDED(config->Flt_GetInt64("originalVideoSize", &packed))};
                           std::memcpy(&size, &packed, sizeof(size));
                           return ok;
                       }};
        long x{0}, y{0U}, turnedX{0U}, turnedY{0U};
        SIZE size{}, turned{};
        const bool asked{ask(x, y, size)};
        config->Flt_SetInt("rotation", 90);
        const bool askedTurned{ask(turnedX, turnedY, turned)};
        config->Flt_SetInt("rotation", 0);
        if (!asked || !askedTurned || !size.cx || (turnedX != y) || (turnedY != x) || (turned.cx != size.cy) ||
            (turned.cy != size.cx))
        {
            std::printf("FAIL turned 90 degrees: aspect %ld:%ld -> %ld:%ld, size %ldx%ld -> %ldx%ld\n",
                        x,
                        y,
                        turnedX,
                        turnedY,
                        size.cx,
                        size.cy,
                        turned.cx,
                        turned.cy);
            failed = true;
        }
        else
        {
            std::printf("Turned 90 degrees: aspect %ld:%ld, size %ldx%ld for the player\n",
                        turnedX,
                        turnedY,
                        turned.cx,
                        turned.cy);
        }
    }
    if (frameModes)
    {
        failed |= !VideoFrameModes(picture.Get(), config.Get(), events.Get(), client);
    }
    control->Stop();
    window->put_Visible(OAFALSE);
    window->put_Owner(0);
    ::DestroyWindow(host);
    if (failed)
    {
        return 1;
    }
    std::printf("\nPASS file playback: %zu place(s), frames and statistics\n", places.size());
    return 0;
}
