#pragma once

// Moving a host does not necessarily move/repaint its child video window.
// Listen only to location events in this process. The hook lives on
// WinEventPump; the video window still receives the posted redraw.
// No polling, host subclass, renderer pointer or cross-process injection.

#include "Renderer/WinEventPump.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>
#include <mutex>
#include <vector>

namespace MonitorChange
{
inline constexpr UINT Message{WM_APP + 0x4b2U};

struct Entry
{
    HWND video;
    HMONITOR monitor;
};

inline std::mutex hookLock;
inline std::mutex lock;
inline std::vector<Entry> windows;
inline HWINEVENTHOOK hook{nullptr};

inline void Observe(const HWND changed)
{
    for (auto& entry : windows)
    {
        if ((changed != entry.video) && (changed != ::GetAncestor(entry.video, GA_ROOT)))
        {
            continue;
        }
        auto next{::MonitorFromWindow(entry.video, MONITOR_DEFAULTTONEAREST)};
        if (next && (next != entry.monitor))
        {
            entry.monitor = next;
            ::PostMessageW(entry.video, Message, 0U, 0U);
        }
    }
}

inline void CALLBACK Procedure([[maybe_unused]] const HWINEVENTHOOK eventHook,
                               const DWORD event,
                               const HWND hwnd,
                               const LONG object,
                               const LONG child,
                               [[maybe_unused]] const DWORD thread,
                               [[maybe_unused]] const DWORD time)
{
    if ((event == EVENT_OBJECT_LOCATIONCHANGE) && (object == OBJID_WINDOW) && (child == CHILDID_SELF))
    {
        const std::lock_guard guard(lock);
        Observe(hwnd);
    }
}

inline void Attach(const HWND video)
{
    if (::GetWindowThreadProcessId(video, nullptr) != ::GetCurrentThreadId())
    {
        return;
    }
    const std::lock_guard serial(hookLock);
    {
        const std::lock_guard guard(lock);
        if (std::any_of(windows.begin(), windows.end(), [&](Entry& e) { return e.video == video; }))
        {
            return;
        }
        if (hook)
        {
            windows.push_back({video, ::MonitorFromWindow(video, MONITOR_DEFAULTTONEAREST)});
            return;
        }
    }
    const HWINEVENTHOOK installed{
        WinEventPump::Hook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, Procedure)};
    const std::lock_guard guard(lock);
    hook = installed;
    if (hook)
    {
        windows.push_back({video, ::MonitorFromWindow(video, MONITOR_DEFAULTTONEAREST)});
    }
}

inline void Detach(const HWND video)
{
    HWINEVENTHOOK remove{nullptr};
    {
        const std::lock_guard serial(hookLock);
        const std::lock_guard guard(lock);
        windows.erase(std::remove_if(windows.begin(), windows.end(), [&](Entry& e) { return e.video == video; }),
                      windows.end());
        if (windows.empty() && hook)
        {
            remove = hook;
            hook = nullptr;
        }
    }
    if (remove)
    {
        ::UnhookWinEvent(remove);
    }
}
} // namespace MonitorChange
