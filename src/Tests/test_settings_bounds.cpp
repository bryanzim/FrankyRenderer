// Out-of-range black bars, extras, gamma curves and HDR tuning are rejected.

#include "Renderer/Backend.h"
#include "Settings/HdrTuning.h"
#include "Settings/ScalingSettings.h"
#include "Settings/Settings.h"
#include "Settings/TonalSettings.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <limits>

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
    PlaceboSettings settings;
    Require(SUCCEEDED(ValidateSettings(settings)), "defaults");
    Require(ValidBlackBars(settings.blackBars) && ValidExtras(settings.extras) && ValidHdrTuning(settings),
            "default bounds");
    Require(ValidGammaCurve(180) && ValidGammaCurve(280) && ValidGammaCurve(185) && !ValidGammaCurve(179) &&
                !ValidGammaCurve(182),
            "gamma curve is 1.80 to 2.80 in steps of 0.05");

    auto bars{settings};
    bars.blackBars.threshold = 11.f;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar threshold above 10");
    bars = settings;
    bars.blackBars.zoom = 2;
    Require(!ValidBlackBars(bars.blackBars), "black-bar zoom above 1");

    auto extras{settings};
    extras.extras.values[0] = std::numeric_limits<float>::quiet_NaN();
    Require(!ValidExtras(extras.extras) && FAILED(ValidateSettings(extras)), "NaN extra");

    auto gamma{settings};
    gamma.displayGammaCurve = 182;
    Require(FAILED(ValidateSettings(gamma)), "gamma curve off the 0.05 step");

    auto tuning{settings};
    tuning.kneeMinimum = .5f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "knee minimum at 0.5");
    tuning = settings;
    tuning.splineContrast = 1.6f;
    Require(!ValidHdrTuning(tuning), "spline contrast above 1.5");

    auto queues{settings};
    queues.cpuQueue = 1;
    queues.gpuQueue = 2;
    Require(SUCCEEDED(ValidateSettings(queues)), "smallest queues");
    queues.cpuQueue = 32;
    queues.gpuQueue = 16;
    Require(SUCCEEDED(ValidateSettings(queues)), "largest queues");
    queues = settings;
    queues.cpuQueue = 0;
    Require(FAILED(ValidateSettings(queues)), "CPU queue below 1");
    queues = settings;
    queues.cpuQueue = 33;
    Require(FAILED(ValidateSettings(queues)), "CPU queue above 32");
    queues = settings;
    queues.gpuQueue = 1;
    Require(FAILED(ValidateSettings(queues)), "GPU queue below 2");
    queues = settings;
    queues.gpuQueue = 17;
    Require(FAILED(ValidateSettings(queues)), "GPU queue above 16");

    auto hdr{settings};
    hdr.hdrMode = 1;
    Require(SUCCEEDED(ValidateSettings(hdr)), "HDR passthrough");
    hdr.hdrMode = 0;
    Require(FAILED(ValidateSettings(hdr)), "HDR mode below 1");
    hdr.hdrMode = 4;
    Require(FAILED(ValidateSettings(hdr)), "HDR mode above 3");

    auto scene{settings};
    scene.sceneLow = 4.f;
    scene.sceneHigh = 3.f;
    Require(FAILED(ValidateSettings(scene)), "scene low above scene high");
    scene.sceneLow = 0.f;
    scene.sceneHigh = 0.f;
    Require(SUCCEEDED(ValidateSettings(scene)), "scene range off");

    auto tonal{settings};
    tonal.tonal.exposure[0] = 5.f;
    Require(!ValidTonal(tonal.tonal) && FAILED(ValidateSettings(tonal)), "tonal exposure above 4");

    auto scaling{settings};
    ::strcpy_s(scaling.scaling.filters[0].filter.data(), scaling.scaling.filters[0].filter.size(), "not a scaler");
    Require(!ValidScaling(scaling.scaling) && FAILED(ValidateSettings(scaling)), "unknown scaler name");

    auto lut{settings};
    lut.lutEnabled = TRUE;
    Require(FAILED(ValidateSettings(lut)), "LUT enabled with an empty path");
    ::wcscpy_s(lut.lutPath.data(), lut.lutPath.size(), L"C:\\Film.cube");
    Require(SUCCEEDED(ValidateSettings(lut)), "LUT enabled with a path");

    auto deband{settings};
    deband.deband = TRUE;
    deband.debandIterations = 16;
    deband.debandThreshold = 0.f;
    deband.debandRadius = 1000.f;
    deband.debandGrain = -1.f;
    Require(SUCCEEDED(ValidateSettings(deband)), "deband at the allowed edges");
    deband = settings;
    deband.deband = 2;
    Require(FAILED(ValidateSettings(deband)), "deband above 1");
    deband = settings;
    deband.debandIterations = 17;
    Require(FAILED(ValidateSettings(deband)), "deband iterations above 16");
    deband = settings;
    deband.debandIterations = -2;
    Require(FAILED(ValidateSettings(deband)), "deband iterations below -1");
    deband = settings;
    deband.debandThreshold = 1001.f;
    Require(FAILED(ValidateSettings(deband)), "deband threshold above 1000");
    deband = settings;
    deband.debandRadius = -2.f;
    Require(FAILED(ValidateSettings(deband)), "deband radius below the default sentinel");
    deband = settings;
    deband.debandGrain = -2.f;
    Require(FAILED(ValidateSettings(deband)), "deband grain below the default sentinel");

    auto nits{settings};
    nits.hdrNits = 0.f;
    Require(SUCCEEDED(ValidateSettings(nits)), "HDR nits off");
    nits.hdrNits = 80.f;
    Require(SUCCEEDED(ValidateSettings(nits)), "HDR nits at 80");
    nits.hdrNits = 10000.f;
    Require(SUCCEEDED(ValidateSettings(nits)), "HDR nits at 10000");
    nits.hdrNits = 79.f;
    Require(FAILED(ValidateSettings(nits)), "HDR nits below 80");
    nits.hdrNits = 10001.f;
    Require(FAILED(ValidateSettings(nits)), "HDR nits above 10000");

    auto depth{settings};
    depth.displayDepth = 10;
    Require(SUCCEEDED(ValidateSettings(depth)), "display depth 10");
    depth.displayDepth = 7;
    Require(FAILED(ValidateSettings(depth)), "display depth outside the list");

    auto saturation{settings};
    saturation.saturation = 0.f;
    Require(SUCCEEDED(ValidateSettings(saturation)), "saturation at 0");
    saturation.saturation = 100.f;
    Require(SUCCEEDED(ValidateSettings(saturation)), "saturation at 100");
    saturation.saturation = 101.f;
    Require(FAILED(ValidateSettings(saturation)), "saturation above 100");
    saturation.saturation = -0.1f;
    Require(FAILED(ValidateSettings(saturation)), "saturation below 0");

    auto hue{settings};
    hue.hue = 0.f;
    Require(SUCCEEDED(ValidateSettings(hue)), "hue at 0");
    hue.hue = 3.141593f;
    Require(SUCCEEDED(ValidateSettings(hue)), "hue at pi");
    hue.hue = -3.141593f;
    Require(SUCCEEDED(ValidateSettings(hue)), "hue at -pi");
    hue.hue = 3.2f;
    Require(FAILED(ValidateSettings(hue)), "hue above pi");
    hue.hue = -3.2f;
    Require(FAILED(ValidateSettings(hue)), "hue below -pi");

    auto contrast{settings};
    contrast.contrast = 0.f;
    Require(SUCCEEDED(ValidateSettings(contrast)), "contrast at 0");
    contrast.contrast = 100.f;
    Require(SUCCEEDED(ValidateSettings(contrast)), "contrast at 100");
    contrast.contrast = 101.f;
    Require(FAILED(ValidateSettings(contrast)), "contrast above 100");
    contrast.contrast = -0.1f;
    Require(FAILED(ValidateSettings(contrast)), "contrast below 0");

    auto sdr{settings};
    sdr.sdrNits = 40.f;
    Require(SUCCEEDED(ValidateSettings(sdr)), "SDR nits at 40");
    sdr.sdrNits = 1000.f;
    Require(SUCCEEDED(ValidateSettings(sdr)), "SDR nits at 1000");
    sdr.sdrNits = 39.f;
    Require(FAILED(ValidateSettings(sdr)), "SDR nits below 40");
    sdr.sdrNits = 1001.f;
    Require(FAILED(ValidateSettings(sdr)), "SDR nits above 1000");

    auto quality{settings};
    quality.measuredQuality = 0;
    Require(SUCCEEDED(ValidateSettings(quality)), "measured quality off");
    quality.measuredQuality = 128;
    Require(SUCCEEDED(ValidateSettings(quality)), "measured quality at 128");
    quality.measuredQuality = 258;
    Require(SUCCEEDED(ValidateSettings(quality)), "measured quality at 258");
    quality.measuredQuality = 1;
    Require(FAILED(ValidateSettings(quality)), "measured quality between 1 and 127");
    quality.measuredQuality = 127;
    Require(FAILED(ValidateSettings(quality)), "measured quality at 127");
    quality.measuredQuality = 259;
    Require(FAILED(ValidateSettings(quality)), "measured quality above 258");
    quality.measuredQuality = -1;
    Require(FAILED(ValidateSettings(quality)), "measured quality below 0");

    auto temperature{settings};
    temperature.temperature = -1.143f;
    Require(SUCCEEDED(ValidateSettings(temperature)), "temperature at the low edge");
    temperature.temperature = 5.286f;
    Require(SUCCEEDED(ValidateSettings(temperature)), "temperature at the high edge");
    temperature.temperature = -1.144f;
    Require(FAILED(ValidateSettings(temperature)), "temperature below the low edge");
    temperature.temperature = 5.287f;
    Require(FAILED(ValidateSettings(temperature)), "temperature above the high edge");

    auto ahead{settings};
    ahead.presentAhead = 0;
    Require(SUCCEEDED(ValidateSettings(ahead)), "present ahead automatic");
    ahead.presentAhead = 4;
    Require(SUCCEEDED(ValidateSettings(ahead)), "present ahead at 4");
    ahead.presentAhead = -1;
    Require(FAILED(ValidateSettings(ahead)), "present ahead below 0");
    ahead.presentAhead = 5;
    Require(FAILED(ValidateSettings(ahead)), "present ahead above 4");

    auto position{settings};
    position.imagePosition = 0;
    Require(SUCCEEDED(ValidateSettings(position)), "image position center");
    position.imagePosition = 2;
    Require(SUCCEEDED(ValidateSettings(position)), "image position top");
    position.imagePosition = -1;
    Require(FAILED(ValidateSettings(position)), "image position below 0");
    position.imagePosition = 3;
    Require(FAILED(ValidateSettings(position)), "image position above 2");

    auto toggle{settings};
    toggle.windowsHdrToggle = 0;
    Require(SUCCEEDED(ValidateSettings(toggle)), "Windows HDR toggle off");
    toggle.windowsHdrToggle = 4;
    Require(SUCCEEDED(ValidateSettings(toggle)), "Windows HDR toggle at 4");
    toggle.windowsHdrToggle = -1;
    Require(FAILED(ValidateSettings(toggle)), "Windows HDR toggle below 0");
    toggle.windowsHdrToggle = 5;
    Require(FAILED(ValidateSettings(toggle)), "Windows HDR toggle above 4");

    std::puts("PASS settings bounds: black bars, extras, gamma, HDR tuning, queues, scene, tonal, scaler, LUT, "
              "deband, HDR nits, display depth, saturation, hue, contrast, SDR nits, measured quality, "
              "temperature, present ahead, image position, Windows HDR toggle");
    return 0;
}
