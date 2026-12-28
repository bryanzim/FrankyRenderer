#pragma once

#include "Settings/Settings.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <functional>
#include <string>
#include <utility>
#include <vector>

class Direct2DSettingsHost
{
  public:
    [[nodiscard]] static HWND Create(const HWND parent,
                                     const RECT& bounds,
                                     PlaceboSettings* settings,
                                     const bool standalone = false,
                                     std::function<HRESULT(const PlaceboSettings&)> preview = {},
                                     const bool displayProfiles = false);
    static void Destroy(const HWND hwnd);
    static void Resize(const HWND hwnd, const RECT& bounds);
    static void Save(const HWND hwnd, PlaceboSettings* outSettings);
    // Every English menu text with a note for translators, in menu order.
    [[nodiscard]] static std::vector<std::pair<std::wstring, std::wstring>> TranslatableTexts();
};
