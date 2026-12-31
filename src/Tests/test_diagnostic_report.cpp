#include "Renderer/DiagnosticReport.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>

static void Require(const bool ok, const char* const message)
{
    if (ok)
    {
        return;
    }
    std::printf("FAIL %s\n", message);
    std::exit(1);
}

int main()
{
    std::array<wchar_t, 80U> root{};
    std::array<wchar_t, 260U> appData{};
    ::swprintf_s(root.data(), root.size(), L"Software\\PlaceboRendererTest_diag_%lu", ::GetCurrentProcessId());
    ::SetEnvironmentVariableW(L"PLACEBO_RENDERER_TEST_ROOT", root.data());
    const auto folder{std::filesystem::temp_directory_path() /
                      (L"FrankyDiag" + std::to_wstring(::GetCurrentProcessId()))};
    std::filesystem::create_directories(folder);
    ::wcscpy_s(appData.data(), appData.size(), folder.c_str());
    ::SetEnvironmentVariableW(L"LOCALAPPDATA", appData.data());

    Require(!TraceEnabled(), "tests never write a log");
    Trace("not written");
    Require(!std::filesystem::exists(Diagnostics::LogFile()), "nothing is recorded unless it is switched on");

    Require(!Diagnostics::Armed(), "off by default");
    Diagnostics::SetArmed(true);
    Require(Diagnostics::Armed(), "switch stays on for the next start");
    Require(Diagnostics::ConsumeArmed() && !Diagnostics::Armed(), "one session uses it up");
    Require(!Diagnostics::ConsumeArmed(), "the following session records nothing");
    Diagnostics::SetArmed(true);
    Diagnostics::SetArmed(false);
    Require(!Diagnostics::ConsumeArmed(), "switching off before the restart cancels it");

    Require(Diagnostics::PlainStatistics(L"\x01Video\nDrops\t\x02r2 dropped\x02w") == L"-- Video\nDrops: 2 dropped",
            "statistics lose their on-screen markup");

    const auto settings{Diagnostics::HideSettingPaths("[Renderer]\nicc=D:\\Colour\\my.icc\nsaturation=1\n")};
    Require((settings.find("Colour") == std::string::npos) && (settings.find("saturation=1") != std::string::npos),
            "setting paths are hidden, values stay");

    std::array<wchar_t, MAX_PATH> profile{};
    ::GetEnvironmentVariableW(L"USERPROFILE", profile.data(), static_cast<DWORD>(profile.size()));
    auto hidden{Diagnostics::HidePrivateText(std::wstring(L"file ") + profile.data() + L"\\Videos\\holiday.mkv")};
    Require((hidden.find(profile.data()) == std::wstring::npos) &&
                (hidden.find(L"<user folder>") != std::wstring::npos),
            "the user folder is hidden");

    {
        std::ofstream log(Diagnostics::LogFile(), std::ios::binary);
        log << "2026-11-09 12:00:00 PID=1 Renderer stop begin\n";
    }
    const auto report{Diagnostics::BuildReport("[Renderer]\nsaturation=1\n")};
    for (const wchar_t* part : {L"Renderer: ",
                                L"Player: ",
                                L"Windows: ",
                                L"GPU: ",
                                L"Display ",
                                L"NVIDIA app: ",
                                L"[Now playing]",
                                L"[Log]",
                                L"Renderer stop begin",
                                L"[Settings]",
                                L"saturation=1"})
    {
        if (report.find(part) == std::wstring::npos)
        {
            std::wprintf(L"missing: %ls\n%ls\n", part, report.substr(0, 700).c_str());
            Require(false, "report section");
        }
    }
    Diagnostics::SetLive([] { return std::wstring(L"Filters in graph: LAV\n\x01Video"); });
    Require(Diagnostics::BuildReport("").find(L"-- Video") != std::wstring::npos, "report includes what is playing");
    Diagnostics::SetLive(nullptr);

    std::error_code error;
    std::filesystem::remove_all(folder, error);
    ::RegDeleteTreeW(HKEY_CURRENT_USER, root.data());
    std::puts("PASS diagnostic report: one session switch, private text hidden, report sections");
    return 0;
}
