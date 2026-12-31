#pragma once

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>

namespace SettingsLayout
{
inline constexpr float SidebarWidth{260.f};
inline constexpr float RowHeight{54.f};

// Work area is in physical pixels; preferred is measured at the initial DPI.
[[nodiscard]] inline SIZE ContentSize(const SIZE preferred, const UINT initialDpi, const UINT dpi)
{
    return {std::min(::MulDiv(preferred.cx, dpi, initialDpi), ::MulDiv(960U, dpi, 96U)),
            std::min(::MulDiv(preferred.cy, dpi, initialDpi), ::MulDiv(620U, dpi, 96U))};
}

[[nodiscard]] inline SIZE FitFrame(const SIZE frame, const SIZE work, const UINT dpi)
{
    const int margin{::MulDiv(24U, dpi, 96U)};
    return {std::max(1L, std::min(frame.cx, std::min(work.cx - 2 * margin, work.cx * 9 / 10))),
            std::max(1L, std::min(frame.cy, std::min(work.cy - 2 * margin, work.cy * 9 / 10)))};
}
} // namespace SettingsLayout
