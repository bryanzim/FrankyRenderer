#pragma once

// Marks the open settings window (its property frame). The mark sits on the
// window, so it also works when the player loaded the renderer from another
// folder than the registered one, which provides the settings page.

#ifdef _WIN32
#include <Windows.h>
#endif

#include <array>

inline constexpr auto OpenMenuMark{std::to_array(L"FrankyRenderer.OpenMenu")};

// Brings the open settings window of this process to the front. False when none
// is open.
[[nodiscard]] inline bool ShowOpenMenu()
{
    HWND menu{nullptr};
    ::EnumWindows(
        [](const HWND window, const LPARAM result) -> BOOL
        {
            DWORD process{0U};
            ::GetWindowThreadProcessId(window, &process);
            if ((process != ::GetCurrentProcessId()) || !::GetPropW(window, OpenMenuMark.data()))
            {
                return TRUE;
            }
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&menu));
    if (!menu)
    {
        return false;
    }
    ::SetForegroundWindow(menu);
    return true;
}
