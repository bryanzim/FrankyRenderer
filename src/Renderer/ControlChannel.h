#pragma once

// Remote control for home-theater software, like MPC-HC's slave mode: a hidden
// message-only window per player process, class ClassName, title = process ID.
// A request is WM_COPYDATA with wParam = the client's window and one UTF-8
// command; the reply goes back to that window as WM_COPYDATA with the same
// dwData. The commands are in docs/control-channel.md.

#ifdef _WIN32
#include <Windows.h>
#endif

#include <array>
#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace ControlChannel
{
inline constexpr auto ClassName{std::to_array(L"FrankyRendererControl")};
// Longer requests are ignored; a setting with a path fits easily.
inline constexpr DWORD MaxRequest{64U * 1024U};

using Handler = std::function<std::string(const std::string&)>;

struct State
{
    std::mutex lock;
    int users{0};
    std::thread thread;
    HWND window{nullptr};
    Handler handler;
};

[[nodiscard]] inline State& Shared()
{
    static State state;
    return state;
}

[[nodiscard]] inline HINSTANCE Module()
{
    HMODULE module{nullptr};
    ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(&Shared),
                         &module);
    return module;
}

// The command with surrounding blanks, line ends and a closing NUL removed.
[[nodiscard]] inline std::string Request(const COPYDATASTRUCT& data)
{
    std::string text(static_cast<const char*>(data.lpData), data.cbData);
    while (!text.empty() && ((text.back() == '\0') || (text.back() == '\r') || (text.back() == '\n') ||
                             (text.back() == ' ') || (text.back() == '\t')))
    {
        text.pop_back();
    }
    const auto first{text.find_first_not_of(" \t")};
    return first == std::string::npos ? std::string() : text.substr(first);
}

inline LRESULT CALLBACK Proc(const HWND h, const UINT msg, const WPARAM w, const LPARAM l)
{
    if (msg == WM_COPYDATA)
    {
        const auto* const data{reinterpret_cast<const COPYDATASTRUCT*>(l)};
        const HWND client{reinterpret_cast<HWND>(w)};
        if (!data || (data->cbData && !data->lpData) || (data->cbData > MaxRequest))
        {
            return FALSE;
        }
        std::string reply;
        try
        {
            reply = Shared().handler(Request(*data));
        }
        catch (std::exception&)
        {
            reply = "error internal";
        }
        // The client waits in SendMessage, so it takes this reply at once. A
        // hung client must not hold the renderer's control thread.
        if (client && ::IsWindow(client))
        {
            COPYDATASTRUCT out{data->dwData, static_cast<DWORD>(reply.size()), reply.data()};
            ::SendMessageTimeoutW(client,
                                  WM_COPYDATA,
                                  reinterpret_cast<WPARAM>(h),
                                  reinterpret_cast<LPARAM>(&out),
                                  SMTO_ABORTIFHUNG | SMTO_BLOCK,
                                  1000,
                                  nullptr);
        }
        return TRUE;
    }
    if (msg == WM_CLOSE)
    {
        ::DestroyWindow(h);
        return 0;
    }
    if (msg == WM_DESTROY)
    {
        ::PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

inline void Run(const HANDLE ready)
{
    auto& state{Shared()};
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.lpfnWndProc = Proc;
    type.hInstance = Module();
    type.lpszClassName = ClassName.data();
    ::RegisterClassExW(&type);
    const auto title{std::to_wstring(::GetCurrentProcessId())};
    state.window = ::CreateWindowExW(
        0, ClassName.data(), title.c_str(), 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
    ::SetEvent(ready);
    if (!state.window)
    {
        return;
    }
    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        ::DispatchMessageW(&msg);
    }
}

// Each renderer holds the channel while it exists; the window lives while
// any renderer of the process does.
inline void Retain(Handler handler)
{
    auto& state{Shared()};
    std::lock_guard guard(state.lock);
    if (state.users++)
    {
        return;
    }
    state.handler = std::move(handler);
    const HANDLE ready{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!ready)
    {
        return;
    }
    state.thread = std::thread(Run, ready);
    ::WaitForSingleObject(ready, 5000);
    ::CloseHandle(ready);
}

// Never with a lock a command may take: the last release waits for the thread.
inline void Release()
{
    auto& state{Shared()};
    std::lock_guard guard(state.lock);
    if (!state.users || --state.users)
    {
        return;
    }
    if (state.window)
    {
        ::PostMessageW(state.window, WM_CLOSE, 0, 0);
    }
    if (state.thread.joinable())
    {
        state.thread.join();
    }
    state.window = nullptr;
    state.handler = nullptr;
    // Window classes of a DLL outlive its unloading otherwise.
    ::UnregisterClassW(ClassName.data(), Module());
}

// "Section.key" as in Settings.ini; the section may contain dots itself.
[[nodiscard]] inline bool SplitName(const std::string& name, std::string& section, std::string& key)
{
    const auto dot{name.rfind('.')};
    if ((dot == std::string::npos) || !dot || (dot + 1 == name.size()))
    {
        return false;
    }
    section = name.substr(0, dot);
    key = name.substr(dot + 1);
    return true;
}

// The Ctrl+J text as INI lines: [Heading] and Label=value; wrapped values
// join their row again.
[[nodiscard]] inline std::string StatisticsLines(const std::wstring& text, std::string (*utf8)(const wchar_t*))
{
    std::string out;
    std::size_t at{0U};
    while (at < text.size())
    {
        auto end{text.find(L'\n', at)};
        if (end == std::wstring::npos)
        {
            end = text.size();
        }
        std::wstring line;
        for (std::size_t i{at}; i < end; ++i)
        {
            if (text[i] == L'\x02')
            {
                ++i;
            }
            else
            {
                line += text[i];
            }
        }
        at = end + 1U;
        if (line.empty())
        {
            continue;
        }
        if (line[0] == L'\x01')
        {
            out += "[" + utf8(line.c_str() + 1) + "]\n";
            continue;
        }
        const auto tab{line.find(L'\t')};
        if (tab == std::wstring::npos)
        {
            continue;
        }
        const auto value{utf8(line.c_str() + tab + 1)};
        if (!tab && !out.empty() && (out.back() == '\n'))
        {
            out.insert(out.size() - 1, " " + value);
        }
        else if (tab)
        {
            out += utf8(line.substr(0, tab).c_str()) + "=" + value + "\n";
        }
    }
    return out;
}
} // namespace ControlChannel
