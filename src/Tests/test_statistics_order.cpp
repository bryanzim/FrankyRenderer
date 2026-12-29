// Ctrl+J statistics rows keep their fixed sections and order.

#include "Renderer/StatisticsOrder.h"

#include <cstdio>
#include <cstdlib>
#include <string>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

int main()
{
    const std::wstring written{L"\x01Performance\nGPU\t12%\n\x01Video\nFormat\tP010\nSize\t1920x1080\nextra line\n"
                               L"Mystery\tkept\n"
                               L"\x01"
                               L"Display\nOutput\tHDR\nSignal\tPQ\n"};
    const auto arranged{StatisticsOrder::Arrange(written)};
    const auto display{arranged.find(std::wstring{L'\x01'} + L"Display")};
    const auto video{arranged.find(L"\x01Video")};
    const auto performance{arranged.find(L"\x01Performance")};
    Require((display != std::wstring::npos) && (video != std::wstring::npos) && (performance != std::wstring::npos) &&
                (display < video) && (video < performance),
            "sections follow Display, Video, Performance");
    Require(arranged.find(L"Signal\tPQ") < arranged.find(L"Output\tHDR"), "Signal stays before Output");
    Require(arranged.find(L"Format\tP010") < arranged.find(L"Size\t1920x1080"), "Format stays before Size");
    const auto size{arranged.find(L"Size\t1920x1080")};
    const auto extra{arranged.find(L"extra line")};
    const auto mystery{arranged.find(L"Mystery\tkept")};
    Require((size != std::wstring::npos) && (extra != std::wstring::npos) && (mystery != std::wstring::npos) &&
                (size < extra) && (extra < mystery),
            "a wrapped line and an unknown row stay after the previous named row");
    std::puts("PASS statistics order: sections, named rows, wrapped and unknown rows");
    return 0;
}
