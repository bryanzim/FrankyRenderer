#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DolbyVision/Processor.h"
#include "Renderer/Diagnostics.h"
#include "Renderer/DisplayModes.h"
#include "Renderer/DvdMenu.h"
#include "Renderer/FieldSample.h"
#include "Renderer/InboundQueue.h"
#include "Renderer/MediaFormat.h"
#include "Renderer/MotionTiming.h"
#include "Renderer/WindowsHdrSwitch.h"
#include "Renderer/XySubConsumer.h"
#include "Settings/ContentProfiles.h"
#include "Settings/CustomShaders.h"
#include "Settings/FolderLut.h"
#include "Settings/Settings.h"

#ifdef _WIN32
#include <Windows.h>
#include <d3d11.h>
#include <d3d9.h>
#include <evr9.h>
#include <wrl/client.h>
#endif

#include "DirectShow/external/BaseClasses/streams.h"
#include "DirectShow/Include/FilterInterfaces.h"
#include "DirectShow/Include/FilterInterfacesImpl.h"
#include "DirectShow/Include/ID3DVideoMemoryConfiguration.h"
#include "DirectShow/Include/ISubRender11.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <thread>

class Renderer;
struct ModePause;

class DecoderPin final : public CRendererInputPin,
                         public ID3D11DecoderConfiguration,
                         public ID3D11DecoderTextureConfiguration,
                         public IKsPropertySet
{
    Renderer* owner;
    std::atomic<unsigned> queried{0U};
    std::atomic<bool> nativeDecoder{false};
    // Our allocator, and the top-down RGB type the upstream filter accepted.
    class SideDataAllocator* ownAllocator{nullptr};
    CMediaType layoutType;
    bool wantLayout{false};
    // The type of a reconnect during playback, for the next picture.
    std::mutex reconnectLock;
    CMediaType reconnected;
    bool hasReconnected{false};

  public:
    DecoderPin(Renderer* const renderer, HRESULT* const hr);
    // Bottom-up RGB: ask the upstream filter to write top-down instead, as MPC
    // Video Renderer does. Filters such as DirectVobSub otherwise disagree
    // with the renderer about the row order and the picture turns upside down.
    void RequestLayout(IPin* const upstream);
    // Gives our allocator's buffers the requested type (caller holds m_pLock).
    void HandOverLayout();
    // Filters such as VapourSynth Filter reconnect while connected, for example
    // after loading a new script, and give up playback if that is refused.
    STDMETHODIMP ReceiveConnection(IPin* const connector, const AM_MEDIA_TYPE* type) override;
    [[nodiscard]] bool TakeReconnected(CMediaType& type);
    // A picture brought its type: stop handing the top-down request out.
    void TypeArrived();
    STDMETHODIMP NotifyAllocator(IMemAllocator* allocator, const BOOL readOnly) override;

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        return GetOwner()->QueryInterface(riid, ppv);
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return GetOwner()->AddRef();
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        return GetOwner()->Release();
    }

    STDMETHODIMP NonDelegatingQueryInterface(REFIID id, void** out) override;
    STDMETHODIMP GetAllocator(IMemAllocator** out) override;
    STDMETHODIMP GetAllocatorRequirements(ALLOCATOR_PROPERTIES* properties) override;
    [[nodiscard]] HRESULT BreakConnect() override;
    STDMETHODIMP
    ActivateD3D11Decoding(ID3D11Device* const device,
                          ID3D11DeviceContext* const context,
                          const HANDLE mutex,
                          const UINT adapterIndex) override;
    UINT STDMETHODCALLTYPE GetD3D11AdapterIndex() override;
    // IKsPropertySet: the renderer's properties (copy protection, frame step).
    STDMETHODIMP Set(REFGUID set,
                     const DWORD id,
                     const LPVOID instance,
                     const DWORD instanceBytes,
                     const LPVOID data,
                     const DWORD bytes) override;
    STDMETHODIMP Get(REFGUID set,
                     const DWORD id,
                     const LPVOID instance,
                     const DWORD instanceBytes,
                     const LPVOID data,
                     const DWORD bytes,
                     DWORD* const returned) override;
    STDMETHODIMP QuerySupported(REFGUID set, const DWORD id, DWORD* const support) override;

    UINT STDMETHODCALLTYPE GetD3D11TextureBindFlags() override;

    UINT STDMETHODCALLTYPE GetD3D11TextureMiscFlags() override
    {
        return 0;
    }

    STDMETHODIMP BeginFlush() override;
    STDMETHODIMP NewSegment(const REFERENCE_TIME start, const REFERENCE_TIME stop, const double rate) override;
    STDMETHODIMP EndOfStream() override;
    // The decoder's pictures go to the CPU Queue; the presentation thread
    // delivers them (Renderer::PresentInbound).
    STDMETHODIMP Receive(IMediaSample* const sample) override;
    // Run on the presentation thread, in stream order.
    [[nodiscard]] HRESULT DeliverSample(IMediaSample* const sample);
    [[nodiscard]] HRESULT DeliverSegment(const REFERENCE_TIME start, const REFERENCE_TIME stop, const double rate);
    [[nodiscard]] HRESULT DeliverEndOfStream();
    void DeliverReconnect(const CMediaType& type);
};

class VideoWindow final : public CBaseControlWindow
{
    Renderer* owner;
    [[nodiscard]] HRESULT SetHiddenStyle(const long style, const int index);
    HANDLE thread{nullptr}, ready{nullptr};
    DWORD threadId{0U};
    HRESULT prepared{E_UNEXPECTED};
    static DWORD WINAPI WindowThread(void* const context);
    [[nodiscard]] HRESULT PrepareOnThread();

  public:
    VideoWindow(Renderer* const renderer, CCritSec* const lock, IUnknown* const outer, HRESULT* const hr);
    ~VideoWindow();
    [[nodiscard]] HRESULT PrepareWindow() override;
    HRESULT DoneWithWindow() override;
    [[nodiscard]] HRESULT UninitialiseWindow() override;
    [[nodiscard]] LPTSTR GetClassWindowStyles(DWORD* cls, DWORD* style, DWORD* extra) override;
    STDMETHODIMP put_Owner(const OAHWND next) override;
    STDMETHODIMP put_WindowStyle(const long style) override;
    STDMETHODIMP put_WindowStyleEx(const long style) override;
    STDMETHODIMP put_Visible(const long visible) override;
    STDMETHODIMP put_WindowState(const long state) override;
    STDMETHODIMP SetWindowPosition(const long left, const long top, const long width, const long height) override;
    [[nodiscard]] BOOL OnSize(const LONG width, const LONG height) override;
    [[nodiscard]] INT_PTR OnReceiveMessage(const HWND hwnd, const UINT msg, const WPARAM w, const LPARAM l) override;
};

class VideoControl final : public CBaseControlVideo
{
    Renderer* owner;
    // The format as IBasicVideo reports it: a positive height also for
    // top-down RGB, whose connection format stores a negative one.
    VIDEOINFOHEADER reported{};
    [[nodiscard]] SIZE ReportedSize() const;

  public:
    VideoControl(Renderer* const renderer, CCritSec* const lock, IUnknown* const outer, HRESULT* const hr);
    [[nodiscard]] HRESULT IsDefaultTargetRect() override;
    [[nodiscard]] HRESULT SetDefaultTargetRect() override;
    [[nodiscard]] HRESULT SetTargetRect(RECT* const r) override;
    [[nodiscard]] HRESULT GetTargetRect(RECT* r) override;
    [[nodiscard]] HRESULT IsDefaultSourceRect() override;
    [[nodiscard]] HRESULT SetDefaultSourceRect() override;
    [[nodiscard]] HRESULT SetSourceRect(RECT* const r) override;
    [[nodiscard]] HRESULT GetSourceRect(RECT* r) override;
    STDMETHODIMP GetCurrentImage(long* const size, long* const image) override;
    [[nodiscard]] HRESULT GetStaticImage(long* size, long* const image) override;
    [[nodiscard]] VIDEOINFOHEADER* GetVideoFormat() override;
    STDMETHODIMP GetPreferredAspectRatio(long* width, long* height) override;
};

// HDR metadata read from the local file for one sample (see Renderer::fileMetadata).
struct FileMetadata
{
    std::vector<BYTE> dovi, hdr10Plus;
    StaticHdr container;
};

class Renderer final : public CBaseVideoRenderer,
                       public IAMFilterMiscFlags,
                       public ISpecifyPropertyPages,
                       public ISubRender11,
                       public ISubRenderConsumer2,
                       public IPlaceboSettings,
                       public IPlaceboDiagnostics,
                       public IMFGetService,
                       public IMFVideoProcessor,
                       public IKsPropertySet,
                       public CExFilterConfigImpl
{
#ifdef PLACEBO_TEST_PRESENT_PIXELS
    friend class RendererRestartTest;
#endif
    friend class DecoderPin;
    friend class VideoWindow;
    friend class VideoControl;
    friend struct ControlTarget;
    PlaceboBackend backend;
    DXVA2_ProcAmpValues procAmp{{{{0, 0}}}, {{{0, 1}}}, {{{0, 0}}}, {{{0, 1}}}};
    DvProcessor dv;
    MediaFormat format;
    PlaceboSettings settings;
    PlaceboStatus status;
    PlaceboDiagnostics diagnostics;
    std::mutex statusLock;
    // Covers preprocessing and temporal delivery outside CBaseRenderer::Receive.
    // Flush/Stop must wake the base scheduler before waiting on this lock.
    CCritSec receiveLock;

    // The CPU Queue between the decoder and the presentation thread, which
    // does everything the decoder's thread did before: preprocessing,
    // scheduling and presenting. The decoder only waits while it is full.
    struct Inbound
    {
        enum class Kind
        {
            Sample,
            Segment,
            End,
            Format
        } kind = Kind::Sample;
        Microsoft::WRL::ComPtr<IMediaSample> sample;
        CMediaType type; // Format: a reconnect, for the pictures after it
        REFERENCE_TIME start{0}, stop{0};
        double rate{1};
    };

    InboundQueue<Inbound> inbound;
    std::thread presenter;
    std::once_flag presenterStarted;
    std::atomic<int> cpuQueueSize{16};
    // The first error of the presentation thread, returned to the decoder.
    std::atomic<HRESULT> inboundError{S_OK};
    DvdMenu dvd;
    // The queues in use: short in a DVD menu, so that the highlight follows
    // the mouse at once.
    [[nodiscard]] int CpuQueue() const;
    [[nodiscard]] int GpuQueue() const;
    [[nodiscard]] HRESULT Enqueue(Inbound&& item);
    void PresentInbound();
    // While the decoder delivers nothing, Smooth Motion shows the pictures of
    // its GPU Queue. True when it presented one.
    [[nodiscard]] bool PresentFromGpuQueue();
    // Pictures wait for the following one (Smooth Motion, deinterlacing). How
    // long to wait for it in milliseconds; 0 when none is held.
    [[nodiscard]] int HeldPictureWait();
    // Shows the held pictures when no other follows, e.g. a still DVD menu.
    HRESULT ShowHeldPictures();
    [[nodiscard]] HRESULT ReceivePicture(IMediaSample* sample);
    std::atomic<std::uint64_t> leftOutTicks{0U}; // Smooth Motion ticks after their refresh
    // Drops the queued pictures (flush, stop) and releases a waiting decoder.
    void ClearInbound();
    std::unique_ptr<VideoWindow> window;
    std::unique_ptr<VideoControl> control;
    RECT source{}, target{};
    REFERENCE_TIME segment{0};
    std::atomic<REFERENCE_TIME> frameStart{0}, frameStop{0}, frameDuration{0};
    // Player subtitles (ISubRender11) and a subtitle renderer such as
    // XySubFilter (ISubRenderConsumer) share the overlay; both may be active.
    std::mutex overlayLock;
    PlaceboBackend::OverlayPainter hostSubtitles;
    // Hands the render device to the player's subtitle callback.
    std::function<void(ID3D11Device* device)> hostSubtitleDevice;
    const std::shared_ptr<XySubBridge> xySub{std::make_shared<XySubBridge>()};
    bool xySubInstalled{false};
    void InstallSubtitleOverlay();
    // MPC-BE builds its subtitle buffer when it gets the device and sizes it
    // only when the window size changes. Giving it the device before it
    // applies the first size keeps text subtitles undistorted (issue 28).
    void AttachSubtitleDevice();
    unsigned sideDataLogged{0U};
    bool fieldDecisionLogged{false};
    std::atomic<FILTER_STATE> windowState{State_Stopped};
    // The paused sample already presented as preview. Run renders that same
    // held sample again; skip it so each picture is presented and counted once.
    std::mutex previewLock;
    IMediaSample* previewed{nullptr};
    // HDR metadata read from the local file for samples whose decoder attached
    // none (Dolby Vision Profile 5/8, HDR10+, static HDR10), keyed by sample
    // start until DoRenderSample applies it.
    std::mutex fileMetadataLock;
    std::map<REFERENCE_TIME, FileMetadata> fileMetadata;
    [[nodiscard]] bool LookupFileMetadata(IMediaSample* const sample, const VideoFrame& frame, FileMetadata& out);
    void ClearFileMetadata();
    void SetPreviewed(IMediaSample* const sample);
    [[nodiscard]] bool TakePreviewed(IMediaSample* const sample);
    QueuedVideoFrame pending, previous;
    std::atomic<bool> deinterlacingActive{false};
    bool buffering{false}, smoothBuffering{false};
    QueuedVideoFrame followingQueued;
    std::atomic<bool> smoothEnabled{false};
    // Use Dolby Vision on Profile 7 and 8 (Profile 5 always does).
    std::atomic<bool> dolbyVisionPreferred{true};
    [[nodiscard]] bool KeepDolbyVision(const VideoFrame& base) const;
    std::atomic<double> motionPeriod{0};
    std::atomic<bool> refreshDirty{true};
    // Display-synchronous Smooth Motion; the streaming thread owns the slots,
    // state changes only request a fresh anchor.
    VsyncSlots vsyncSlots;
    // Without Smooth Motion: the refresh of each frame, and the moment the
    // sample DoRenderSample receives next is handed to DXGI.
    FrameSlots frameSlots;
    REFERENCE_TIME lockedStart{-1};
    std::int64_t lockedPresentQpc{0};
    LONGLONG takenSlot{0}; // the refresh the last scheduled frame occupies
    std::atomic<bool> vsyncReanchor{true};
    // Without Smooth Motion, a video faster than the display shows one frame
    // per refresh: the stream time the next shown frame is due (-1: none yet).
    double displayDue{-1}, displayRefresh{0}; // 100 ns units
    int displaySkips{0};                      // in the current drop counter epoch
    // Frame stepping (the graph's IVideoFrameStep, Ctrl+Right in MPC-HC/BE):
    // source frames still to show. After the last one the renderer reports
    // EC_STEP_COMPLETE and holds the next picture until Run, Stop or a flush,
    // so the pause that follows keeps the stepped frame on screen.
    std::atomic<long> stepRemaining{0};
    std::atomic<bool> stepHeld{false};
    std::uint64_t stepFrame{0U}; // the source frame last presented (fields and ticks share it)
    void CountStep(const FieldSample* const field, const bool running);
    std::uint64_t surplusTicks{0U};
    unsigned lateTicks{0U};
    HANDLE refreshTimer{nullptr};
    PresentLead presentLead;
    std::atomic<int> presentAheadSetting{0};
    int traceLead{0};
    unsigned traceTight{0U};
    double traceMargin{1e9};
    LONGLONG traceSlot{0};
    std::uint64_t tracePhaseAt{0U};
    double tracePhaseLow{1e9}, tracePhaseHigh{-1e9}, traceOffsetLow{1e9}, traceOffsetHigh{-1e9};
    HMONITOR motionMonitor{nullptr};
    std::vector<QueuedVideoFrame> motionQueue, motionPast;
    std::atomic<float> motionRadius{0};
    std::atomic<int> motionLookahead{2};
    // GPU Queue: pictures Smooth Motion uploads before showing the first.
    std::atomic<int> gpuQueueSize{8};
    int bufferedLookahead{2};
    [[nodiscard]] HRESULT DeliverQueuedMotion();
    [[nodiscard]] HRESULT DeliverMotion(const QueuedVideoFrame& frame,
                                        const std::uint64_t past,
                                        const std::uint64_t future,
                                        const std::uint64_t afterNext = 0U,
                                        const std::shared_ptr<const std::vector<TemporalFrame>> temporal = {});
    void ResetFields(const bool preserveBlackBars = true, const bool preserveVideo = false);
    [[nodiscard]] HRESULT
    DeliverFields(const QueuedVideoFrame& frame, const std::uint64_t past, const std::uint64_t future);
    [[nodiscard]] HRESULT PrepareWindow();
    std::atomic<HMONITOR> profileMonitor{nullptr};
    HRESULT UpdateDisplayProfile(const bool refresh = false);
    // Content profile for the playing file (by folder, or previewed by the menu);
    // `settings` stays the normal settings, the backend and Smooth Motion use
    // Effective(settings).
    ContentProfiles::Profile contentProfile;

    [[nodiscard]] PlaceboSettings Effective(const PlaceboSettings& base) const
    {
        auto result{ContentProfiles::Apply(base, contentProfile)};
        // A LUT next to the video replaces the configured one, also when that is off.
        if (result.lutFromFolder && !folderLut.path.empty() && (folderLut.path.size() < std::size(result.lutPath)))
        {
            ::wcscpy_s(result.lutPath.data(), result.lutPath.size(), folderLut.path.c_str());
            result.lutEnabled = TRUE;
        }
        // Shortcut comparison: all shaders off for this playback, never saved.
        if (shadersBypassed)
        {
            for (auto& shader : result.userShaders.shaders)
            {
                shader.enabled = 0;
            }
        }
        return result;
    }

    bool shadersBypassed{false};
    // Profile chosen with the "Next Profile" shortcut for the playing file:
    // empty = by folder, otherwise a profile name or ContentProfiles::DefaultName.
    std::wstring forcedProfile;

    std::wstring contentPath;
    BlurayDisc::Disc contentBluray; // empty unless a Blu-ray plays
    // The LUT found next to contentPath (Settings/FolderLut.h); its path is
    // cleared when the renderer could not use the file.
    FolderLut::Found folderLut;
    std::wstring folderLutFailed;
    // Shows which LUT the folder gave, once per video.
    void AnnounceFolderLut(const bool unreadable);
    void UpdateMotionSettings();
    void UpdateContentProfile(IPin* const peer);
    // decide: playback starts, so the profile the file gets is fixed until
    // another file plays; before that it follows the conditions.
    bool SelectContentProfile(const wchar_t* const display, const bool decide = false);
    // The video's resolution, frame rate and dynamic range; readFile looks for
    // HDR10+ in the file when a profile needs it.
    [[nodiscard]] ContentProfiles::Video ContentVideo(const std::vector<ContentProfiles::Profile>&,
                                                      const bool readFile);
    // The profile chosen automatically at the start of the file (empty = Main),
    // so it never changes by itself during playback.
    bool profileDecided{false};
    std::wstring decidedProfile;
    ContentProfiles::Video decidedVideo;
    // The first picture since the start or a stop: its time, to read HDR10+
    // from the file, and whether the decoder attached HDR10+ itself.
    std::mutex firstPictureLock;
    bool firstPictureSeen{false}, firstPictureHdr10Plus{false};
    REFERENCE_TIME firstPictureStart{0};

    // Display mode switching in fullscreen. The window thread owns the switcher;
    // other threads publish the active profile's list and request a check.
    struct ModeConfig
    {
        bool enabled{false};
        std::vector<DisplayModes::Mode> modes;
        float delay{0};
        int windowsHdrToggle{0};
        bool hdrPassthrough{false};
    };

    std::mutex modeLock;
    ModeConfig modeConfig;
    std::shared_ptr<ModePause> modePause; // guarded by modeLock
    DisplayModes::Switcher modeSwitcher;
    WindowsHdr::Switcher hdrSwitcher;
    RECT modeWindow{}; // fullscreen window rectangle when the mode was switched
    std::atomic<std::uint64_t> modeHoldUntil{0U};
    // The source's frame duration. frameDuration follows the presented samples,
    // which Smooth Motion delivers at the display rate.
    std::atomic<REFERENCE_TIME> contentDuration{0};
    // For the control channel: the place in the file of the last picture (-1
    // before the first one) and the file's length (0 when unknown).
    std::atomic<REFERENCE_TIME> filePosition{-1}, fileLength{0};
    // Playback rate from the last NewSegment; a changed rate re-checks the
    // display mode and logs the next sample durations.
    std::atomic<double> playbackRate{1.};
    PlaybackClockRate clockRateDetector;
    std::atomic<bool> resetClockRateDetector{true};
    std::atomic<double> clockPlaybackRate{1.};
    std::atomic<int> rateTraceFrames{0};
    void PublishDisplayModes();
    void RequestModeCheck(const UINT delay = 250U);
    bool CheckDisplayMode(ModePause* const paused = nullptr);
    [[nodiscard]] std::wstring GraphFilters();
    void CheckWindowsHdr(const ModeConfig& config, const wchar_t* const device, const bool fullscreen);
    void HoldForDisplayChange(const float delay);
    void PausePlayback(const DWORD milliseconds, const HWND switchWindow = nullptr);
    bool ExternalStateChange();

  public:
    Renderer(IUnknown* const outer, HRESULT* hr);
    ~Renderer();

    ULONG STDMETHODCALLTYPE GetMiscFlags() override
    {
        return AM_FILTER_MISC_FLAGS_IS_RENDERER;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        return GetOwner()->QueryInterface(riid, ppv);
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return GetOwner()->AddRef();
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        return GetOwner()->Release();
    }

    STDMETHODIMP NonDelegatingQueryInterface(REFIID id, void** out) override;
    [[nodiscard]] CBasePin* GetPin(const int index) override;
    [[nodiscard]] HRESULT CheckMediaType(const CMediaType* const mt) override;
    [[nodiscard]] HRESULT SetMediaType(const CMediaType* const mt) override;
    [[nodiscard]] HRESULT DoRenderSample(IMediaSample* const sample) override;
    void OnReceiveFirstSample(IMediaSample* const sample) override;
    [[nodiscard]] HRESULT Receive(IMediaSample* const sample) override;
    [[nodiscard]] HRESULT BeginFlush() override;
    [[nodiscard]] HRESULT DrainFields();
    [[nodiscard]] HRESULT CompleteConnect(IPin* const pin) override;
    [[nodiscard]] HRESULT BreakConnect() override;
    [[nodiscard]] HRESULT EndFlush() override;
    // The source names the trigger in the opt-in diagnostic log.
    void Repaint(const char* const reason = "other");
    std::uint64_t traceDrops{0U}, traceRepeats{0U}, traceGlitches{0U};
    // Tick of the last scheduled frame presented while running. A repaint
    // during active playback is left to the next scheduled frame.
    std::atomic<std::uint64_t> lastTimedPresent{0U};
    // Some sources leave unchanged pictures out, so the next frame can be
    // seconds away (screen recordings). A deferred repaint then redraws the
    // current frame itself, at most every StillPictureMs.
    std::atomic<std::uint64_t> stillDeferredAt{0U}, lastStillRepaint{0U};
    [[nodiscard]] BOOL ScheduleSample(IMediaSample* const sample) override;
    [[nodiscard]] HRESULT
    ShouldDrawSampleNow(IMediaSample* const sample, REFERENCE_TIME* start, REFERENCE_TIME* stop) override;
    [[nodiscard]] HRESULT
    ScheduleOnRefresh(IMediaSample* const sample, REFERENCE_TIME* start, REFERENCE_TIME* stop, const HRESULT decided);
    [[nodiscard]] HRESULT ScheduleFrameOnRefresh(IMediaSample* const sample,
                                                 FieldSample* const field,
                                                 REFERENCE_TIME* start,
                                                 REFERENCE_TIME* stop,
                                                 const HRESULT decided);
    bool WaitForPresent(const std::int64_t until);
    // Takes a deliberate wait that began at this performance counter reading
    // out of the render time the base class measures for its drop and quality
    // decisions. Upload, rendering and the handover stay in it.
    void ExcludeWait(const std::int64_t begin);
    [[nodiscard]] bool WaitForQpc(const std::int64_t until, const std::int64_t deadline);
    [[nodiscard]] bool SkipForDisplay(IMediaSample* const sample);
    void NewSegment(const REFERENCE_TIME start, const double rate);
    void ToggleStatistics();
    // Runs a keyboard shortcut (Shortcuts::Action) on the window thread.
    void RunShortcut(const int action);
    // Opens the settings window over the player, or shows the open one. Runs on
    // the player's thread, with the window's modal loop until it closes.
    static void OpenSettings(const HWND video);
    // The settings change itself; SetSettings adds forwarding to the playing
    // renderer when this one only serves a settings window.
    [[nodiscard]] HRESULT ApplySettings(const PlaceboSettings* next);
    // Whether this renderer plays a video (connected in a graph).
    [[nodiscard]] bool Playing();
    // Another renderer of this process that plays a video while this one has
    // none, e.g. PotPlayer's Preferences > Video renderer settings. Called
    // with LiveRenderers::lock held, which keeps that renderer alive.
    [[nodiscard]] Renderer* PlayingPeer();
    STDMETHODIMP Stop() override;
    STDMETHODIMP Run(const REFERENCE_TIME start) override;
    STDMETHODIMP Pause() override;
    [[nodiscard]] HRESULT OnStartStreaming() override;
    STDMETHODIMP GetPages(CAUUID* const pages) override;
    STDMETHODIMP GetService(REFGUID service, REFIID id, void** out) override;
    STDMETHODIMP GetProcAmpRange(const DWORD property, DXVA2_ValueRange* range) override;
    STDMETHODIMP GetProcAmpValues(const DWORD flags, DXVA2_ProcAmpValues* const values) override;
    STDMETHODIMP SetProcAmpValues(const DWORD flags, DXVA2_ProcAmpValues* const values) override;

    STDMETHODIMP GetAvailableVideoProcessorModes(UINT* count, GUID** modes) override
    {
        if (count)
        {
            *count = 0U;
        }
        if (modes)
        {
            *modes = nullptr;
        }
        return E_NOTIMPL;
    }

    STDMETHODIMP GetVideoProcessorCaps([[maybe_unused]] GUID* const mode,
                                       [[maybe_unused]] DXVA2_VideoProcessorCaps* const caps) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP GetVideoProcessorMode([[maybe_unused]] GUID* const mode) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetVideoProcessorMode([[maybe_unused]] GUID* const mode) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP GetFilteringRange([[maybe_unused]] const DWORD setting,
                                   [[maybe_unused]] DXVA2_ValueRange* const range) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP GetFilteringValue([[maybe_unused]] const DWORD setting,
                                   [[maybe_unused]] DXVA2_Fixed32* const value) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetFilteringValue([[maybe_unused]] const DWORD setting,
                                   [[maybe_unused]] DXVA2_Fixed32* const value) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP GetBackgroundColor([[maybe_unused]] COLORREF* const color) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP SetBackgroundColor([[maybe_unused]] const COLORREF color) override
    {
        return E_NOTIMPL;
    }

    // IKsPropertySet: AM_KSPROPSETID_FrameStep and copy protection.
    STDMETHODIMP Set(REFGUID set,
                     const DWORD id,
                     [[maybe_unused]] const LPVOID instance,
                     [[maybe_unused]] const DWORD instanceBytes,
                     const LPVOID data,
                     const DWORD bytes) override;
    STDMETHODIMP Get(REFGUID set,
                     [[maybe_unused]] const DWORD id,
                     [[maybe_unused]] const LPVOID instance,
                     [[maybe_unused]] const DWORD instanceBytes,
                     [[maybe_unused]] const LPVOID data,
                     [[maybe_unused]] const DWORD bytes,
                     [[maybe_unused]] DWORD* const returned) override;
    STDMETHODIMP QuerySupported(REFGUID set, const DWORD id, DWORD* const support) override;
    STDMETHODIMP SetCallback11(ISubRender11Callback* const next) noexcept override;
    // ISubRenderConsumer2 (SubRenderIntf.h)
    STDMETHODIMP GetBool(const LPCSTR field, bool* const value) noexcept override;
    STDMETHODIMP GetInt(const LPCSTR field, int* const value) noexcept override;
    STDMETHODIMP GetSize(const LPCSTR field, SIZE* const value) noexcept override;
    STDMETHODIMP GetRect(const LPCSTR field, RECT* const value) noexcept override;
    STDMETHODIMP GetUlonglong(const LPCSTR field, ULONGLONG* const value) noexcept override;
    STDMETHODIMP GetDouble(const LPCSTR field, double* const value) noexcept override;
    STDMETHODIMP GetString(const LPCSTR field, LPWSTR* const value, int* const chars) noexcept override;
    STDMETHODIMP GetBin(const LPCSTR field, LPVOID* const value, [[maybe_unused]] int* const size) noexcept override;
    STDMETHODIMP SetBool([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const bool value) noexcept override;
    STDMETHODIMP SetInt([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const int value) noexcept override;
    STDMETHODIMP SetSize([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const SIZE value) noexcept override;
    STDMETHODIMP SetRect([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const RECT value) noexcept override;
    STDMETHODIMP SetUlonglong([[maybe_unused]] const LPCSTR field,
                              [[maybe_unused]] const ULONGLONG value) noexcept override;
    STDMETHODIMP SetDouble([[maybe_unused]] const LPCSTR field, [[maybe_unused]] const double value) noexcept override;
    STDMETHODIMP SetString([[maybe_unused]] const LPCSTR field,
                           [[maybe_unused]] const LPWSTR value,
                           [[maybe_unused]] const int chars) noexcept override;
    STDMETHODIMP SetBin([[maybe_unused]] const LPCSTR field,
                        [[maybe_unused]] const LPVOID value,
                        [[maybe_unused]] const int size) noexcept override;
    STDMETHODIMP GetMerit(ULONG* merit) noexcept override;
    STDMETHODIMP Connect(ISubRenderProvider* const provider) noexcept override;
    STDMETHODIMP Disconnect() noexcept override;
    STDMETHODIMP
    DeliverFrame(const REFERENCE_TIME start,
                 const REFERENCE_TIME stop,
                 const LPVOID context,
                 ISubRenderFrame* const frame) noexcept override;
    STDMETHODIMP Clear(const REFERENCE_TIME clearNewerThan) noexcept override;
    STDMETHODIMP GetSettings(PlaceboSettings* out) override;
    STDMETHODIMP SetSettings(PlaceboSettings* const next) override;
    STDMETHODIMP GetStatus(PlaceboStatus* const out) override;
    STDMETHODIMP GetDiagnostics(PlaceboDiagnostics* out) override;
    STDMETHODIMP ReadPixels(const int width, const int height, BYTE* const rgba, const SIZE_T bytes) override;
    STDMETHODIMP Flt_GetBool(const LPCSTR field, bool* value) override;
    STDMETHODIMP Flt_GetInt(const LPCSTR field, int* value) override;
    STDMETHODIMP Flt_GetInt64(const LPCSTR field, __int64* value) override;
    STDMETHODIMP Flt_GetDouble(const LPCSTR field, double* value) override;
    STDMETHODIMP Flt_GetBin(const LPCSTR field, LPVOID* value, unsigned* size) override;
    STDMETHODIMP Flt_SetBool(const LPCSTR field, const bool value) override;
    STDMETHODIMP Flt_SetInt(const LPCSTR field, const int value) override;
    STDMETHODIMP Flt_SetBin(const LPCSTR field, const LPVOID value, const int size) override;
};
