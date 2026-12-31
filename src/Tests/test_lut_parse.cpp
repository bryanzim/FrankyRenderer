// .cube LUT files: a 2-point cube loads, bad size, truncation and NaN fail.

#include "Renderer/ColorManagement.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

static void WriteText(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

[[nodiscard]] static std::string Cube(const int size, const char* const last = "1 1 1")
{
    std::string text{"LUT_3D_SIZE " + std::to_string(size) + "\n"};
    const int cells{size * size * size};
    for (int i{0}; i < cells; ++i)
    {
        text += (i + 1 == cells) ? last : "0 0 0";
        text += "\n";
    }
    return text;
}

int wmain()
{
    const auto folder{std::filesystem::temp_directory_path() /
                      ("FrankyLutParse_" + std::to_string(::GetCurrentProcessId()))};
    std::filesystem::create_directories(folder);
    RenderSettings settings;
    settings.lutEnabled = true;

    const auto good{folder / L"good.cube"};
    WriteText(good, Cube(2));
    settings.lutPath = good.wstring();
    std::shared_ptr<ColorAssets> assets;
    Require(SUCCEEDED(PrepareColorAssets(settings, assets)) && assets && assets->lut && (assets->lut->size[0] == 2),
            "2-point cube loads");

    const auto tiny{folder / L"tiny.cube"};
    WriteText(tiny, Cube(1));
    settings.lutPath = tiny.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "size 1 is rejected");

    const auto huge{folder / L"huge.cube"};
    WriteText(huge, "LUT_3D_SIZE 66\n");
    settings.lutPath = huge.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "size 66 is rejected");

    const auto truncated{folder / L"truncated.cube"};
    WriteText(truncated, "LUT_3D_SIZE 2\n0 0 0\n");
    settings.lutPath = truncated.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "truncated cube is rejected");

    const auto nan{folder / L"nan.cube"};
    WriteText(nan, Cube(2, "nan 0 0"));
    settings.lutPath = nan.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "non-finite value is rejected");

    const auto over{folder / L"over.cube"};
    WriteText(over, Cube(2, "17 0 0"));
    settings.lutPath = over.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "LUT value above 16 is rejected");

    const auto low{folder / L"low.cube"};
    WriteText(low, Cube(2, "-17 0 0"));
    settings.lutPath = low.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "LUT value below -16 is rejected");

    const auto inf{folder / L"inf.cube"};
    WriteText(inf, Cube(2, "inf 0 0"));
    settings.lutPath = inf.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "infinite LUT value is rejected");

    const auto missingSize{folder / L"nosize.cube"};
    WriteText(missingSize, "0 0 0\n1 1 1\n");
    settings.lutPath = missingSize.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "LUT without a size is rejected");

    const auto oneD{folder / L"one.cube"};
    WriteText(oneD, "LUT_1D_SIZE 2\n0 0 0\n1 1 1\n");
    settings.lutPath = oneD.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "1D cube is rejected");

    const auto large{folder / L"size65.cube"};
    WriteText(large, Cube(65));
    settings.lutPath = large.wstring();
    Require(SUCCEEDED(PrepareColorAssets(settings, assets)) && assets && assets->lut && (assets->lut->size[0] == 65),
            "65-point cube loads");
    settings.lutPath = (folder / L"missing-sdr.cube").wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "missing SDR LUT is rejected");

    settings = {};
    settings.hdrLutEnabled = true;
    const auto hdr{folder / L"hdr.cube"};
    WriteText(hdr, Cube(2));
    settings.hdrLutPath = hdr.wstring();
    Require(SUCCEEDED(PrepareColorAssets(settings, assets)) && assets && assets->hdrLut &&
                (assets->hdrLut->size[0] == 2),
            "HDR 2-point cube loads");
    settings.hdrLutPath = (folder / L"missing.cube").wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "missing HDR LUT is rejected");
    const auto hdrTiny{folder / L"hdr-tiny.cube"};
    WriteText(hdrTiny, Cube(1));
    settings.hdrLutPath = hdrTiny.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "HDR LUT size 1 is rejected");
    const auto hdrTrunc{folder / L"hdr-trunc.cube"};
    WriteText(hdrTrunc, "LUT_3D_SIZE 2\n0 0 0\n");
    settings.hdrLutPath = hdrTrunc.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "truncated HDR cube is rejected");
    const auto hdrNan{folder / L"hdr-nan.cube"};
    WriteText(hdrNan, Cube(2, "nan 0 0"));
    settings.hdrLutPath = hdrNan.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "HDR LUT NaN is rejected");

    settings = {};
    settings.iccEnabled = true;
    settings.iccPath = L"C:\\Windows\\System32\\spool\\drivers\\color\\sRGB Color Space Profile.icm";
    Require(std::filesystem::is_regular_file(settings.iccPath), "Windows sRGB profile");
    Require(SUCCEEDED(PrepareColorAssets(settings, assets)) && assets && assets->icc, "sRGB ICC loads");
    settings.iccIntent = 1;
    Require(SUCCEEDED(PrepareColorAssets(settings, assets)) && assets && assets->icc, "perceptual ICC intent loads");
    settings.iccPath = L"C:\\Windows\\System32\\spool\\drivers\\color\\RSWOP.icm";
    Require(std::filesystem::is_regular_file(settings.iccPath), "Windows CMYK profile");
    Require(FAILED(PrepareColorAssets(settings, assets)), "CMYK ICC is rejected");
    settings.iccPath = L"C:\\Windows\\System32\\spool\\drivers\\color\\wsRGB.cdmp";
    Require(std::filesystem::is_regular_file(settings.iccPath), "Windows WCS RGB profile");
    Require(FAILED(PrepareColorAssets(settings, assets)), "WCS RGB profile is rejected");
    settings.iccPath = L"C:\\Windows\\System32\\spool\\drivers\\color\\wscRGB.cdmp";
    Require(std::filesystem::is_regular_file(settings.iccPath), "Windows WCS compact RGB profile");
    Require(FAILED(PrepareColorAssets(settings, assets)), "WCS compact RGB profile is rejected");
    settings.iccPath = L"C:\\missing-franky.icm";
    Require(FAILED(PrepareColorAssets(settings, assets)), "missing ICC is rejected");
    const auto emptyIcc{folder / L"empty.icm"};
    WriteText(emptyIcc, "");
    settings.iccPath = emptyIcc.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "empty ICC is rejected");
    const auto badIcc{folder / L"bad.icc"};
    WriteText(badIcc, "not an icc");
    settings.iccPath = badIcc.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "truncated ICC is rejected");
    const auto shortIcc{folder / L"short.icm"};
    WriteText(shortIcc, std::string(64, 'x'));
    settings.iccPath = shortIcc.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "ICC shorter than 128 is rejected");
    std::vector<char> header(128U, 0);
    header[12] = 'm';
    header[13] = 'n';
    header[14] = 't';
    header[15] = 'r';
    header[16] = 'R';
    header[17] = 'G';
    header[18] = 'B';
    header[19] = ' ';
    const auto noAcsp{folder / L"noacsp.icm"};
    {
        std::ofstream output(noAcsp, std::ios::binary | std::ios::trunc);
        output.write(header.data(), static_cast<std::streamsize>(header.size()));
    }
    settings.iccPath = noAcsp.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "ICC without acsp is rejected");
    header[36] = 'a';
    header[37] = 'c';
    header[38] = 's';
    header[39] = 'p';
    header[12] = 'p';
    header[13] = 'r';
    header[14] = 't';
    header[15] = 'r';
    const auto printer{folder / L"printer.icm"};
    {
        std::ofstream output(printer, std::ios::binary | std::ios::trunc);
        output.write(header.data(), static_cast<std::streamsize>(header.size()));
    }
    settings.iccPath = printer.wstring();
    Require(FAILED(PrepareColorAssets(settings, assets)), "printer ICC is rejected");

    std::filesystem::remove_all(folder);
    std::puts("PASS colour files: cube LUT, HDR cube LUT, sRGB ICC, perceptual intent, CMYK ICC, WCS profiles, "
              "empty ICC, truncated ICC, LUT size 65, missing colour files, LUT value -17, infinite LUT, "
              "LUT without a size, HDR cube rejects, ICC header rejects");
    return 0;
}
