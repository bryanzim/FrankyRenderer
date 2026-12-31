#pragma once

// Observe only this process's native move/size loop. The player window is
// neither subclassed nor paused; video delivery continues while its image holds.
// The hook lives on WinEventPump so move/size events still reach the renderer.

#include "Renderer/WinEventPump.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>
#include <mutex>
#include <vector>

namespace ResizeGesture
{
inline constexpr UINT EndMessage{WM_APP + 0x4b3U};
inline constexpr UINT_PTR Timer{0x4652535aU};
inline constexpr UINT QuietMilliseconds{50U};

struct Entry
{
    HWND video;
    HWND root{nullptr};
    RECT initial{};
    bool active{false};
    ULONGLONG changedAt{0U};
};

inline std::mutex hookLock;
inline std::mutex lock;
inline std::vector<Entry> windows;
inline HWINEVENTHOOK hook{nullptr};

inline void CALLBACK Procedure([[maybe_unused]] const HWINEVENTHOOK eventHook,
                               const DWORD event,
                               const HWND root,
                               [[maybe_unused]] const LONG object,
                               [[maybe_unused]] const LONG child,
                               [[maybe_unused]] const DWORD thread,
                               [[maybe_unused]] const DWORD time)
{
    const std::lock_guard guard(lock);
    for (auto& entry : windows)
    {
        if ((event == EVENT_SYSTEM_MOVESIZESTART) && (::GetAncestor(entry.video, GA_ROOT) == root))
        {
            entry.root = root;
            entry.active = ::GetClientRect(entry.video, &entry.initial) != FALSE;
        }
        else if ((event == EVENT_SYSTEM_MOVESIZEEND) && entry.active && (entry.root == root))
        {
            entry.active = false;
            ::PostMessageW(entry.video, EndMessage, 0U, 0U);
        }
    }
}

[[nodiscard]] inline bool Resizing(const HWND video)
{
    const std::lock_guard guard(lock);
    for (auto& entry : windows)
    {
        RECT current{};
        if ((entry.video == video) && entry.active && (::GetAncestor(video, GA_ROOT) == entry.root) &&
            ::GetClientRect(video, &current))
        {
            if ((current.right == entry.initial.right) && (current.bottom == entry.initial.bottom))
            {
                return false;
            }
            entry.initial = current;
            entry.changedAt = ::GetTickCount64();
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline UINT Remaining(const HWND video)
{
    const std::lock_guard guard(lock);
    for (auto& entry : windows)
    {
        if ((entry.video == video) && entry.active)
        {
            const auto elapsed{::GetTickCount64() - entry.changedAt};
            return elapsed < QuietMilliseconds ? static_cast<UINT>(QuietMilliseconds - elapsed) : 0U;
        }
    }
    return 0;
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
            windows.push_back({video});
            return;
        }
    }
    const HWINEVENTHOOK installed{WinEventPump::Hook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, Procedure)};
    const std::lock_guard guard(lock);
    hook = installed;
    if (hook)
    {
        windows.push_back({video});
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
} // namespace ResizeGesture
