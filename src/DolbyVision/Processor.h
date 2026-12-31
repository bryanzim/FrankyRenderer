#pragma once

// Static HDR10 metadata from the container header (MKV Colour, MP4 mdcv/clli)
// or from the stream (mastering display and content light level SEI).

#include "Renderer/MediaFormat.h"

#ifdef _WIN32
#include <Windows.h>
#include <wrl/client.h>
#endif

#include <memory>
#include <vector>

struct StaticHdr
{
    bool mastering{false}, light{false};
    pl_hdr_metadata hdr{};
};

// Local file feeding the video path upstream of `upstream` (or the graph's only
// file source while the pin is unconnected); empty for streams.
[[nodiscard]] std::wstring SourcePath(IFilterGraph* const graph, IPin* const upstream);

// Internal local-file supplementation. No registered DirectShow filter is needed.
class DvProcessor
{
    struct State;
    std::unique_ptr<State> state;

  public:
    explicit DvProcessor();
    ~DvProcessor();
    [[nodiscard]] HRESULT CheckFormat(IFilterGraph* const graph, IPin* const peer, const MediaFormat& format);
    [[nodiscard]] HRESULT Prepare(IFilterGraph* const graph,
                                  IPin* const peer,
                                  IMediaSample* const input,
                                  const MediaFormat& format,
                                  const REFERENCE_TIME segment,
                                  const double rate,
                                  ID3D11Device* const fallback,
                                  Microsoft::WRL::ComPtr<IMediaSample>& result);
    // Profile 5/8 RPU and HDR10+ for the picture at this file time, read from the local
    // file in one pass when the decoder attaches none; a null output is not
    // wanted. S_OK fills decoder-style side data.
    HRESULT FileMetadata(IFilterGraph* const graph,
                         IPin* const peer,
                         const REFERENCE_TIME fileTime,
                         std::vector<BYTE>* dovi,
                         std::vector<BYTE>* const hdr10Plus);
    [[nodiscard]] StaticHdr StaticHdrInfo() const;
    [[nodiscard]] HRESULT SetDevice(ID3D11Device* const device, const HANDLE mutex);
    void Cancel();
    void Resume();
    void ResetTimeline();
    void RefreshSource(IFilterGraph* const graph, IPin* const peer);
    void Disconnect();
    [[nodiscard]] bool Active() const;
    [[nodiscard]] bool ShouldProcess() const;
    [[nodiscard]] DolbyVisionSource SourceInfo() const;
};
