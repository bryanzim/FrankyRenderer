#pragma once
// Details for the diagnostic log and report: which file a filter really
// comes from, and a media type in full.
#pragma comment(lib, "version.lib")

#ifdef _WIN32
#include <Windows.h>
#include <dshow.h>
#include <dvdmedia.h>
#include <uuids.h>
#endif

#include <array>
#include <cstdio>
#include <string>
#include <vector>

namespace LogDetails
{
// File name (no folder: it may hold the user's name), file version and
// description of the DLL or EXE whose code implements `object`. Several
// DirectVobSub builds share one name and CLSID, and players bring their own
// internal filters, so the registry would not tell (issue 64).
[[nodiscard]] inline std::wstring ObjectModule(IUnknown* const object)
{
    if (!object)
    {
        return {};
    }
    HMODULE module{nullptr};
    const auto code{*reinterpret_cast<const void* const*>(object)};
    if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              static_cast<LPCWSTR>(code),
                              &module))
    {
        return {};
    }
    std::array<wchar_t, 2048U> path{};
    const DWORD length{::GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()))};
    if (!length || (length >= path.size()))
    {
        return {};
    }
    std::wstring result{path.data()};
    if (const auto slash{result.find_last_of(L"\\/")}; slash != std::wstring::npos)
    {
        result.erase(0, slash + 1);
    }
    DWORD handle{0U};
    const DWORD size{::GetFileVersionInfoSizeW(path.data(), &handle)};
    std::vector<BYTE> data(size);
    if (!size || !::GetFileVersionInfoW(path.data(), 0U, size, data.data()))
    {
        return result;
    }
    VS_FIXEDFILEINFO* fixed{nullptr};
    UINT fixedSize{0U};
    if ((VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&fixed), &fixedSize)) && fixed &&
        (fixedSize >= sizeof(*fixed)))
    {
        std::array<wchar_t, 64U> version{};
        ::swprintf_s(version.data(),
                     version.size(),
                     L" %u.%u.%u.%u",
                     HIWORD(fixed->dwFileVersionMS),
                     LOWORD(fixed->dwFileVersionMS),
                     HIWORD(fixed->dwFileVersionLS),
                     LOWORD(fixed->dwFileVersionLS));
        result += version.data();
    }

    struct Translation
    {
        const WORD language, codePage;
    }* translations = nullptr;

    UINT translationSize{0U};
    if ((VerQueryValueW(
            data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &translationSize)) &&
        translations && (translationSize >= sizeof(Translation)))
    {
        std::array<wchar_t, 96U> key{};
        ::swprintf_s(key.data(),
                     key.size(),
                     L"\\StringFileInfo\\%04x%04x\\FileDescription",
                     translations->language,
                     translations->codePage);
        wchar_t* description{nullptr};
        UINT descriptionSize{0U};
        if ((VerQueryValueW(data.data(), key.data(), reinterpret_cast<void**>(&description), &descriptionSize)) &&
            description && (descriptionSize > 1U))
        {
            result += L" (" + std::wstring(description) + L")";
        }
    }
    return result;
}

[[nodiscard]] inline std::string FourCc(const DWORD code)
{
    std::string text;
    for (int i{0}; i < 4; ++i)
    {
        const char c{static_cast<char>((code >> (i * 8U)) & 0xffU)};
        if ((c < 32) || (c > 126))
        {
            return {};
        }
        text += c;
    }
    return text;
}

[[nodiscard]] inline std::string Subtype(const GUID& subtype)
{
    struct Known
    {
        const GUID* guid;
        const char* name;
    };

    static constexpr std::array<Known, 5U> known{{{&MEDIASUBTYPE_RGB32, "RGB32"},
                                                  {&MEDIASUBTYPE_ARGB32, "ARGB32"},
                                                  {&MEDIASUBTYPE_RGB24, "RGB24"},
                                                  {&MEDIASUBTYPE_RGB565, "RGB565"},
                                                  {&MEDIASUBTYPE_RGB555, "RGB555"}}};
    for (const auto& entry : known)
    {
        if (subtype == *entry.guid)
        {
            return entry.name;
        }
    }
    if (auto fourcc{FourCc(subtype.Data1)}; !fourcc.empty())
    {
        return fourcc;
    }
    std::array<char, 16U> text{};
    std::snprintf(text.data(), text.size(), "%08lX", subtype.Data1);
    return text.data();
}

// One line: subtype, format block, size with the sign of the height (the row
// order of RGB), compression, rectangles, aspect ratio and interlacing.
[[nodiscard]] inline std::string MediaType(const AM_MEDIA_TYPE& type)
{
    std::string text{Subtype(type.subtype)};
    const BITMAPINFOHEADER* bitmap{nullptr};
    const RECT* source{nullptr};
    const RECT* target{nullptr};
    REFERENCE_TIME frame{0};
    const VIDEOINFOHEADER2* info2{nullptr};
    if ((type.formattype == FORMAT_VideoInfo) && type.pbFormat && (type.cbFormat >= sizeof(VIDEOINFOHEADER)))
    {
        const auto* info{reinterpret_cast<const VIDEOINFOHEADER*>(type.pbFormat)};
        text += " VIH";
        bitmap = &info->bmiHeader;
        source = &info->rcSource;
        target = &info->rcTarget;
        frame = info->AvgTimePerFrame;
    }
    else if ((type.formattype == FORMAT_VideoInfo2) && type.pbFormat && (type.cbFormat >= sizeof(VIDEOINFOHEADER2)))
    {
        info2 = reinterpret_cast<const VIDEOINFOHEADER2*>(type.pbFormat);
        text += " VIH2";
        bitmap = &info2->bmiHeader;
        source = &info2->rcSource;
        target = &info2->rcTarget;
        frame = info2->AvgTimePerFrame;
    }
    else
    {
        text += " format=" + Subtype(type.formattype);
    }
    std::array<char, 256U> part{};
    if (bitmap)
    {
        const auto compression{FourCc(bitmap->biCompression)};
        std::snprintf(part.data(),
                      part.size(),
                      " %ldx%ld (%s) %ubit compression=%s size=%lu",
                      bitmap->biWidth,
                      bitmap->biHeight,
                      bitmap->biHeight < 0 ? "top-down" : "height>0",
                      static_cast<unsigned>(bitmap->biBitCount),
                      bitmap->biCompression == BI_RGB         ? "BI_RGB"
                      : bitmap->biCompression == BI_BITFIELDS ? "BI_BITFIELDS"
                      : compression.empty()                   ? "?"
                                                              : compression.c_str(),
                      bitmap->biSizeImage);
        text += part.data();
    }
    if (source && target)
    {
        std::snprintf(part.data(),
                      part.size(),
                      " src=%ld,%ld,%ld,%ld dst=%ld,%ld,%ld,%ld frame=%lld",
                      source->left,
                      source->top,
                      source->right,
                      source->bottom,
                      target->left,
                      target->top,
                      target->right,
                      target->bottom,
                      frame);
        text += part.data();
    }
    if (info2)
    {
        std::snprintf(part.data(),
                      part.size(),
                      " aspect=%lu:%lu interlace=%08lX control=%08lX",
                      info2->dwPictAspectRatioX,
                      info2->dwPictAspectRatioY,
                      info2->dwInterlaceFlags,
                      info2->dwControlFlags);
        text += part.data();
    }
    return text;
}
} // namespace LogDetails
