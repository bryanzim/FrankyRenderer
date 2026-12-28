#pragma once
// Menu translations. The English text is the source and the lookup key
// (gettext style); translations/<language>.po files from Weblate are embedded
// in the renderer as "PO" resources named by language (de, pt_BR, ...).
// Missing or empty translations fall back to English.

// Empty: follow the Windows display language. Otherwise a resource name.

#include "UI/MenuTheme.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

inline std::wstring g_menuLanguage;
// Bumped on every change so open views rebuild their texts.
inline int g_menuLanguageVersion{0};

namespace MenuTranslation
{
[[nodiscard]] inline HMODULE Module()
{
    HMODULE module{nullptr};
    ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast<LPCWSTR>(&Module),
                         &module);
    return module;
}

[[nodiscard]] inline std::wstring Upper(std::wstring text)
{
    ::CharUpperBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

// gettext tag (pt_BR) to Windows locale name (pt-BR).
[[nodiscard]] inline std::wstring LocaleName(std::wstring tag)
{
    std::replace(tag.begin(), tag.end(), L'_', L'-');
    return tag;
}

[[nodiscard]] inline std::wstring Utf8(const std::string& text)
{
    if (text.empty())
    {
        return {};
    }
    const int count{::MultiByteToWideChar(CP_UTF8, 0U, text.data(), static_cast<int>(text.size()), nullptr, 0U)};
    std::wstring out(static_cast<std::size_t>(std::max(0, count)), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0U, text.data(), static_cast<int>(text.size()), out.data(), count);
    return out;
}

// Minimal .po reader: msgid/msgstr with continuation lines and C escapes.
// Context lines are ignored; fuzzy, plural and empty translations are skipped.
[[nodiscard]] inline std::unordered_map<std::wstring, std::wstring> Parse(const std::string& po)
{
    std::unordered_map<std::wstring, std::wstring> out;
    std::string id, str, ignored;
    std::string* target{nullptr};
    bool fuzzyNext{false}, fuzzy{false}, plural{false};
    const auto flush{[&]
                     {
                         if (!id.empty() && !str.empty() && !fuzzy && !plural)
                         {
                             out[Utf8(id)] = Utf8(str);
                         }
                         id.clear();
                         str.clear();
                         target = nullptr;
                         fuzzy = plural = false;
                     }};
    const auto unquote{[](const std::string& line)
                       {
                           std::string value;
                           const auto first{line.find('"')}, last{line.rfind('"')};
                           if ((first == std::string::npos) || (last <= first))
                           {
                               return value;
                           }
                           for (std::size_t i{first + 1U}; i < last; ++i)
                           {
                               char c{line[i]};
                               if ((c == '\\') && (i + 1U < last))
                               {
                                   c = line[++i];
                                   c = c == 'n' ? '\n' : c == 't' ? '\t' : c;
                               }
                               value += c;
                           }
                           return value;
                       }};
    std::size_t at{0U};
    while (at < po.size())
    {
        auto end{po.find('\n', at)};
        if (end == std::string::npos)
        {
            end = po.size();
        }
        std::string line{po.substr(at, end - at)};
        at = end + 1U;
        if (!line.empty() && (line.back() == '\r'))
        {
            line.pop_back();
        }
        if (line.empty())
        {
            if (target)
            {
                flush();
            }
        }
        else if (line[0] == '#')
        {
            if (target)
            {
                flush();
            }
            if ((line.rfind("#,", 0) == 0) && (line.find("fuzzy") != std::string::npos))
            {
                fuzzyNext = true;
            }
        }
        else if (line.rfind("msgctxt", 0) == 0)
        {
            if (target)
            {
                flush();
            }
            target = &ignored;
        }
        else if ((line.rfind("msgid_plural", 0) == 0) || (line.rfind("msgstr[", 0) == 0))
        {
            plural = true;
            target = &ignored;
        }
        else if (line.rfind("msgid ", 0) == 0)
        {
            if (target && (target != &ignored))
            {
                flush();
            }
            fuzzy = fuzzyNext;
            fuzzyNext = false;
            id = unquote(line);
            target = &id;
        }
        else if (line.rfind("msgstr ", 0) == 0)
        {
            str = unquote(line);
            target = &str;
        }
        else if ((line[0] == '"') && target)
        {
            *target += unquote(line);
        }
    }
    flush();
    return out;
}

[[nodiscard]] inline std::string Resource(const std::wstring& name)
{
    const HMODULE module{Module()};
    const HRSRC found{::FindResourceW(module, name.c_str(), L"PO")};
    const HGLOBAL data{found ? ::LoadResource(module, found) : nullptr};
    const auto bytes{data ? static_cast<const char*>(LockResource(data)) : nullptr};
    return bytes ? std::string(bytes, SizeofResource(module, found)) : std::string();
}

// Embedded languages as resource names (upper case, as the resource compiler stores them).
[[nodiscard]] inline std::vector<std::wstring> Embedded()
{
    std::vector<std::wstring> names;
    ::EnumResourceNamesW(
        Module(),
        L"PO",
        [](HMODULE, LPCWSTR, const LPWSTR name, const LONG_PTR param) -> BOOL
        {
            if (!IS_INTRESOURCE(name))
            {
                reinterpret_cast<std::vector<std::wstring>*>(param)->push_back(name);
            }
            return TRUE;
        },
        reinterpret_cast<LONG_PTR>(&names));
    std::sort(names.begin(), names.end());
    return names;
}

// Resource for a Windows locale ("de-DE"): exact match, then language and
// script ("zh-CN" lists "Hani;Hans;" -> zh_Hans, as Weblate names Chinese),
// then the base language.
[[nodiscard]] inline std::wstring Match(std::wstring locale)
{
    std::array<wchar_t, 64U> scripts{};
    const bool scripted{
        ::GetLocaleInfoEx(locale.c_str(), LOCALE_SSCRIPTS, scripts.data(), static_cast<int>(scripts.size())) > 1};
    std::replace(locale.begin(), locale.end(), L'-', L'_');
    const auto base{locale.substr(0, locale.find(L'_'))};
    std::vector<std::wstring> candidates{Upper(locale)};
    for (std::wstring rest{scripted ? scripts.data() : L""}; !rest.empty();)
    {
        const auto end{rest.find(L';')};
        candidates.push_back(Upper(base + L"_" + rest.substr(0, end)));
        rest = end == std::wstring::npos ? L"" : rest.substr(end + 1);
    }
    candidates.push_back(Upper(base));
    const auto names{Embedded()};
    for (const auto& candidate : candidates)
    {
        if (std::find(names.begin(), names.end(), candidate) != names.end())
        {
            return candidate;
        }
    }
    return {};
}

[[nodiscard]] inline std::wstring WindowsLanguage()
{
    std::array<wchar_t, LOCALE_NAME_MAX_LENGTH> locale{};
    if (!LCIDToLocaleName(
            MAKELCID(::GetUserDefaultUILanguage(), SORT_DEFAULT), locale.data(), static_cast<int>(locale.size()), 0))
    {
        return {};
    }
    return Match(locale.data());
}

// Language name in that language ("Deutsch"), for the language list.
[[nodiscard]] inline std::wstring NativeName(const std::wstring& resource)
{
    std::array<wchar_t, 128U> name{};
    if (::GetLocaleInfoEx(
            LocaleName(resource).c_str(), LOCALE_SNATIVELANGUAGENAME, name.data(), static_cast<int>(name.size())) > 1)
    {
        ::CharUpperBuffW(name.data(), 1);
        return name.data();
    }
    return resource;
}

struct Catalog
{
    int version{-1};
    std::wstring language;
    std::unordered_map<std::wstring, std::wstring> text;
};

[[nodiscard]] inline Catalog& Active()
{
    static Catalog catalog;
    if (catalog.version != g_menuLanguageVersion)
    {
        catalog.version = g_menuLanguageVersion;
        catalog.language = g_menuLanguage == L"en"  ? std::wstring()
                           : g_menuLanguage.empty() ? WindowsLanguage()
                                                    : Upper(g_menuLanguage);
        catalog.text = catalog.language.empty() ? decltype(catalog.text){} : Parse(Resource(catalog.language));
    }
    return catalog;
}
} // namespace MenuTranslation

// BCP 47 name of the menu language ("zh-Hans", "pt-BR"), "en-us" for English.
// Text is laid out with it so CJK characters fall back to one matching font
// instead of a Japanese or Traditional Chinese font per character.
[[nodiscard]] inline std::wstring MenuLocale()
{
    const auto tag{MenuTranslation::Active().language};
    if (tag.empty())
    {
        return L"en-us";
    }
    std::wstring out;
    std::size_t start{0U};
    for (int part{0}; start <= tag.size(); ++part)
    {
        const auto end{std::min(tag.find(L'_', start), tag.size())};
        auto piece{tag.substr(start, end - start)};
        for (std::size_t i{0U}; i < piece.size(); ++i)
        {
            piece[i] = ((part == 0) || ((piece.size() == 4U) && (i > 0U))) ? static_cast<wchar_t>(towlower(piece[i]))
                                                                           : static_cast<wchar_t>(towupper(piece[i]));
        }
        out += (part ? L"-" : L"") + piece;
        start = end + 1U;
    }
    return out;
}

// GDI font for menu controls drawn without DirectWrite (lists, edit fields):
// GDI font linking would also mix fonts for CJK text.
[[nodiscard]] inline const wchar_t* MenuGdiFont()
{
    const auto locale{MenuLocale()};
    if ((locale.rfind(L"zh-Hant", 0) == 0) || (locale == L"zh-TW") || (locale == L"zh-HK"))
    {
        return L"Microsoft JhengHei UI";
    }
    if (locale.rfind(L"zh", 0) == 0)
    {
        return L"Microsoft YaHei UI";
    }
    if (locale.rfind(L"ja", 0) == 0)
    {
        return L"Yu Gothic UI";
    }
    if (locale.rfind(L"ko", 0) == 0)
    {
        return L"Malgun Gothic";
    }
    return L"Segoe UI";
}

// Translated menu text; English when no translation exists.
[[nodiscard]] inline std::wstring Tr(const std::wstring& english)
{
    if (english.empty())
    {
        return english;
    }
    const auto& text{MenuTranslation::Active().text};
    const auto found{text.find(english)};
    return found == text.end() ? english : found->second;
}

inline void LoadMenuLanguage()
{
    std::array<wchar_t, 32U> value{};
    DWORD size{sizeof(value)};
    const std::wstring language{SettingsStore::Get(MenuAppearanceKey(), L"Language", REG_SZ, value.data(), &size) ==
                                        ERROR_SUCCESS
                                    ? value.data()
                                    : L""};
    if (language != g_menuLanguage)
    {
        g_menuLanguage = language;
        ++g_menuLanguageVersion;
    }
}

// "" follows Windows, "en" forces English, otherwise an embedded language.
inline void SetMenuLanguage(const std::wstring& language)
{
    if (language == g_menuLanguage)
    {
        return;
    }
    g_menuLanguage = language;
    ++g_menuLanguageVersion;
    SettingsStore::Put(MenuAppearanceKey(),
                       L"Language",
                       REG_SZ,
                       language.c_str(),
                       static_cast<DWORD>((language.size() + 1U) * sizeof(wchar_t)));
}
