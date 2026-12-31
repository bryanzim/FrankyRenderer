#pragma once

// UHD Blu-ray carries Profile 7 as two HEVC streams and signals Dolby Vision in
// the clip information (.clpi), not in the transport stream, so FFmpeg attaches
// no DV configuration. The format fixes the PIDs: base layer 0x1011,
// enhancement layer (EL pictures and RPU) 0x1015. Returns {base, enhancement}
// stream indices, or {-1, -1}.

#include "MetadataParser.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <utility>

[[nodiscard]] inline std::pair<int, int> BlurayLayers(const AVFormatContext* const context)
{
    int base{-1}, enhancement{-1};
    if (!context || !context->iformat || !std::strstr(context->iformat->name, "mpegts"))
    {
        return {-1, -1};
    }
    for (unsigned i{0U}; i < context->nb_streams; ++i)
    {
        const auto* const stream{context->streams[i]};
        if (stream->codecpar->codec_id != AV_CODEC_ID_HEVC)
        {
            continue;
        }
        if (stream->id == 0x1011)
        {
            base = static_cast<int>(i);
        }
        else if (stream->id == 0x1015)
        {
            enhancement = static_cast<int>(i);
        }
    }
    return (base >= 0) && (enhancement >= 0) ? std::pair{base, enhancement} : std::pair{-1, -1};
}

// Reads local enhancement pictures or MEL metadata; never decodes the base layer.
class EnhancementReader
{
    const std::atomic<bool>* cancelled{nullptr};

    void CheckCancelled() const
    {
        check(!cancelled || !cancelled->load(), "enhancement read cancelled");
    }

    AVFormatContext *input{nullptr}, *description{nullptr};
    AVPacket *packet{nullptr}, *split{nullptr};
    Layer enhancement;
    int video{-1}, lengthSize{0};
    bool ended{false}, needKeyframe{false}, positioned{false};
    bool separateTrack{false};
    LONGLONG origin{0}, lastRequested{-1};
    DoviMetadataParser metadataParser;
    enum class Mode
    {
        Unknown,
        Metadata,
        Residual
    } mode = Mode::Unknown;

  public:
    // NAL units of one enhancement access unit, length-prefixed or Annex B.
    [[nodiscard]] static std::vector<std::uint8_t>
    Rpu(const std::uint8_t* const bytes, const std::size_t size, const int lengths)
    {
        std::vector<std::uint8_t> result;
        const auto inspect{[&](const std::size_t begin, const std::size_t end)
                           {
                               if ((end >= begin + 2U) && (((bytes[begin] >> 1U) & 63U) == 62U))
                               {
                                   check(result.empty(), "one RPU per enhancement access unit");
                                   result.assign(bytes + begin, bytes + end);
                               }
                           }};
        if (lengths)
        {
            std::size_t at{0U};
            while (at < size)
            {
                check(at + lengths <= size, "RPU NAL length");
                std::uint32_t count{0U};
                for (int i{0}; i < lengths; ++i)
                {
                    count = (count << 8U) | bytes[at++];
                }
                check((count >= 2U) && (count <= size - at), "RPU NAL bounds");
                inspect(at, at + count);
                at += count;
            }
        }
        else
        {
            std::size_t begin{size};
            for (std::size_t i{0U}; i + 2U < size; ++i)
            {
                if ((bytes[i] == 0U) && (bytes[i + 1U] == 0U) && (bytes[i + 2U] == 1U))
                {
                    if (begin < size)
                    {
                        inspect(begin, (i > 0U) && (bytes[i - 1U] == 0U) ? i - 1U : i);
                    }
                    begin = i + 3U;
                    i += 2U;
                }
            }
            if (begin < size)
            {
                inspect(begin, size);
            }
        }
        return result;
    }

  private:
    void Push(AVPacket* const value, const int lengths)
    {
        if (mode != Mode::Residual)
        {
            const auto rpu{Rpu(value->data, value->size, lengths)};
            check(!rpu.empty(), "enhancement RPU required");
            const auto metadata{metadataParser.ParseMel(rpu.data(), rpu.size())};
            if (metadata)
            {
                metadata->pts = metadata->best_effort_timestamp = value->pts;
                check(enhancement.frames.size() < 128U, "bounded MEL presentation queue");
                const auto at{std::upper_bound(enhancement.frames.begin(),
                                               enhancement.frames.end(),
                                               value->pts,
                                               [](const std::int64_t pts, AVFrame* const frame)
                                               { return pts < frame->best_effort_timestamp; })};
                enhancement.frames.insert(at, metadata);
                mode = Mode::Metadata;
                return;
            }
            // A later residual-bearing picture requires reference pictures too.
            // Re-read from the preceding keyframe instead of starting at a P/B picture.
            const bool restart{mode == Mode::Metadata};
            mode = Mode::Residual;
            if (restart)
            {
                Seek(lastRequested);
                return;
            }
        }
        if (!enhancement.decoder)
        {
            enhancement.init(enhancement.stream, device);
        }
        enhancement.push(value);
    }

    ID3D11Device* device{nullptr}; // Owned by the caller's Render for this reader's lifetime.

    static void Append(std::vector<std::uint8_t>& data, const std::uint8_t* const bytes, const std::size_t size)
    {
        data.insert(data.end(), {0, 0, 0, 1});
        data.insert(data.end(), bytes, bytes + size);
    }

    [[nodiscard]] LONGLONG Time(AVFrame* const frame) const
    {
        check(frame->best_effort_timestamp != AV_NOPTS_VALUE, "EL frame PTS required");
        return av_rescale_q(frame->best_effort_timestamp, enhancement.stream->time_base, AVRational{1, 10000000}) -
               origin;
    }

    void Seek(const LONGLONG target)
    {
        const auto pts{av_rescale_q(
            (std::max)(0LL, target - 20000000LL) + origin, AVRational{1, 10000000}, input->streams[video]->time_base)};
        avcheck(av_seek_frame(input, video, pts, AVSEEK_FLAG_BACKWARD), "seek enhancement only");
        for (auto frame : enhancement.frames)
        {
            av_frame_free(&frame);
        }
        enhancement.frames.clear();
        if (enhancement.decoder)
        {
            avcodec_flush_buffers(enhancement.decoder);
        }
        metadataParser.Reset();
        av_packet_unref(packet);
        av_packet_unref(split);
        ended = false;
        needKeyframe = true;
        positioned = true;
    }

    [[nodiscard]] bool Read(bool advance = false)
    {
        while (advance || enhancement.frames.empty())
        {
            CheckCancelled();
            advance = false;
            if (ended)
            {
                return false;
            }
            const int result{av_read_frame(input, packet)};
            if (result == AVERROR_EOF)
            {
                if (enhancement.decoder)
                {
                    enhancement.push(nullptr);
                }
                ended = true;
                continue;
            }
            avcheck(result, "read EL packet source");
            if ((packet->stream_index == video) && (!needKeyframe || (packet->flags & AV_PKT_FLAG_KEY)))
            {
                needKeyframe = false;
                if (separateTrack)
                {
                    const auto parameters{enhancement.stream->codecpar};
                    const int lengths{(parameters->extradata_size > 21) && (parameters->extradata[0] == 1)
                                          ? (parameters->extradata[21] & 3) + 1
                                          : 0};
                    Push(packet, lengths);
                    av_packet_unref(packet);
                    continue;
                }
                std::vector<std::uint8_t> data;
                std::size_t offset{0U};
                while (offset < static_cast<std::size_t>(packet->size))
                {
                    check(offset + lengthSize <= static_cast<std::size_t>(packet->size), "EL NAL length");
                    std::uint32_t size{0U};
                    for (int i{0}; i < lengthSize; ++i)
                    {
                        size = (size << 8U) | packet->data[offset++];
                    }
                    check((size >= 2U) && (size <= static_cast<std::size_t>(packet->size) - offset), "EL NAL bounds");
                    const auto nal{packet->data + offset};
                    const int type{(nal[0] >> 1) & 63};
                    if (type == 63)
                    {
                        check(size >= 4U, "EL wrapper");
                        Append(data, nal + 2U, size - 2U);
                    }
                    else if (type == 62)
                    {
                        Append(data, nal, size);
                    }
                    offset += size;
                }
                check(!data.empty(), "EL payload required");
                avcheck(av_new_packet(split, static_cast<int>(data.size())), "EL packet allocation");
                std::memcpy(split->data, data.data(), data.size());
                split->pts = packet->pts;
                split->dts = packet->dts;
                split->duration = packet->duration;
                split->flags = packet->flags;
                Push(split, 0);
                av_packet_unref(split);
            }
            av_packet_unref(packet);
        }
        return true;
    }

  public:
    // clipOrigin (100 ns) replaces the stream start as time zero, e.g. a
    // Blu-ray playlist item's IN time. Negative keeps the stream start.
    EnhancementReader(const char* const path,
                      ID3D11Device* const decoderDevice,
                      const std::atomic<bool>* const cancel = nullptr,
                      const LONGLONG clipOrigin = -1)
        : cancelled(cancel), device(decoderDevice)
    {
        const auto startOf{
            [clipOrigin](const AVStream* const stream)
            {
                if (clipOrigin >= 0)
                {
                    return clipOrigin;
                }
                return stream->start_time == AV_NOPTS_VALUE
                           ? 0LL
                           : av_rescale_q(stream->start_time, stream->time_base, AVRational{1, 10000000});
            }};
        try
        {
            input = avformat_alloc_context();
            check(input != nullptr, "enhancement format context");
            if (cancelled)
            {
                input->interrupt_callback = {[](void* const p) -> int
                                             { return static_cast<const std::atomic<bool>*>(p)->load(); },
                                             const_cast<std::atomic<bool>*>(cancelled)};
            }
            avcheck(avformat_open_input(&input, path, nullptr, nullptr), "open local enhancement file");
            avcheck(avformat_find_stream_info(input, nullptr), "enhancement stream information");
            const auto bluray{BlurayLayers(input)};
            video =
                bluray.first >= 0 ? bluray.first : av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
            check(video >= 0, "video source required");
            const auto source{input->streams[video]};
            const auto c{source->codecpar};
            // A separate EL track already carries its own presentation timestamps.
            // Decode only that track; the player's existing decoder still supplies BL.
            for (unsigned i{0U}; i < input->nb_streams; ++i)
            {
                const auto candidate{input->streams[i]};
                const auto parameters{candidate->codecpar};
                const auto config{av_packet_side_data_get(
                    parameters->coded_side_data, parameters->nb_coded_side_data, AV_PKT_DATA_DOVI_CONF)};
                const auto* const record{config && (config->size >= sizeof(AVDOVIDecoderConfigurationRecord))
                                             ? reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(config->data)
                                             : nullptr};
                if ((i == static_cast<unsigned>(video)) || (parameters->codec_id != AV_CODEC_ID_HEVC))
                {
                    continue;
                }
                if ((static_cast<int>(i) == bluray.second) ||
                    (record && (record->dv_profile == 7U) && record->el_present_flag && record->rpu_present_flag &&
                     !record->bl_present_flag))
                {
                    origin = startOf(source);
                    video = static_cast<int>(i);
                    separateTrack = true;
                    enhancement.stream = candidate;
                    packet = av_packet_alloc();
                    split = av_packet_alloc();
                    check(packet && split, "EL packets");
                    return;
                }
            }
            auto sd{av_packet_side_data_get(c->coded_side_data, c->nb_coded_side_data, AV_PKT_DATA_DOVI_CONF)};
            check((c->codec_id == AV_CODEC_ID_HEVC) && sd && (sd->size >= sizeof(AVDOVIDecoderConfigurationRecord)),
                  "Profile 7 metadata required");
            auto dv{reinterpret_cast<const AVDOVIDecoderConfigurationRecord*>(sd->data)};
            check((dv->dv_profile == 7) && dv->el_present_flag && dv->bl_present_flag && dv->rpu_present_flag,
                  "Profile 7 layered file required");
            check((c->extradata_size > 21) && (c->extradata[0] == 1), "HVCC source required");
            lengthSize = (c->extradata[21] & 3) + 1;
            origin = startOf(source);
            description = avformat_alloc_context();
            check(description != nullptr, "EL stream description");
            const auto stream{avformat_new_stream(description, nullptr)};
            check(stream != nullptr, "EL stream");
            stream->time_base = source->time_base;
            stream->r_frame_rate = source->r_frame_rate;
            stream->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
            stream->codecpar->codec_id = AV_CODEC_ID_HEVC;
            // The enhancement layer's SPS supplies its actual dimensions.
            // Do not assume half-size UHD when initializing the HEVC decoder.
            enhancement.stream = stream;
            packet = av_packet_alloc();
            split = av_packet_alloc();
            check(packet && split, "EL packets");
        }
        catch (...)
        {
            av_packet_free(&packet);
            av_packet_free(&split);
            avformat_close_input(&input);
            avformat_free_context(description);
            throw;
        }
    }

    ~EnhancementReader()
    {
        av_packet_free(&packet);
        av_packet_free(&split);
        avformat_close_input(&input);
        avformat_free_context(description);
    }

    [[nodiscard]] AVFrame* ForTime(const LONGLONG target)
    {
        CheckCancelled();
        check(target >= 0, "nonnegative video time");
        if (!positioned || (target < lastRequested) || (target - lastRequested > 1000000))
        {
            Seek(target);
        }
        lastRequested = target;
        while (Read())
        {
            auto frame{enhancement.frames.front()};
            const auto difference{Time(frame) - target};
            if (difference < -10000)
            {
                enhancement.frames.pop_front();
                av_frame_free(&frame);
                continue;
            }
            if (std::llabs(difference) > 10000)
            {
                // RPU packets follow HEVC decode order. Read ahead until the
                // requested presentation timestamp is available, without decoding EL.
                if (MetadataOnly() && Read(true))
                {
                    continue;
                }
                throw std::runtime_error("base/EL timestamp mismatch: base=" + std::to_string(target) +
                                         " enhancement=" + std::to_string(Time(frame)) + " (100ns)");
            }
            auto result{frame->format == AV_PIX_FMT_NONE ? av_frame_alloc() : av_frame_clone(frame)};
            check(result != nullptr, "retain matched enhancement");
            if (frame->format == AV_PIX_FMT_NONE)
            {
                const int copied{av_frame_copy_props(result, frame)};
                if (copied < 0)
                {
                    av_frame_free(&result);
                    avcheck(copied, "retain matched MEL metadata");
                }
            }
            return result;
        }
        throw std::runtime_error("no enhancement frame for decoded base picture");
    }

    [[nodiscard]] bool MetadataOnly() const
    {
        return (mode == Mode::Metadata) && !enhancement.decoder;
    }
};
