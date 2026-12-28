#pragma once

// Observe only this process's native move/size loop. The player window is
// neither subclassed nor paused; video delivery continues while its image holds.

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>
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

inline thread_local std::vector<Entry> windows;
inline thread_local HWINEVENTHOOK hook{nullptr};

inline void CALLBACK Procedure([[maybe_unused]] const HWINEVENTHOOK eventHook,
                               const DWORD event,
                               const HWND root,
                               [[maybe_unused]] const LONG object,
                               [[maybe_unused]] const LONG child,
                               [[maybe_unused]] const DWORD thread,
                               [[maybe_unused]] const DWORD time)
{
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
    if (std::any_of(windows.begin(), windows.end(), [&](Entry& e) { return e.video == video; }))
    {
        return;
    }
    if (!hook)
    {
        hook = ::SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART,
                                 EVENT_SYSTEM_MOVESIZEEND,
                                 nullptr,
                                 Procedure,
                                 ::GetCurrentProcessId(),
                                 0,
                                 WINEVENT_OUTOFCONTEXT);
    }
    if (hook)
    {
        windows.push_back({video});
    }
}

inline void Detach(const HWND video)
{
    windows.erase(std::remove_if(windows.begin(), windows.end(), [&](Entry& e) { return e.video == video; }),
                  windows.end());
    if (windows.empty() && hook)
    {
        ::UnhookWinEvent(hook);
        hook = nullptr;
    }
}
} // namespace ResizeGesture
