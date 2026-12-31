#pragma once
#pragma comment(lib, "comctl32.lib")

// Event-driven live preview; no timer or playback polling. The host's OK
// commits the session, Cancel / close restores its opening snapshot, including
// the content profiles the menu saves as they change.

#include "Settings/ContentProfiles.h"
#include "Settings/Settings.h"
#include "Settings/SettingsJournal.h"

#ifdef _WIN32
#include <Windows.h>
#include <commctrl.h>
#endif

#include <array>
#include <cstddef>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <map>

namespace LiveSettings
{
inline thread_local bool silent{false};

struct Quiet
{
    bool previous{silent};

    explicit Quiet()
    {
        silent = true;
    }

    ~Quiet()
    {
        silent = previous;
    }
};

[[nodiscard]] inline int Message(const HWND h, const LPCWSTR text, const LPCWSTR title, const UINT flags)
{
    return silent ? IDOK : MessageBoxW(h, text, title, flags);
}

[[nodiscard]] inline bool Enabled()
{
    std::array<wchar_t, 2U> root{}, defer{};
    return !(::GetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", root.data(), static_cast<DWORD>(root.size())) &&
             ::GetEnvironmentVariableW(
                 L"PLACEBO_RENDERER_TEST_DEFER_APPLY", defer.data(), static_cast<DWORD>(defer.size())));
}

inline constexpr UINT ApplyMessage{WM_APP + 219U};

struct Session
{
    IPlaceboSettings* config{nullptr};
    PlaceboSettings opening{};
    bool commit{false};
    std::map<std::wstring, PlaceboSettings> displayOpenings{};
    std::map<std::wstring, DisplayProfiles::Metadata> metadataOpenings{};
    SettingsStore::Node profileOpenings{};
};

inline thread_local std::map<HWND, Session*> sessions;

inline BOOL CALLBACK HideApply(const HWND h, [[maybe_unused]] const LPARAM data)
{
    std::array<wchar_t, 32U> type{};
    std::array<wchar_t, 80U> text{};
    ::GetClassNameW(h, type.data(), static_cast<int>(type.size()));
    ::GetWindowTextW(h, text.data(), static_cast<int>(text.size()));
    if (!::_wcsicmp(type.data(), L"Button") && ((::GetDlgCtrlID(h) == 0x3021) || !std::wcscmp(text.data(), L"Apply") ||
                                                !std::wcscmp(text.data(), L"\u00dcbernehmen")))
    {
        ::ShowWindow(h, SW_HIDE);
    }
    return TRUE;
}

inline LRESULT CALLBACK
Host(const HWND h, const UINT msg, const WPARAM w, const LPARAM l, const UINT_PTR id, const DWORD_PTR data)
{
    auto s{reinterpret_cast<Session*>(data)};
    if (msg == WM_COMMAND)
    {
        if (LOWORD(w) == IDOK)
        {
            s->commit = true;
        }
        if (LOWORD(w) == IDCANCEL)
        {
            s->commit = false;
        }
    }
    if (msg == WM_CLOSE)
    {
        s->commit = false;
    }
    if ((msg == WM_SHOWWINDOW) || (msg == WM_WINDOWPOSCHANGED))
    {
        ::EnumChildWindows(h, HideApply, 0);
    }
    if (msg == WM_NCDESTROY)
    {
        if (!s->commit)
        {
            // Profiles first: restoring the settings makes the renderer read them.
            ContentProfiles::Restore(s->profileOpenings);
            if (s->displayOpenings.empty())
            {
                s->config->SetSettings(&s->opening);
            }
            else
            {
                for (auto& [profileId, opening] : s->displayOpenings)
                {
                    s->config->SetSettings(&opening);
                }
            }
            for (const auto& [profileId, metadata] : s->metadataOpenings)
            {
                DisplayProfiles::WriteMetadata(profileId, metadata);
            }
        }
        SettingsJournal::End();
        sessions.erase(h);
        s->config->Release();
        ::RemoveWindowSubclass(h, Host, id);
        delete s;
    }
    return DefSubclassProc(h, msg, w, l);
}

struct Page
{
    std::function<HRESULT()> apply;
    bool pending{false}, running{false};
};

[[nodiscard]] inline bool Incomplete(const HWND h)
{
    std::array<wchar_t, 32U> cls{};
    ::GetClassNameW(h, cls.data(), static_cast<int>(cls.size()));
    if (::_wcsicmp(cls.data(), L"Edit") && ::_wcsicmp(cls.data(), L"ComboBox"))
    {
        return false;
    }
    std::array<wchar_t, 1024U> text{};
    ::GetWindowTextW(h, text.data(), static_cast<int>(text.size()));
    const std::size_t n{std::wcslen(text.data())};
    return !n || !std::wcscmp(text.data(), L"-") || !std::wcscmp(text.data(), L"+") || (text[n - 1U] == L'.') ||
           (text[n - 1U] == L',');
}

inline LRESULT CALLBACK
PageProc(const HWND h, const UINT msg, const WPARAM w, const LPARAM l, const UINT_PTR id, const DWORD_PTR data)
{
    const auto p{reinterpret_cast<Page*>(data)};
    if (msg == WM_NCDESTROY)
    {
        ::RemoveWindowSubclass(h, PageProc, id);
        const auto result{DefSubclassProc(h, msg, w, l)};
        delete p;
        return result;
    }
    if (msg == ApplyMessage)
    {
        p->pending = false;
        if (!p->running && !Incomplete(::GetFocus()))
        {
            p->running = true;
            {
                Quiet quiet;
                p->apply();
            }
            p->running = false;
        }
        return 0;
    }
    const auto result{DefSubclassProc(h, msg, w, l)};
    DWORD_PTR current{0U};
    if (!::GetWindowSubclass(h, PageProc, id, &current) || (current != data))
    {
        return result;
    }
    if ((msg == WM_COMMAND) && !p->running)
    {
        const auto e{HIWORD(w)};
        if ((e == EN_CHANGE) || (e == CBN_SELCHANGE) || (e == CBN_EDITCHANGE) || (e == BN_CLICKED) || (e == LBN_DBLCLK))
        {
            if (!p->pending)
            {
                p->pending = true;
                ::PostMessageW(h, ApplyMessage, 0U, 0U);
            }
        }
    }
    return result;
}

inline void AttachEditor(const HWND page, std::function<HRESULT()> apply)
{
    if (!Enabled())
    {
        return;
    }
    DWORD_PTR existing{0U};
    if (!::GetWindowSubclass(page, PageProc, 219U, &existing))
    {
        const auto p{new Page{std::move(apply)}};
        if (!::SetWindowSubclass(page, PageProc, 219U, reinterpret_cast<DWORD_PTR>(p)))
        {
            delete p;
        }
    }
}

inline void Attach(const HWND page, IPlaceboSettings* const config, std::function<HRESULT()> apply)
{
    if (!Enabled())
    {
        return;
    }
    const HWND host{::GetAncestor(page, GA_ROOT)};
    if (!sessions.count(host))
    {
        auto s{new Session{config}};
        if (FAILED(config->GetSettings(&s->opening)))
        {
            delete s;
            return;
        }
        config->AddRef();
        s->displayOpenings.emplace(s->opening.displayProfile.data(), s->opening);
        s->profileOpenings = ContentProfiles::Capture();
        if (!::SetWindowSubclass(host, Host, 219U, reinterpret_cast<DWORD_PTR>(s)))
        {
            config->Release();
            delete s;
            return;
        }
        sessions[host] = s;
        SettingsJournal::Begin();
    }
    AttachEditor(page, std::move(apply));
    ::EnumChildWindows(host, HideApply, 0);
}

inline void RememberMetadata(const HWND page, const std::wstring& id)
{
    const auto found{sessions.find(::GetAncestor(page, GA_ROOT))};
    if ((found != sessions.end()) && !found->second->metadataOpenings.count(id))
    {
        found->second->metadataOpenings.emplace(id, DisplayProfiles::ReadMetadata(id));
    }
}

inline void RememberDisplay(const HWND page, const PlaceboSettings& next)
{
    auto found{sessions.find(::GetAncestor(page, GA_ROOT))};
    if ((found == sessions.end()) || !next.displayProfile[0])
    {
        return;
    }
    auto& openings{found->second->displayOpenings};
    if (!openings.count(next.displayProfile.data()))
    {
        openings.emplace(next.displayProfile.data(), LoadSettings(next.displayProfile.data()));
    }
}
} // namespace LiveSettings
