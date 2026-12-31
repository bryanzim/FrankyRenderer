#pragma once

// OUTOFCONTEXT WinEvent hooks run on the thread that installed them, and that
// thread must retrieve messages. Hooks live on this dedicated loop so they
// still arrive while the renderer video thread owns the D3D swapchain.

#ifdef _WIN32
#include <Windows.h>
#endif

#include <mutex>

namespace WinEventPump
{
inline constexpr UINT TaskMessage{WM_APP + 0x4b5U};

using Task = void (*)(void*);

inline std::mutex startLock;
inline HANDLE thread{nullptr};
inline HANDLE ready{nullptr};
inline HWND marshal{nullptr};

inline LRESULT CALLBACK MarshalProcedure(const HWND hwnd, const UINT msg, const WPARAM w, const LPARAM l)
{
    if (msg == TaskMessage)
    {
        reinterpret_cast<Task>(w)(reinterpret_cast<void*>(l));
        return 0;
    }
    return ::DefWindowProcW(hwnd, msg, w, l);
}

inline DWORD WINAPI Loop(void*)
{
    MSG primed;
    ::PeekMessageW(&primed, nullptr, 0U, 0U, PM_NOREMOVE);
    WNDCLASSW wc{};
    wc.lpfnWndProc = MarshalProcedure;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FrankyWinEventPump";
    ::RegisterClassW(&wc);
    marshal = ::CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    ::SetEvent(ready);
    MSG message;
    while (::GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        ::TranslateMessage(&message);
        ::DispatchMessageW(&message);
    }
    return 0;
}

[[nodiscard]] inline bool Ensure()
{
    const std::lock_guard guard(startLock);
    if (marshal)
    {
        return true;
    }
    if (!ready)
    {
        ready = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    if (!ready)
    {
        return false;
    }
    if (!thread)
    {
        thread = ::CreateThread(nullptr, 0U, Loop, nullptr, 0U, nullptr);
    }
    if (!thread)
    {
        return false;
    }
    return (::WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0) && marshal;
}

inline void Run(const Task task, void* const context)
{
    if (!Ensure() || !marshal)
    {
        return;
    }
    if (::GetCurrentThreadId() != ::GetWindowThreadProcessId(marshal, nullptr))
    {
        ::SendMessageW(marshal, TaskMessage, reinterpret_cast<WPARAM>(task), reinterpret_cast<LPARAM>(context));
        return;
    }
    if (task)
    {
        task(context);
    }
}

struct HookRequest
{
    DWORD minEvent;
    DWORD maxEvent;
    WINEVENTPROC procedure;
    HWINEVENTHOOK hook{nullptr};
};

inline void Install(void* const context)
{
    auto& request{*static_cast<HookRequest*>(context)};
    request.hook = ::SetWinEventHook(request.minEvent,
                                     request.maxEvent,
                                     nullptr,
                                     request.procedure,
                                     ::GetCurrentProcessId(),
                                     0,
                                     WINEVENT_OUTOFCONTEXT);
}

[[nodiscard]] inline HWINEVENTHOOK Hook(const DWORD minEvent, const DWORD maxEvent, const WINEVENTPROC procedure)
{
    if (!Ensure())
    {
        return nullptr;
    }
    HookRequest request{minEvent, maxEvent, procedure};
    Run(Install, &request);
    return request.hook;
}
} // namespace WinEventPump
