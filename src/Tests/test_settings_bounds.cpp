// Out-of-range black bars, extras, gamma curves and HDR tuning are rejected.

#include "Renderer/Backend.h"
#include "Settings/HdrTuning.h"
#include "Settings/ScalingSettings.h"
#include "Settings/Settings.h"
#include "Settings/TonalSettings.h"

#include <cmath>
#include <cstddef>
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
    bars = settings;
    bars.blackBars.enabled = 2;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar enabled above TRUE");
    bars = settings;
    bars.blackBars.crop = 2;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar crop above TRUE");
    bars = settings;
    bars.blackBars.zoom = -1;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar zoom below 0");
    bars = settings;
    bars.blackBars.threshold = -0.1f;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar threshold below 0");
    bars = settings;
    bars.blackBars.keepSubtitles = 2;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar keep subtitles above TRUE");
    bars = settings;
    bars.blackBars.dynamic = 2;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar dynamic above TRUE");
    bars = settings;
    bars.blackBars.stableZoom = 2;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar stable zoom above TRUE");
    bars = settings;
    bars.blackBars.delay = -0.1f;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar delay below 0");
    bars = settings;
    bars.blackBars.delay = 11.f;
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "black-bar delay above 10");
    bars = settings;
    bars.blackBars.delay = std::numeric_limits<float>::quiet_NaN();
    Require(!ValidBlackBars(bars.blackBars) && FAILED(ValidateSettings(bars)), "NaN black-bar delay");

    auto extras{settings};
    extras.extras.values[0] = std::numeric_limits<float>::quiet_NaN();
    Require(!ValidExtras(extras.extras) && FAILED(ValidateSettings(extras)), "NaN extra");
    extras = settings;
    extras.extras.values[0] = 1.1f;
    Require(!ValidExtras(extras.extras) && FAILED(ValidateSettings(extras)), "extra background above 1");
    extras = settings;
    extras.extras.values[0] = -2.f;
    Require(!ValidExtras(extras.extras) && FAILED(ValidateSettings(extras)),
            "extra background below the default sentinel");

    auto gamma{settings};
    gamma.displayGammaCurve = 182;
    Require(FAILED(ValidateSettings(gamma)), "gamma curve off the 0.05 step");
    gamma.displayGammaCurve = -1;
    Require(FAILED(ValidateSettings(gamma)), "display gamma curve below 0");

    auto tuning{settings};
    tuning.kneeMinimum = .5f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "knee minimum at 0.5");
    tuning = settings;
    tuning.splineContrast = 1.6f;
    Require(!ValidHdrTuning(tuning), "spline contrast above 1.5");
    tuning = settings;
    tuning.kneeAdaptation = 1.1f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "knee adaptation above 1");
    tuning = settings;
    tuning.perceptualStrength = 1.1f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "perceptual strength above 1");
    tuning = settings;
    tuning.blackCutoff = 101.f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "black cutoff above 100");
    tuning = settings;
    tuning.softclipKnee = 1.1f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "softclip knee above 1");
    tuning = settings;
    tuning.kneeAdaptation = -0.1f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "knee adaptation below 0");
    tuning = settings;
    tuning.perceptualStrength = -0.1f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "perceptual strength below 0");
    tuning = settings;
    tuning.blackCutoff = -0.1f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "black cutoff below 0");
    tuning = settings;
    tuning.softclipKnee = -0.1f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "softclip knee below 0");
    tuning = settings;
    tuning.kneeMaximum = .5f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "knee maximum at 0.5");
    tuning = settings;
    tuning.kneeMaximum = 1.f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "knee maximum at 1");
    tuning = settings;
    tuning.kneeMinimum = 0.f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "knee minimum at 0");
    tuning = settings;
    tuning.splineContrast = -0.1f;
    Require(!ValidHdrTuning(tuning) && FAILED(ValidateSettings(tuning)), "spline contrast below 0");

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
    tonal = settings;
    tonal.tonal.contrast[0] = 1.1f;
    Require(!ValidTonal(tonal.tonal) && FAILED(ValidateSettings(tonal)), "tonal contrast above 1");
    tonal = settings;
    tonal.tonal.saturation[0] = -1.1f;
    Require(!ValidTonal(tonal.tonal) && FAILED(ValidateSettings(tonal)), "tonal saturation below -1");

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
    deband = settings;
    deband.debandRadius = 1001.f;
    Require(FAILED(ValidateSettings(deband)), "deband radius above 1000");
    deband = settings;
    deband.debandGrain = 1001.f;
    Require(FAILED(ValidateSettings(deband)), "deband grain above 1000");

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

    auto brightness{settings};
    brightness.brightness = -1.f;
    Require(SUCCEEDED(ValidateSettings(brightness)), "brightness at -1");
    brightness.brightness = 1.f;
    Require(SUCCEEDED(ValidateSettings(brightness)), "brightness at 1");
    brightness.brightness = 1.1f;
    Require(FAILED(ValidateSettings(brightness)), "brightness above 1");
    brightness.brightness = -1.1f;
    Require(FAILED(ValidateSettings(brightness)), "brightness below -1");

    auto gammaValue{settings};
    gammaValue.gamma = 0.f;
    Require(SUCCEEDED(ValidateSettings(gammaValue)), "gamma at 0");
    gammaValue.gamma = 100.f;
    Require(SUCCEEDED(ValidateSettings(gammaValue)), "gamma at 100");
    gammaValue.gamma = 101.f;
    Require(FAILED(ValidateSettings(gammaValue)), "gamma above 100");

    auto ringing{settings};
    ringing.antiringing = 1.f;
    Require(SUCCEEDED(ValidateSettings(ringing)), "antiringing at 1");
    ringing.antiringing = 1.1f;
    Require(FAILED(ValidateSettings(ringing)), "antiringing above 1");

    auto deinterlace{settings};
    deinterlace.deinterlacing = 0;
    Require(SUCCEEDED(ValidateSettings(deinterlace)), "deinterlacing off");
    deinterlace.deinterlacing = 2;
    Require(SUCCEEDED(ValidateSettings(deinterlace)), "deinterlacing at 2");
    deinterlace.deinterlacing = 3;
    Require(FAILED(ValidateSettings(deinterlace)), "deinterlacing above 2");

    auto field{settings};
    field.fieldOverride = 2;
    Require(SUCCEEDED(ValidateSettings(field)), "field override BFF");
    field.fieldOverride = 3;
    Require(FAILED(ValidateSettings(field)), "field override above 2");

    auto tone{settings};
    tone.toneMapping = 99;
    Require(FAILED(ValidateSettings(tone)), "unknown tone mapping");
    auto dither{settings};
    dither.ditherMethod = 99;
    Require(FAILED(ValidateSettings(dither)), "unknown dither method");
    auto output{settings};
    output.outputFormat = 99;
    Require(FAILED(ValidateSettings(output)), "unknown output format");
    auto gamut{settings};
    gamut.gamutMapping = 99;
    Require(FAILED(ValidateSettings(gamut)), "unknown gamut mapping");
    auto chroma{settings};
    chroma.chromaScaler = 99;
    Require(FAILED(ValidateSettings(chroma)), "unknown chroma scaler");
    auto levels{settings};
    levels.outputLevels = 3;
    Require(FAILED(ValidateSettings(levels)), "output levels above 2");

    auto primaries{settings};
    primaries.displayPrimaries = 5;
    Require(SUCCEEDED(ValidateSettings(primaries)), "display primaries Display P3");
    primaries.displayPrimaries = 6;
    Require(FAILED(ValidateSettings(primaries)), "display primaries above 5");
    auto displayContrast{settings};
    displayContrast.displayContrast = 1000000;
    Require(SUCCEEDED(ValidateSettings(displayContrast)), "display contrast at 1000000");
    displayContrast.displayContrast = 1000001;
    Require(FAILED(ValidateSettings(displayContrast)), "display contrast above 1000000");

    auto peak{settings};
    peak.peakSmoothing = 1000.f;
    Require(SUCCEEDED(ValidateSettings(peak)), "peak smoothing at 1000");
    peak.peakSmoothing = 1001.f;
    Require(FAILED(ValidateSettings(peak)), "peak smoothing above 1000");
    auto sharpen{settings};
    sharpen.sharpenStrength = 2.f;
    Require(SUCCEEDED(ValidateSettings(sharpen)), "sharpen strength at 2");
    sharpen.sharpenStrength = 2.1f;
    Require(FAILED(ValidateSettings(sharpen)), "sharpen strength above 2");
    auto motion{settings};
    motion.motionThreshold = .5f;
    Require(SUCCEEDED(ValidateSettings(motion)), "motion threshold at 0.5");
    motion.motionThreshold = .6f;
    Require(FAILED(ValidateSettings(motion)), "motion threshold above 0.5");

    auto sdrGamma{settings};
    sdrGamma.sdrGammaCurve = 180;
    Require(SUCCEEDED(ValidateSettings(sdrGamma)), "SDR gamma curve 1.80");
    sdrGamma.sdrGammaCurve = 182;
    Require(FAILED(ValidateSettings(sdrGamma)), "SDR gamma curve off the 0.05 step");
    sdrGamma.sdrGammaCurve = -1;
    Require(FAILED(ValidateSettings(sdrGamma)), "SDR gamma curve below 0");
    auto hdrGamma{settings};
    hdrGamma.hdrSdrGammaCurve = 1;
    Require(SUCCEEDED(ValidateSettings(hdrGamma)), "HDR-to-SDR gamma like SDR");
    hdrGamma.hdrSdrGammaCurve = 182;
    Require(FAILED(ValidateSettings(hdrGamma)), "HDR-to-SDR gamma off the 0.05 step");
    hdrGamma.hdrSdrGammaCurve = -1;
    Require(FAILED(ValidateSettings(hdrGamma)), "HDR-to-SDR gamma below 0");

    auto colour{settings};
    colour.iccEnabled = TRUE;
    Require(FAILED(ValidateSettings(colour)), "ICC enabled with an empty path");
    colour.hdrLutEnabled = TRUE;
    Require(FAILED(ValidateSettings(colour)), "HDR LUT enabled with an empty path");
    colour.lutFromFolder = 2;
    Require(FAILED(ValidateSettings(colour)), "LUT from folder above 1");
    colour.iccIntent = 2;
    Require(FAILED(ValidateSettings(colour)), "ICC intent above 1");

    auto dolby{settings};
    dolby.useDolbyVision = 2;
    Require(FAILED(ValidateSettings(dolby)), "Dolby Vision flag above TRUE");
    dolby = settings;
    dolby.useHdr10Plus = 2;
    Require(FAILED(ValidateSettings(dolby)), "HDR10+ flag above TRUE");

    auto delay{settings};
    delay.displayModeDelay = 10.f;
    Require(SUCCEEDED(ValidateSettings(delay)), "display mode delay at 10");
    delay.displayModeDelay = 11.f;
    Require(FAILED(ValidateSettings(delay)), "display mode delay above 10");

    auto blur{settings};
    blur.upscalerBlur = .5f;
    Require(SUCCEEDED(ValidateSettings(blur)), "upscaler blur at 0.5");
    blur.upscalerBlur = .4f;
    Require(FAILED(ValidateSettings(blur)), "upscaler blur below 0.5");
    blur = settings;
    blur.downscalerBlur = 2.f;
    Require(SUCCEEDED(ValidateSettings(blur)), "downscaler blur at 2");
    blur.downscalerBlur = 2.1f;
    Require(FAILED(ValidateSettings(blur)), "downscaler blur above 2");
    blur = settings;
    blur.upscalerBlur = 2.1f;
    Require(FAILED(ValidateSettings(blur)), "upscaler blur above 2");
    blur = settings;
    blur.downscalerBlur = .4f;
    Require(FAILED(ValidateSettings(blur)), "downscaler blur below 0.5");

    auto percentile{settings};
    percentile.peakPercentile = 100.f;
    Require(SUCCEEDED(ValidateSettings(percentile)), "peak percentile at 100");
    percentile.peakPercentile = 101.f;
    Require(FAILED(ValidateSettings(percentile)), "peak percentile above 100");
    auto recovery{settings};
    recovery.contrastRecovery = 2.f;
    Require(SUCCEEDED(ValidateSettings(recovery)), "contrast recovery at 2");
    recovery.contrastRecovery = 2.1f;
    Require(FAILED(ValidateSettings(recovery)), "contrast recovery above 2");
    auto smoothness{settings};
    smoothness.contrastSmoothness = 1.f;
    Require(SUCCEEDED(ValidateSettings(smoothness)), "contrast smoothness at 1");
    smoothness.contrastSmoothness = 0.9f;
    Require(FAILED(ValidateSettings(smoothness)), "contrast smoothness below 1");
    auto sceneHigh{settings};
    sceneHigh.sceneLow = 101.f;
    Require(FAILED(ValidateSettings(sceneHigh)), "scene low above 100");

    auto flags{settings};
    flags.imageAnalysis = 2;
    Require(FAILED(ValidateSettings(flags)), "image analysis flag above TRUE");
    flags = settings;
    flags.rtxSuperResolution = 2;
    Require(FAILED(ValidateSettings(flags)), "RTX super resolution flag above TRUE");
    flags = settings;
    flags.rtxHdr = 2;
    Require(FAILED(ValidateSettings(flags)), "RTX HDR flag above TRUE");
    flags = settings;
    flags.linearDownscaling = 2;
    Require(FAILED(ValidateSettings(flags)), "linear downscaling flag above TRUE");
    flags = settings;
    flags.displayModeSwitch = 2;
    Require(FAILED(ValidateSettings(flags)), "display mode switch flag above TRUE");
    flags = settings;
    flags.hdrLutEnabled = 2;
    Require(FAILED(ValidateSettings(flags)), "HDR LUT flag above TRUE");
    flags = settings;
    flags.statisticsOverTopBar = 2;
    Require(FAILED(ValidateSettings(flags)), "statistics over top bar flag above TRUE");
    flags = settings;
    flags.statisticsOverBottomBar = 2;
    Require(FAILED(ValidateSettings(flags)), "statistics over bottom bar flag above TRUE");

    auto scaler{settings};
    scaler.upscaler[0] = 0;
    Require(FAILED(ValidateSettings(scaler)), "empty upscaler");
    scaler = settings;
    scaler.downscaler[0] = 0;
    Require(FAILED(ValidateSettings(scaler)), "empty downscaler");
    auto modes{settings};
    ::wcscpy_s(modes.displayModes.data(), modes.displayModes.size(), L"not a mode");
    Require(FAILED(ValidateSettings(modes)), "invalid display mode");

    percentile.peakPercentile = -0.1f;
    Require(FAILED(ValidateSettings(percentile)), "peak percentile below 0");
    recovery.contrastRecovery = -0.1f;
    Require(FAILED(ValidateSettings(recovery)), "contrast recovery below 0");
    smoothness.contrastSmoothness = 32.f;
    Require(SUCCEEDED(ValidateSettings(smoothness)), "contrast smoothness at 32");
    smoothness.contrastSmoothness = 32.1f;
    Require(FAILED(ValidateSettings(smoothness)), "contrast smoothness above 32");
    auto sceneLow{settings};
    sceneLow.sceneLow = -0.1f;
    Require(FAILED(ValidateSettings(sceneLow)), "scene low below 0");
    auto sceneHighEdge{settings};
    sceneHighEdge.sceneHigh = 101.f;
    Require(FAILED(ValidateSettings(sceneHighEdge)), "scene high above 100");
    sceneHighEdge = settings;
    sceneHighEdge.sceneHigh = -0.1f;
    Require(FAILED(ValidateSettings(sceneHighEdge)), "scene high below 0");
    auto contrastLow{settings};
    contrastLow.displayContrast = -1;
    Require(FAILED(ValidateSettings(contrastLow)), "display contrast below 0");
    deinterlace.deinterlacing = -1;
    Require(FAILED(ValidateSettings(deinterlace)), "deinterlacing below 0");
    field.fieldOverride = -1;
    Require(FAILED(ValidateSettings(field)), "field override below 0");
    gammaValue.gamma = -0.1f;
    Require(FAILED(ValidateSettings(gammaValue)), "gamma below 0");
    ringing.antiringing = -0.1f;
    Require(FAILED(ValidateSettings(ringing)), "antiringing below 0");
    peak.peakSmoothing = -0.1f;
    Require(FAILED(ValidateSettings(peak)), "peak smoothing below 0");
    sharpen.sharpenStrength = -0.1f;
    Require(FAILED(ValidateSettings(sharpen)), "sharpen strength below 0");
    motion.motionThreshold = -0.1f;
    Require(FAILED(ValidateSettings(motion)), "motion threshold below 0");
    auto intent{settings};
    intent.iccIntent = -1;
    Require(FAILED(ValidateSettings(intent)), "ICC intent below 0");
    hue.hue = std::numeric_limits<float>::quiet_NaN();
    Require(FAILED(ValidateSettings(hue)), "NaN hue");
    auto profile{settings};
    ::wcscpy_s(profile.displayProfile.data(), profile.displayProfile.size(), L"..\\other");
    Require(FAILED(ValidateSettings(profile)), "invalid display profile");
    auto shaders{settings};
    shaders.userShaders.shaders[0].enabled = 2U;
    Require(FAILED(ValidateSettings(shaders)), "user shader enabled above 1");
    scaler = settings;
    scaler.upscaler[0] = 0x80;
    Require(FAILED(ValidateSettings(scaler)), "non-ASCII upscaler");
    scaler = settings;
    for (std::size_t i{0U}; i < scaler.upscaler.size(); ++i)
    {
        scaler.upscaler[i] = L'a';
    }
    Require(FAILED(ValidateSettings(scaler)), "upscaler of 64 characters");
    scaler = settings;
    scaler.downscaler[0] = 0x80;
    Require(FAILED(ValidateSettings(scaler)), "non-ASCII downscaler");
    scaler = settings;
    for (std::size_t i{0U}; i < scaler.downscaler.size(); ++i)
    {
        scaler.downscaler[i] = L'a';
    }
    Require(FAILED(ValidateSettings(scaler)), "downscaler of 64 characters");

    auto choices{settings};
    choices.chromaScaler = -1;
    Require(FAILED(ValidateSettings(choices)), "chroma scaler below 0");
    choices = settings;
    choices.outputLevels = -1;
    Require(FAILED(ValidateSettings(choices)), "output levels below 0");
    choices = settings;
    choices.toneMapping = -1;
    Require(FAILED(ValidateSettings(choices)), "tone mapping below 0");
    choices = settings;
    choices.ditherMethod = -1;
    Require(FAILED(ValidateSettings(choices)), "dither method below 0");
    choices = settings;
    choices.deband = -1;
    Require(FAILED(ValidateSettings(choices)), "deband below 0");
    choices = settings;
    choices.lutFromFolder = -1;
    Require(FAILED(ValidateSettings(choices)), "LUT from folder below 0");
    choices = settings;
    choices.displayPrimaries = -1;
    Require(FAILED(ValidateSettings(choices)), "display primaries below 0");
    choices = settings;
    choices.gamutMapping = -1;
    Require(FAILED(ValidateSettings(choices)), "gamut mapping below 0");
    choices = settings;
    choices.outputFormat = -1;
    Require(FAILED(ValidateSettings(choices)), "output format below 0");

    delay.displayModeDelay = -0.1f;
    Require(FAILED(ValidateSettings(delay)), "display mode delay below 0");
    delay.displayModeDelay = std::numeric_limits<float>::quiet_NaN();
    Require(FAILED(ValidateSettings(delay)), "NaN display mode delay");
    shaders.userShaders.order[0] = shaders.userShaders.order[1];
    Require(FAILED(ValidateSettings(shaders)), "duplicate shader order");
    profile.displayProfile[64U] = L'x';
    Require(FAILED(ValidateSettings(profile)), "display profile of 64 characters");
    shaders = settings;
    shaders.userShaders.shaders[0].overrides = 0xFFFFFFFFU;
    Require(FAILED(ValidateSettings(shaders)), "shader overrides outside the parameter mask");
    shaders = settings;
    shaders.userShaders.shaders[0].values[0] = std::numeric_limits<float>::quiet_NaN();
    Require(FAILED(ValidateSettings(shaders)), "NaN shader value");
    shaders = settings;
    shaders.userShaders.order[0] = -1;
    Require(FAILED(ValidateSettings(shaders)), "shader order below 0");
    shaders = settings;
    shaders.userShaders.order[0] = ShaderCount;
    Require(FAILED(ValidateSettings(shaders)), "shader order at ShaderCount");
    shaders = settings;
    shaders.userShaders.shaders[0].overrides = 1U;
    shaders.userShaders.shaders[0].values[0] = 1.1f;
    Require(FAILED(ValidateSettings(shaders)), "CAS STR above 1");
    auto paths{settings};
    for (std::size_t i{0U}; i < paths.iccPath.size(); ++i)
    {
        paths.iccPath[i] = L'a';
    }
    Require(FAILED(ValidateSettings(paths)), "ICC path of 1024 characters");
    paths = settings;
    for (std::size_t i{0U}; i < paths.lutPath.size(); ++i)
    {
        paths.lutPath[i] = L'a';
    }
    Require(FAILED(ValidateSettings(paths)), "LUT path of 1024 characters");
    paths = settings;
    for (std::size_t i{0U}; i < paths.hdrLutPath.size(); ++i)
    {
        paths.hdrLutPath[i] = L'a';
    }
    Require(FAILED(ValidateSettings(paths)), "HDR LUT path of 1024 characters");
    auto modeText{settings};
    for (std::size_t i{0U}; i < modeText.displayModes.size(); ++i)
    {
        modeText.displayModes[i] = L'a';
    }
    Require(FAILED(ValidateSettings(modeText)), "display modes of 256 characters");

    std::puts("PASS settings bounds: black bars, extras, gamma, HDR tuning, queues, scene, tonal, scaler, LUT, "
              "deband, HDR nits, display depth, saturation, hue, contrast, SDR nits, measured quality, "
              "temperature, present ahead, image position, Windows HDR toggle, brightness, gamma, "
              "antiringing, deinterlacing, field override, tone mapping, dither, output, gamut, chroma, "
              "levels, primaries, display contrast, peak smoothing, sharpen, motion, SDR gamma, "
              "HDR-to-SDR gamma, ICC, HDR LUT, Dolby Vision, HDR10+, display mode delay, scaler blur, "
              "peak percentile, contrast recovery, contrast smoothness, scene low, analysis and RTX flags, "
              "empty scaler names, invalid display mode, leftover opposite edges, display profile, "
              "user shaders, scaler name length, leftover choice values, leftover HDR tuning, "
              "black-bar flags, shader values, path lengths, leftover black-bar delay, "
              "tonal contrast, extra values, deband highs, scaler blur opposites, scene high");
    return 0;
}
