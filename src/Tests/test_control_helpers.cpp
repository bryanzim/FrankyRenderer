// Control-channel name splitting and Ctrl+J text as INI lines.

#include "Renderer/ControlChannel.h"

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

[[nodiscard]] static std::string Utf8(const wchar_t* const text)
{
    std::string out;
    for (const wchar_t* at{text}; *at; ++at)
    {
        out.push_back(static_cast<char>(*at));
    }
    return out;
}

int main()
{
    std::string section, key;
    Require(ControlChannel::SplitName("Tonal.exposure", section, key) && (section == "Tonal") && (key == "exposure"),
            "section and key");
    Require(ControlChannel::SplitName("Color.Mapping.exposure", section, key) && (section == "Color.Mapping") &&
                (key == "exposure"),
            "section may contain dots");
    Require(!ControlChannel::SplitName("exposure", section, key), "name without a section");
    Require(!ControlChannel::SplitName(".exposure", section, key), "empty section");
    Require(!ControlChannel::SplitName("Tonal.", section, key), "empty key");

    const auto lines{
        ControlChannel::StatisticsLines(L"\x01Video\nFormat\tP010\n\t1920x1080\nPeak\t\x02w1000 nits\n", Utf8)};
    Require(lines.find("[Video]\n") != std::string::npos, "heading");
    Require(lines.find("Format=P010 1920x1080\n") != std::string::npos, "wrapped value joins its row");
    Require(lines.find("Peak=1000 nits\n") != std::string::npos, "markup byte and colour code are dropped");
    std::puts("PASS control helpers: SplitName and statistics INI lines");
    return 0;
}
