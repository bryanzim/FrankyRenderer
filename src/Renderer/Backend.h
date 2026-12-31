#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif

// Pure-power gammas x100 offered for the display and SDR gamma processing:
// 1.80 to 2.80 in steps of 0.05.

#include "DolbyVision/DolbyVisionStatus.h"
#include "Renderer/PixelLayout.h"
#include "Renderer/RendererExtras.h"
#include "Settings/BlackBarSettings.h"
#include "Settings/ColorMappingSettings.h"
#include "Settings/ScalingSettings.h"
#include "Settings/ShaderCatalog.h"
#include "Settings/TonalSettings.h"

#ifdef _WIN32
#include <Windows.h>
#include <d3d11.h>
#endif

#include <libplacebo/colorspace.h>
#include <libplacebo/shaders/deinterlacing.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

[[nodiscard]] inline bool ValidGammaCurve(const int value) noexcept
{
    return (value >= 180) && (value <= 280) && ((value % 5) == 0);
}

struct VideoFrame
{
    int width{0}, height{0}, stride{0};
    int aspectX{0}, aspectY{0};
    PixelFormat format{PixelFormat::NV12};
    pl_color_space color{};
    std::shared_ptr<const pl_dovi_metadata> dovi;
    DolbyVisionSource dvSource;
    bool dvLayered{false};
    // The picture carries HDR10+, also where Dolby Vision's values replaced it.
    bool hdr10Plus{false};
    pl_color_system matrix{PL_COLOR_SYSTEM_BT_709};
    pl_color_levels levels{PL_COLOR_LEVELS_LIMITED};
    pl_chroma_location chroma{PL_CHROMA_LEFT};
    bool bottomUp{false};
};

struct TemporalFrame
{
    std::uint64_t id{0U};
    std::int64_t start{0}, stop{0};
    pl_field first{PL_FIELD_NONE};
};

struct RenderSettings
{
    TonalSettings tonal;
    UserShaderSettings userShaders;
    BlackBarSettings blackBars;
    int imagePosition{0}; // 0=center, 1=bottom, 2=top
    RendererExtras extras;
    ColorMappingSettings colorMapping;
    float saturation{1.f}, contrast{1.f}, brightness{0.f}, gamma{1.f};
    float hue{0}, temperature{0};
    bool colorAdjustment{true};
    float sdrNits{203.f};
    float hdrNits{0}, antiringing{0}, upscalerBlur{0}, downscalerBlur{0};
    std::string toneMapping{"auto"};
    int debandIterations{1}, ditherMethod{0};
    float debandThreshold{3}, debandRadius{16}, debandGrain{4};
    bool ditherTemporal{false};
    bool deband{false}, hdrPassthrough{false}, autoHdr{false};
    bool clippingProtection{false}; // no longer used
    int deinterlacing{1};           // 0=off, 1=Bwdif, 2=Yadif
    std::string upscaler{"ewa_lanczos"}, downscaler{"mitchell"};
    std::string chromaUpscaler{"auto"};
    int outputFormat{0};
    int outputLevels{0}, displayDepth{0}; // levels: auto/full/limited; depth: 0=auto
    int hdrMode{2};
    int windowsHdrToggle{0}; // WindowsHdr::Toggle
    bool peakDetect{true}, allowDelayedPeak{false};
    bool shaderAutoOrder{true};
    float peakSmoothing{20}, sceneLow{1}, sceneHigh{3}, peakPercentile{100};
    float contrastRecovery{0}, contrastSmoothness{3.5f};
    int gamutMapping{0};
    float kneeAdaptation{.4f}, splineContrast{.5f}, kneeMinimum{.1f}, kneeMaximum{.8f};
    float blackCutoff{1}, perceptualStrength{.8f}, softclipKnee{.7f};
    bool showClipping{false};
    int presentAhead{0};
    int gpuQueue{8};          // pictures Smooth Motion holds ahead, kept in the history
    int displayGammaCurve{0}; // 0=auto (sRGB), 1=BT.1886, 180-280=pure power x100
    int displayContrast{0};   // BT.1886 display contrast, 0 = infinite
    int displayPrimaries{0};  // 0=auto (BT.709), 1=SMPTE C, 2=EBU/PAL, 3=BT.2020, 4=DCI-P3, 5=Display P3
    int sdrGammaCurve{0};     // 0=off, 180-280=pure power x100
    int hdrSdrGammaCurve{0};  // HDR tone mapped to SDR: 0=off, 1=like SDR, 180-280=pure power x100
    float motionThreshold{0};
    bool adaptiveSharpen{false};
    float sharpenStrength{.5f};
    bool smoothMotion{false};
    bool rtxSuperResolution{false}, rtxHdr{false};
    bool useDolbyVision{true}; // statistics: Dolby Vision left out by the setting
    bool useHdr10Plus{true};
    bool imageAnalysis{false};
    bool statisticsOverTopBar{false};   // Ctrl+J may start in the black bar above the picture
    bool statisticsOverBottomBar{true}; // Ctrl+J may reach over the black bar below the picture
    std::optional<ScalingSettings> scaling;
    bool linearDownscaling{true}; // off: the image downscaler works in gamma light
    float motionRadius{0};
    bool iccEnabled{false}, lutEnabled{false}, hdrLutEnabled{false};
    int iccIntent{0};
    std::wstring iccPath, lutPath, hdrLutPath;
};

struct MeasurementSnapshot
{
    bool feedback{false}, timing{false}, countersAvailable{false};
    std::uint32_t pending{0U};
    std::uint64_t drops{0U}, skipped{0U}; // drops: real ones; skipped: video faster than the display
    std::uint64_t submissions{0U}, confirmed{0U}, repeats{0U}, glitches{0U}, resets{0U};
    std::uint64_t renderCpuSamples{0U}, renderGpuSamples{0U}, presentCpuSamples{0U};
    double renderCpuAverage{0}, renderCpuMax{0}, renderGpuAverage{0}, renderGpuMax{0}, presentCpuAverage{0},
        presentCpuMax{0};
};

struct IDvLayerSample;

class PlaceboBackend
{
    struct State;
    std::unique_ptr<State> state;
    // CPU memory planes uploaded while the backend is locked (formats other
    // than NV12/P010, and the fallback when staging is not possible).
    [[nodiscard]] HRESULT UploadPlanes(const VideoFrame& frame, const std::uint8_t* data, const std::size_t bytes);

  public:
    explicit PlaceboBackend();
    ~PlaceboBackend();
    HRESULT SetWindow(const HWND window);
    [[nodiscard]] HRESULT SetHostShader(const char* const source, const int size);
    void BypassHostShader(const bool bypass);
    [[nodiscard]] HRESULT SetDevice(ID3D11Device* const device, const HANDLE decoderMutex = nullptr);
    HRESULT SetSettings(const RenderSettings& settings);
    using OverlayPainter = std::function<HRESULT(
        ID3D11Device* device, ID3D11DeviceContext* context, const int width, const int height, const RECT& target)>;
    void SetOverlayPainter(OverlayPainter painter, const bool inverseAlpha = false);
    HRESULT Upload(const VideoFrame& frame, const std::uint8_t* data, const std::size_t bytes);
    [[nodiscard]] HRESULT Import(const VideoFrame& frame, ID3D11Texture2D* const texture, const UINT slice);
    [[nodiscard]] HRESULT ImportDolbyVision(const VideoFrame& frame, IDvLayerSample* const sample);
    [[nodiscard]] HRESULT
    CaptureUpload(const VideoFrame& frame, const std::uint8_t* bytes, const std::size_t length, std::uint64_t& id);
    [[nodiscard]] HRESULT
    CaptureImport(const VideoFrame& frame, ID3D11Texture2D* const texture, const UINT slice, std::uint64_t& id);
    [[nodiscard]] HRESULT CaptureDolbyVision(const VideoFrame& frame, IDvLayerSample* const sample, std::uint64_t& id);
    [[nodiscard]] HRESULT SelectField(const std::uint64_t current,
                                      const std::uint64_t previous,
                                      const std::uint64_t next,
                                      const pl_field field,
                                      const pl_field first);
    [[nodiscard]] HRESULT SelectMix(const std::uint64_t current,
                                    const std::uint64_t previous,
                                    const std::uint64_t next,
                                    const pl_field field,
                                    const pl_field first,
                                    const pl_field following,
                                    const float position,
                                    const float duration,
                                    const std::uint64_t afterNext = 0U);
    [[nodiscard]] HRESULT SelectTemporalMix(const std::vector<TemporalFrame>& frames,
                                            const std::uint64_t current,
                                            const std::uint64_t previous,
                                            const std::uint64_t next,
                                            const pl_field field,
                                            const pl_field first,
                                            const std::int64_t timestamp,
                                            const float duration);
    // holdSwap: render and start the GPU, but hand the picture to DXGI only
    // at Swap (without Smooth Motion a frame renders ahead of its refresh).
    HRESULT Present(const bool holdSwap = false);
    HRESULT Swap();
    void HoldForResize(const bool hold);
    // The last picture was drawn plainly while its shaders compile in the
    // background; a paused picture is drawn again once they are ready.
    [[nodiscard]] bool DrawnPlainly() const;
    [[nodiscard]] HRESULT TryPresent(const bool blackWhenEmpty = false);
#ifdef PLACEBO_TEST_PRESENT_PIXELS
    void SetPresentProbeForTest(std::function<void(ID3D11Texture2D*)>);
    void SetPresentColorProbeForTest(std::function<void(const pl_color_space&)>);
#endif
    bool PaintLoadingBackground(const HDC dc);
    void SetGeometry(const RECT& source, const RECT& target);
    // The video window size the player set (IVideoWindow::SetWindowPosition).
    void SetHostWindowSize(const int width, const int height);
    void SetProcAmp(const float brightness, const float contrast, const float hue, const float saturation);
    [[nodiscard]] HRESULT SetRotation(const int degrees);
    [[nodiscard]] int Rotation() const;
    void SetFlip(const bool mirror);
    [[nodiscard]] bool Flip() const;
    [[nodiscard]] HRESULT RenderOffscreen(const int width,
                                          const int height,
                                          std::vector<std::uint8_t>& rgba,
                                          bool hdrTarget = false,
                                          const int textureDepth = 8,
                                          const bool windowGeometry = false);
    void Flush(const bool preserveBlackBars = true);
    [[nodiscard]] ID3D11Device* Device() const;
    // Creates the render device when no frame has done so yet.
    [[nodiscard]] ID3D11Device* EnsureDevice();
    [[nodiscard]] std::string LastError() const;
    [[nodiscard]] int OutputTextureFormat() const; // positive=integer depth, negative=float depth
    [[nodiscard]] int SharpenState() const;
    [[nodiscard]] int CacheLoadedObjects() const;
    [[nodiscard]] int CacheObjects() const;
    void ShowStatistics(const bool enabled);
    // The decoder marks the video as interlaced, whether or not it is deinterlaced.
    void SetSourceInterlaced(const bool interlaced);
    // Ctrl+J: pictures waiting in the CPU Queue and, with Smooth Motion, the
    // GPU Queue (gpuSize 0 = not in use).
    void SetQueueFill(const int cpu, const int cpuSize, const int gpu, const int gpuSize);
    // Field order measured from the picture while deinterlacing: 0 unknown,
    // 1 top field first, 2 bottom field first (FieldOrderAnalysis.h).
    [[nodiscard]] int DetectedFieldOrder() const;
    // Measures two captured frames now (while the order is unknown), before
    // they are shown.
    void MeasureFieldOrder(const std::uint64_t current, const std::uint64_t next);
    // The statistics show a field order taken from the picture against the flags.
    void SetFieldOrderCorrected(const int order);
    [[nodiscard]] int FieldOrderCorrected() const;
    // Short text in the picture for about two seconds, e.g. after a shortcut.
    void ShowMessage(const std::wstring& text);
    [[nodiscard]] bool StatisticsVisible() const;
    // Latest Ctrl+J text with its on-screen markup; empty while Ctrl+J is off.
    [[nodiscard]] std::wstring StatisticsSnapshot() const;
    // Keeps the Ctrl+J text current for a few seconds while hidden, for the
    // control channel's status.
    void RequestStatistics();

    // What the window thread needs for the Windows HDR switch. The listener
    // runs on the render thread when it changes.
    struct DisplayHdrInput
    {
        bool known{false}, hdrSource{false}, rtxHdr{false};
    };

    [[nodiscard]] DisplayHdrInput DisplayHdr() const;
    void SetDisplayHdrListener(std::function<void()> listener);
    // Windows HDR state found by the switch, as DXGI can report the old state
    // after a switch; -1 asks DXGI. rebuildOutput recreates the swapchain.
    void SetDisplayHdrState(const int enabled, const bool rebuildOutput);
    [[nodiscard]] std::uint64_t RtxFrames() const;
    // The reference clock against real time (QPC), for the statistics; the
    // deviation in parts per billion, INT64_MIN while still measuring.
    void ObserveClock(const std::int64_t qpc, const std::int64_t clock);
    void ResetClockMeasurement();
    [[nodiscard]] std::int64_t ClockDeviationPpb() const;
    void SetSourceCodec(const std::string& codec);
    // Ctrl+J audio rows (empty: no audio renderer) and bitrates in bit/s (0: unknown).
    void SetStreamInfo(const std::wstring& audioInput,
                       const std::wstring& audioOutput,
                       const double videoBitrate,
                       const double fileBitrate);
    // Statistics line for content profiles, e.g. "Anime" or "none (no file path)".
    void SetContentProfile(const std::wstring& label);
    // fps: the file's frame rate; rate: the player's playback rate.
    void SetStatisticsInput(const double fps, const double rate, const bool directGpu, const int dropped = -1);
    // refreshLead: Smooth Motion scheduled this present on its own display
    // refresh, this many refreshes ahead, so it cannot drift ahead of scanout.
    // refreshQpc: the refresh a tick presented refreshLead ahead belongs on.
    void SetPresentationTiming(const std::int64_t dueQpc,
                               const bool running,
                               const std::int64_t mediaTime = -1,
                               const int refreshLead = 0,
                               const std::int64_t refreshQpc = 0);
    void ResetPresentationMeasurement(const bool counters = false);
    void RestartPresentationAfterPause(const double displayPeriod);
    // Ctrl+J from zero: lost pictures, DXGI counters, averages and peaks.
    void ResetStatistics();
    // Last observed vsync (QPC, absolute refresh count) and refresh period in
    // QPC units; false while DXGI feedback is missing, stale or irregular.
    [[nodiscard]] bool VsyncGrid(std::int64_t& qpc, std::uint32_t& refresh, double& period) const;
    // Highest number of refreshes Smooth Motion may present ahead without the
    // frame latency limit blocking Present.
    [[nodiscard]] int PresentAheadCeiling() const;
    void RestartDropMeasurement(const int rawBeforeReset);
    // A frame left out because the video is faster than the display.
    void CountSkippedFrame();
    [[nodiscard]] MeasurementSnapshot Measurements() const;
    [[nodiscard]] BlackBarStatus BlackBars() const;
    // Width to height of the movie picture without its black bars, as shown;
    // 0 while it is not measured. RequestStatistics starts the measurement.
    [[nodiscard]] double PictureRatio() const;
    [[nodiscard]] int OutputLevels() const;
    [[nodiscard]] int OutputDitherDepth() const;
};
