// Base-layer HDR10 mastering, content light, HDR10+ SEI, and Profile 5 RPU from a synthetic HEVC file.

#include "DolbyVision/BaseLayerMetadataReader.h"

#ifdef _WIN32
#include <Windows.h>
#endif

extern "C"
{
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/mem.h>
#include <libavutil/rational.h>
}

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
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

static void AvRequire(const int code, const char* const message)
{
    if (code < 0)
    {
        std::array<char, 128U> text{};
        av_strerror(code, text.data(), text.size());
        std::printf("FAIL %s: %s\n", message, text.data());
        std::exit(1);
    }
}

static void Put16(std::vector<std::uint8_t>& data, const unsigned value)
{
    data.push_back(static_cast<std::uint8_t>(value >> 8U));
    data.push_back(static_cast<std::uint8_t>(value));
}

static void Put32(std::vector<std::uint8_t>& data, const std::uint32_t value)
{
    Put16(data, value >> 16U);
    Put16(data, value & 0xFFFFU);
}

static void EscapeRbsp(const std::vector<std::uint8_t>& rbsp, std::vector<std::uint8_t>& nal)
{
    int zeros{0};
    for (const std::uint8_t value : rbsp)
    {
        if ((zeros >= 2) && (value <= 3U))
        {
            nal.push_back(3U);
            zeros = 0;
        }
        nal.push_back(value);
        zeros = value == 0U ? zeros + 1 : 0;
    }
}

[[nodiscard]] static std::vector<std::uint8_t> MasteringPayload()
{
    std::vector<std::uint8_t> payload;
    // G, B, R, white in 0.00002 units, then max/min luminance in 0.0001 nits.
    Put16(payload, 8500U);
    Put16(payload, 39850U);
    Put16(payload, 6550U);
    Put16(payload, 2300U);
    Put16(payload, 35400U);
    Put16(payload, 14600U);
    Put16(payload, 15635U);
    Put16(payload, 16450U);
    Put32(payload, 10000000U);
    Put32(payload, 50U);
    return payload;
}

[[nodiscard]] static std::vector<std::uint8_t> LightPayload()
{
    std::vector<std::uint8_t> payload;
    Put16(payload, 1000U);
    Put16(payload, 400U);
    return payload;
}

[[nodiscard]] static std::vector<std::uint8_t> Hdr10PlusPayload(const int average)
{
    AVDynamicHDRPlus* const plus{av_dynamic_hdr_plus_alloc(nullptr)};
    Require(plus != nullptr, "HDR10+ allocation");
    plus->itu_t_t35_country_code = 0xb5U;
    plus->application_version = 1U;
    plus->num_windows = 1U;
    auto& window{plus->params[0]};
    window.window_upper_left_corner_x = {0, 1};
    window.window_upper_left_corner_y = {0, 1};
    window.window_lower_right_corner_x = {1, 1};
    window.window_lower_right_corner_y = {1, 1};
    window.semimajor_axis_internal_ellipse = 1U;
    window.semimajor_axis_external_ellipse = 1U;
    window.semiminor_axis_external_ellipse = 1U;
    window.maxscl[0] = {1, 10};
    window.maxscl[1] = {1, 10};
    window.maxscl[2] = {1, 10};
    window.average_maxrgb = {average, 100};
    window.num_distribution_maxrgb_percentiles = 1U;
    window.distribution_maxrgb[0].percentage = 99U;
    window.distribution_maxrgb[0].percentile = {1, 10};
    window.fraction_bright_pixels = {0, 1};
    window.color_saturation_weight = {1, 1};
    plus->targeted_system_display_maximum_luminance = {400, 1};
    std::uint8_t* encoded{nullptr};
    std::size_t size{0U};
    AvRequire(av_dynamic_hdr_plus_to_t35(plus, &encoded, &size), "HDR10+ T.35 encode");
    av_free(plus);
    std::vector<std::uint8_t> payload{0xb5U, 0x00U, 0x3cU, 0x00U, 0x01U, 0x04U};
    payload.insert(payload.end(), encoded, encoded + size);
    av_free(encoded);
    return payload;
}

static void AppendSei(std::vector<std::uint8_t>& rbsp, const unsigned type, const std::vector<std::uint8_t>& payload)
{
    Require(payload.size() < 255U, "SEI payload fits one length byte");
    rbsp.push_back(static_cast<std::uint8_t>(type));
    rbsp.push_back(static_cast<std::uint8_t>(payload.size()));
    rbsp.insert(rbsp.end(), payload.begin(), payload.end());
}

[[nodiscard]] static std::vector<std::uint8_t> SeiNal(const bool mastering, const int average)
{
    std::vector<std::uint8_t> rbsp;
    if (mastering)
    {
        AppendSei(rbsp, 137U, MasteringPayload());
        AppendSei(rbsp, 144U, LightPayload());
    }
    if (average >= 0)
    {
        AppendSei(rbsp, 4U, Hdr10PlusPayload(average));
    }
    rbsp.push_back(0x80U);
    std::vector<std::uint8_t> nal{0x4eU, 0x01U};
    EscapeRbsp(rbsp, nal);
    return nal;
}

[[nodiscard]] static std::vector<std::uint8_t> LengthPrefixed(const std::vector<std::uint8_t>& nal)
{
    std::vector<std::uint8_t> packet;
    Put32(packet, static_cast<std::uint32_t>(nal.size()));
    packet.insert(packet.end(), nal.begin(), nal.end());
    return packet;
}

[[nodiscard]] static std::vector<std::uint8_t> AnnexB(const std::vector<std::uint8_t>& nal)
{
    std::vector<std::uint8_t> packet{0x00U, 0x00U, 0x00U, 0x01U};
    packet.insert(packet.end(), nal.begin(), nal.end());
    return packet;
}

using Nal = std::vector<std::uint8_t>;
using AccessUnit = std::vector<Nal>;

[[nodiscard]] static Nal Pack(const AccessUnit& nals, const bool lengthPrefixed)
{
    Nal packet;
    for (const auto& nal : nals)
    {
        const auto part{lengthPrefixed ? LengthPrefixed(nal) : AnnexB(nal)};
        packet.insert(packet.end(), part.begin(), part.end());
    }
    return packet;
}

// Profile 5 RPU in an HEVC type-62 NAL. The sample body starts at 0x19.
static constexpr auto Profile5{std::to_array<std::uint8_t>({
    0x7c, 0x01, 0x19, 0x08, 0x09, 0x00, 0x40, 0x61, 0xb6, 0x50, 0x6f, 0x00, 0x3f, 0xf8, 0x01, 0xff, 0xc0, 0x0f, 0xff,
    0xd0, 0x00, 0x00, 0x10, 0x00, 0x00, 0x1b, 0x00, 0x00, 0x03, 0x02, 0x00, 0x00, 0x03, 0x03, 0x60, 0x00, 0x00, 0x40,
    0x00, 0x00, 0x68, 0x80, 0x00, 0x0c, 0x7c, 0x1a, 0x44, 0x80, 0x03, 0xf1, 0x6c, 0x11, 0x0c, 0x80, 0x00, 0x04, 0x2f,
    0xa9, 0x5c, 0x00, 0x00, 0x03, 0x00, 0x00, 0x20, 0x00, 0x00, 0x03, 0x00, 0x20, 0x00, 0x00, 0x03, 0x01, 0x0a, 0xe7,
    0xfa, 0x8f, 0xfa, 0x8f, 0xfa, 0x8d, 0x0a, 0xe7, 0xfa, 0x8f, 0xfa, 0x8f, 0xfa, 0x8d, 0x0a, 0xe7, 0xff, 0xfc, 0x00,
    0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x01, 0x90, 0x81, 0xf7, 0x38, 0x05, 0x46, 0x30, 0x08, 0x01,
    0x69, 0xb9, 0x99, 0x80, 0xc0, 0x28, 0x21, 0x80, 0x08, 0x00, 0x80, 0x05, 0xb6, 0x85, 0x41, 0x00, 0x02, 0x02, 0x00,
    0x00, 0x03, 0x00, 0x08, 0x05, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x12, 0x0c, 0x1f, 0x40,
    0x00, 0x64, 0x00, 0x00, 0x03, 0x00, 0x00, 0x7b, 0x68, 0xc4, 0x84, 0x80,
})};

// Profile 8 RPU in an HEVC type-62 NAL. The sample body starts at 0x19.
static constexpr auto Profile8{std::to_array<std::uint8_t>({
    0x7c, 0x01, 0x19, 0x08, 0x09, 0x08, 0x40, 0x61, 0x36, 0x50, 0x6f, 0x00, 0x3f, 0xf8, 0x01, 0xff, 0xc0, 0x0f, 0xff,
    0xd0, 0x00, 0x00, 0x08, 0x00, 0x00, 0x06, 0x80, 0x00, 0x00, 0x40, 0x00, 0x00, 0x34, 0x00, 0x00, 0x03, 0x02, 0x00,
    0x00, 0x03, 0x01, 0xa2, 0x56, 0x60, 0x00, 0x03, 0x5e, 0xa2, 0x56, 0x6f, 0x9f, 0xce, 0xb1, 0xc2, 0x56, 0x64, 0x4c,
    0xa0, 0x00, 0x00, 0x10, 0x00, 0x00, 0x03, 0x00, 0x80, 0x00, 0x00, 0x03, 0x00, 0x80, 0x00, 0x00, 0x03, 0x01, 0xc3,
    0x62, 0x24, 0x30, 0x18, 0x60, 0xa5, 0xe3, 0x08, 0xe0, 0x51, 0x40, 0x00, 0x00, 0x1a, 0x63, 0xe5, 0xaf, 0xff, 0xf0,
    0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x06, 0x02, 0x07, 0xdc, 0xe0, 0x15, 0x18, 0x30, 0x08,
    0x01, 0x69, 0xb9, 0x99, 0x80, 0xc0, 0x28, 0x21, 0x80, 0x08, 0x00, 0x80, 0x05, 0xb6, 0x85, 0x41, 0x00, 0x02, 0x02,
    0x00, 0x00, 0x03, 0x00, 0x08, 0x05, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x12, 0x0c, 0x1f,
    0x40, 0x00, 0x64, 0x00, 0x00, 0x03, 0x00, 0x00, 0xd2, 0xd3, 0xf7, 0x22, 0x80,
})};

[[nodiscard]] static AccessUnit SliceOnly()
{
    return {{0x02U, 0x01U, 0x00U}};
}

static void PutId(std::vector<std::uint8_t>& out, const std::initializer_list<std::uint8_t> id)
{
    out.insert(out.end(), id);
}

static void PutSize(std::vector<std::uint8_t>& out, const std::uint64_t size)
{
    out.push_back(0x01U);
    for (int shift{48}; shift >= 0; shift -= 8)
    {
        out.push_back(static_cast<std::uint8_t>(size >> shift));
    }
}

static void PutElement(std::vector<std::uint8_t>& out,
                       const std::initializer_list<std::uint8_t> id,
                       const std::vector<std::uint8_t>& payload)
{
    PutId(out, id);
    PutSize(out, payload.size());
    out.insert(out.end(), payload.begin(), payload.end());
}

static void
WriteHevc(const std::filesystem::path& path, const bool lengthPrefixed, const std::vector<AccessUnit>& packets)
{
    std::vector<std::uint8_t> ebml;
    PutElement(ebml, {0x42U, 0x86U}, {0x01U});
    PutElement(ebml, {0x42U, 0xF7U}, {0x01U});
    PutElement(ebml, {0x42U, 0xF2U}, {0x04U});
    PutElement(ebml, {0x42U, 0xF3U}, {0x08U});
    PutElement(ebml, {0x42U, 0x82U}, {'m', 'a', 't', 'r', 'o', 's', 'k', 'a'});
    PutElement(ebml, {0x42U, 0x87U}, {0x04U});
    PutElement(ebml, {0x42U, 0x85U}, {0x02U});

    std::vector<std::uint8_t> info;
    PutElement(info, {0x2AU, 0xD7U, 0xB1U}, {0x0FU, 0x42U, 0x40U});

    std::vector<std::uint8_t> video;
    PutElement(video, {0xB0U}, {0x40U});
    PutElement(video, {0xBAU}, {0x40U});

    std::vector<std::uint8_t> track;
    PutElement(track, {0xD7U}, {0x01U});
    PutElement(track, {0x73U, 0xC5U}, {0x01U});
    PutElement(track, {0x83U}, {0x01U});
    PutElement(track, {0x86U}, {'V', '_', 'M', 'P', 'E', 'G', 'H', '/', 'I', 'S', 'O', '/', 'H', 'E', 'V', 'C'});
    PutElement(track, {0xE0U}, video);
    if (lengthPrefixed)
    {
        std::vector<std::uint8_t> hvcc(23U);
        hvcc[0] = 1U;
        hvcc[21] = 3U;
        PutElement(track, {0x63U, 0xA2U}, hvcc);
    }
    std::vector<std::uint8_t> tracks;
    PutElement(tracks, {0xAEU}, track);

    std::vector<std::uint8_t> cluster;
    PutElement(cluster, {0xE7U}, {0x00U});
    for (std::size_t i{0U}; i < packets.size(); ++i)
    {
        const auto bytes{Pack(packets[i], lengthPrefixed)};
        const unsigned stamp{static_cast<unsigned>(i) * 40U};
        std::vector<std::uint8_t> block{
            0x81U, static_cast<std::uint8_t>(stamp >> 8U), static_cast<std::uint8_t>(stamp), 0x80U};
        block.insert(block.end(), bytes.begin(), bytes.end());
        PutElement(cluster, {0xA3U}, block);
    }

    std::vector<std::uint8_t> segment;
    PutElement(segment, {0x15U, 0x49U, 0xA9U, 0x66U}, info);
    PutElement(segment, {0x16U, 0x54U, 0xAEU, 0x6BU}, tracks);
    PutElement(segment, {0x1FU, 0x43U, 0xB6U, 0x75U}, cluster);

    std::vector<std::uint8_t> file;
    PutElement(file, {0x1AU, 0x45U, 0xDFU, 0xA3U}, ebml);
    PutId(file, {0x18U, 0x53U, 0x80U, 0x67U});
    file.insert(file.end(), {0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU});
    file.insert(file.end(), segment.begin(), segment.end());

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    Require(static_cast<bool>(output), "matroska file");
    output.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    Require(static_cast<bool>(output), "matroska bytes");
}

[[nodiscard]] static const AVDynamicHDRPlus* Plus(const AVFrame* const frame)
{
    Require(frame != nullptr, "HDR10+ carrier");
    const AVFrameSideData* const side{av_frame_get_side_data(frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS)};
    Require((side != nullptr) && (side->data != nullptr), "HDR10+ side data");
    return reinterpret_cast<const AVDynamicHDRPlus*>(side->data);
}

static void CheckStatic(const StaticHdr& hdr)
{
    Require(hdr.mastering && hdr.light, "mastering and light found");
    Require(std::fabs(hdr.hdr.max_luma - 1000.f) < 0.01f, "mastering peak 1000 nits");
    Require(std::fabs(hdr.hdr.min_luma - 0.005f) < 0.0001f, "mastering floor 0.005 nits");
    Require(std::fabs(hdr.hdr.max_cll - 1000.f) < 0.01f, "MaxCLL 1000");
    Require(std::fabs(hdr.hdr.max_fall - 400.f) < 0.01f, "MaxFALL 400");
    Require(std::fabs(hdr.hdr.prim.green.x - 0.17f) < 0.0001f, "green primary");
    Require(std::fabs(hdr.hdr.prim.red.x - 0.708f) < 0.0001f, "red primary");
}

// MPEG-2 CRC-32 used by PAT and PMT sections.
[[nodiscard]] static std::uint32_t Crc32(const std::uint8_t* const data, const std::size_t size)
{
    std::uint32_t crc{0xFFFFFFFFU};
    for (std::size_t i{0U}; i < size; ++i)
    {
        crc ^= static_cast<std::uint32_t>(data[i]) << 24U;
        for (int bit{0}; bit < 8; ++bit)
        {
            crc = ((crc & 0x80000000U) != 0U) ? ((crc << 1U) ^ 0x04C11DB7U) : (crc << 1U);
        }
    }
    return crc;
}

static void PutTs(std::vector<std::uint8_t>& file,
                  const unsigned pid,
                  std::uint8_t& counter,
                  const std::vector<std::uint8_t>& payload)
{
    std::size_t at{0U};
    bool start{true};
    while ((at < payload.size()) || start)
    {
        std::vector<std::uint8_t> packet(188U, 0xFFU);
        packet[0] = 0x47U;
        packet[1] = static_cast<std::uint8_t>((start ? 0x40U : 0x00U) | ((pid >> 8U) & 0x1FU));
        packet[2] = static_cast<std::uint8_t>(pid);
        const std::size_t left{payload.size() - at};
        if (left < 184U)
        {
            packet[3] = static_cast<std::uint8_t>(0x30U | (counter & 0x0FU));
            const std::size_t stuffing{184U - left};
            packet[4] = static_cast<std::uint8_t>(stuffing - 1U);
            if (stuffing > 1U)
            {
                packet[5] = 0x00U;
            }
            std::copy(payload.begin() + static_cast<std::ptrdiff_t>(at),
                      payload.end(),
                      packet.begin() + 4U + static_cast<std::ptrdiff_t>(stuffing));
            at = payload.size();
        }
        else
        {
            packet[3] = static_cast<std::uint8_t>(0x10U | (counter & 0x0FU));
            std::copy(payload.begin() + static_cast<std::ptrdiff_t>(at),
                      payload.begin() + static_cast<std::ptrdiff_t>(at + 184U),
                      packet.begin() + 4U);
            at += 184U;
        }
        counter = static_cast<std::uint8_t>(counter + 1U);
        file.insert(file.end(), packet.begin(), packet.end());
        start = false;
        if (payload.empty())
        {
            break;
        }
    }
}

[[nodiscard]] static std::vector<std::uint8_t> Section(std::vector<std::uint8_t> body)
{
    const std::uint32_t crc{Crc32(body.data(), body.size())};
    body.push_back(static_cast<std::uint8_t>(crc >> 24U));
    body.push_back(static_cast<std::uint8_t>(crc >> 16U));
    body.push_back(static_cast<std::uint8_t>(crc >> 8U));
    body.push_back(static_cast<std::uint8_t>(crc));
    std::vector<std::uint8_t> payload{0x00U};
    payload.insert(payload.end(), body.begin(), body.end());
    return payload;
}

static void PutPes(std::vector<std::uint8_t>& file,
                   const unsigned pid,
                   std::uint8_t& counter,
                   const unsigned pts,
                   const std::vector<std::uint8_t>& annex)
{
    std::vector<std::uint8_t> payload{0x00U, 0x00U, 0x01U, 0xE0U, 0x00U, 0x00U, 0x80U, 0x80U, 0x05U};
    payload.push_back(static_cast<std::uint8_t>(0x21U | ((pts >> 29U) & 0x0EU)));
    payload.push_back(static_cast<std::uint8_t>(pts >> 22U));
    payload.push_back(static_cast<std::uint8_t>(0x01U | ((pts >> 14U) & 0xFEU)));
    payload.push_back(static_cast<std::uint8_t>(pts >> 7U));
    payload.push_back(static_cast<std::uint8_t>(0x01U | ((pts << 1U) & 0xFEU)));
    payload.insert(payload.end(), annex.begin(), annex.end());
    PutTs(file, pid, counter, payload);
}

// Dummy HEVC headers make the MPEG-TS demuxer name the stream HEVC. The
// metadata reader then inspects the stream because a transport stream has no
// HVCC length size.
static void WriteHevcTs(const std::filesystem::path& path, const std::vector<AccessUnit>& pictures)
{
    static constexpr auto Headers{std::to_array<std::uint8_t>(
        {0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0c, 0x01, 0xff, 0xff, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0x90,
         0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x78, 0x99, 0x98, 0x09, 0x00, 0x00, 0x00, 0x01, 0x42, 0x01,
         0x01, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0x90, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x78, 0xa0,
         0x03, 0xc0, 0x80, 0x10, 0xe5, 0x96, 0x56, 0x69, 0x24, 0xca, 0xe0, 0x10, 0x00, 0x00, 0x03, 0x00, 0x10,
         0x00, 0x00, 0x03, 0x01, 0xe0, 0x80, 0x00, 0x00, 0x00, 0x01, 0x44, 0x01, 0xc1, 0x72, 0xb4, 0x62, 0x40})};

    std::vector<std::uint8_t> file;
    std::uint8_t patCount{0U}, pmtCount{0U}, videoCount{0U};
    PutTs(file,
          0U,
          patCount,
          Section({0x00U, 0xB0U, 0x0DU, 0x00U, 0x01U, 0xC1U, 0x00U, 0x00U, 0x00U, 0x01U, 0xF0U, 0x00U}));
    PutTs(file,
          0x1000U,
          pmtCount,
          Section({0x02U,
                   0xB0U,
                   0x12U,
                   0x00U,
                   0x01U,
                   0xC1U,
                   0x00U,
                   0x00U,
                   0xE1U,
                   0x00U,
                   0xF0U,
                   0x00U,
                   0x24U,
                   0xE1U,
                   0x00U,
                   0xF0U,
                   0x00U}));
    for (std::size_t i{0U}; i < pictures.size(); ++i)
    {
        std::vector<std::uint8_t> annex(Headers.begin(), Headers.end());
        const auto packed{Pack(pictures[i], false)};
        annex.insert(annex.end(), packed.begin(), packed.end());
        PutPes(file, 0x0100U, videoCount, static_cast<unsigned>(i) * 3600U, annex);
    }
    // One more access unit so the demuxer flushes the last picture.
    if (!pictures.empty())
    {
        std::vector<std::uint8_t> annex(Headers.begin(), Headers.end());
        const auto packed{Pack(pictures.back(), false)};
        annex.insert(annex.end(), packed.begin(), packed.end());
        PutPes(file, 0x0100U, videoCount, static_cast<unsigned>(pictures.size()) * 3600U, annex);
    }

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    Require(static_cast<bool>(output), "transport stream file");
    output.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    Require(static_cast<bool>(output), "transport stream bytes");
}

int main()
{
    const auto root{std::filesystem::temp_directory_path() /
                    ("FrankyBaseLayerSei_" + std::to_string(::GetCurrentProcessId()))};
    std::filesystem::create_directories(root);
    const std::vector<AccessUnit> pictures{{SeiNal(true, 5)}, {SeiNal(false, 10)}};

    const auto lengthPath{root / L"length.mkv"};
    WriteHevc(lengthPath, true, pictures);
    const auto lengthUtf8{lengthPath.u8string()};
    {
        BaseLayerMetadataReader reader(reinterpret_cast<const char*>(lengthUtf8.c_str()), nullptr);
        auto first{reader.ForTime(0)};
        const auto* const firstPlus{Plus(first.hdr10Plus)};
        Require((firstPlus->itu_t_t35_country_code == 0xb5) && (firstPlus->num_windows == 1U) &&
                    (std::abs(av_q2d(firstPlus->params[0].average_maxrgb) - 0.05) < 0.0001),
                "first picture HDR10+");
        CheckStatic(reader.StreamStaticHdr());
        av_frame_free(&first.dovi);
        av_frame_free(&first.hdr10Plus);

        auto second{reader.ForTime(400000)};
        const auto* const secondPlus{Plus(second.hdr10Plus)};
        Require(std::abs(av_q2d(secondPlus->params[0].average_maxrgb) - 0.10) < 0.0001, "second picture HDR10+");
        av_frame_free(&second.dovi);
        av_frame_free(&second.hdr10Plus);

        auto again{reader.ForTime(0)};
        const auto* const againPlus{Plus(again.hdr10Plus)};
        Require(std::abs(av_q2d(againPlus->params[0].average_maxrgb) - 0.05) < 0.0001,
                "a backward request returns the first picture HDR10+");
        av_frame_free(&again.dovi);
        av_frame_free(&again.hdr10Plus);

        auto later{reader.ForTime(400000)};
        av_frame_free(&later.dovi);
        av_frame_free(&later.hdr10Plus);
        auto matched{reader.ForTime(409000)};
        av_frame_free(&matched.dovi);
        av_frame_free(&matched.hdr10Plus);
        auto past{reader.ForTime(411000)};
        Require(!past.hdr10Plus, "a time past the match window has no HDR10+");
        av_frame_free(&past.dovi);
        av_frame_free(&past.hdr10Plus);

        reader.Invalidate();
        auto flushed{reader.ForTime(405000)};
        const auto* const flushedPlus{Plus(flushed.hdr10Plus)};
        Require(std::abs(av_q2d(flushedPlus->params[0].average_maxrgb) - 0.10) < 0.0001,
                "invalidate repositions and returns the second picture HDR10+");
        av_frame_free(&flushed.dovi);
        av_frame_free(&flushed.hdr10Plus);
    }
    {
        BaseLayerMetadataReader exact(reinterpret_cast<const char*>(lengthUtf8.c_str()), nullptr);
        auto none{exact.ForTime(200000)};
        Require(!none.hdr10Plus, "a time between pictures has no exact HDR10+");
        av_frame_free(&none.dovi);
        av_frame_free(&none.hdr10Plus);

        BaseLayerMetadataReader held(reinterpret_cast<const char*>(lengthUtf8.c_str()), nullptr);
        auto previous{held.ForTime(200000, true)};
        const auto* const heldPlus{Plus(previous.hdr10Plus)};
        Require(std::abs(av_q2d(heldPlus->params[0].average_maxrgb) - 0.05) < 0.0001,
                "held HDR10+ stays until the next picture");
        av_frame_free(&previous.dovi);
        av_frame_free(&previous.hdr10Plus);
    }

    const auto annexPath{root / L"annex.mkv"};
    WriteHevc(annexPath, false, pictures);
    const auto annexUtf8{annexPath.u8string()};
    {
        BaseLayerMetadataReader reader(reinterpret_cast<const char*>(annexUtf8.c_str()), nullptr);
        auto picture{reader.ForTime(0)};
        const auto* const plus{Plus(picture.hdr10Plus)};
        Require(std::abs(av_q2d(plus->params[0].average_maxrgb) - 0.05) < 0.0001, "Annex B HDR10+");
        CheckStatic(reader.StreamStaticHdr());
        av_frame_free(&picture.dovi);
        av_frame_free(&picture.hdr10Plus);
    }

    const auto badPath{root / L"bad.mkv"};
    WriteHevc(badPath, true, {{Nal{0x4eU, 0x01U, 137U, 24U, 0x80U}}});
    const auto badUtf8{badPath.u8string()};
    {
        BaseLayerMetadataReader reader(reinterpret_cast<const char*>(badUtf8.c_str()), nullptr);
        auto picture{reader.ForTime(0)};
        Require(!picture.hdr10Plus && !reader.StreamStaticHdr().mastering, "truncated mastering SEI is ignored");
        av_frame_free(&picture.dovi);
        av_frame_free(&picture.hdr10Plus);
    }

    const auto rpuPath{root / L"rpu.mkv"};
    WriteHevc(rpuPath, true, {{Nal(Profile5.begin(), Profile5.end())}});
    const auto rpuUtf8{rpuPath.u8string()};
    {
        BaseLayerMetadataReader reader(reinterpret_cast<const char*>(rpuUtf8.c_str()), nullptr);
        auto picture{reader.ForTime(0)};
        Require(picture.dovi != nullptr, "Profile 5 RPU carrier");
        Require(av_frame_get_side_data(picture.dovi, AV_FRAME_DATA_DOVI_METADATA) != nullptr, "Profile 5 RPU metadata");
        Require(!picture.hdr10Plus, "an RPU picture has no HDR10+");
        av_frame_free(&picture.dovi);
        av_frame_free(&picture.hdr10Plus);
    }

    const auto rpu8Path{root / L"rpu8.mkv"};
    WriteHevc(rpu8Path, true, {{Nal(Profile8.begin(), Profile8.end())}});
    const auto rpu8Utf8{rpu8Path.u8string()};
    {
        BaseLayerMetadataReader reader(reinterpret_cast<const char*>(rpu8Utf8.c_str()), nullptr);
        auto picture{reader.ForTime(0)};
        Require(picture.dovi != nullptr, "Profile 8 RPU carrier");
        Require(av_frame_get_side_data(picture.dovi, AV_FRAME_DATA_DOVI_METADATA) != nullptr, "Profile 8 RPU metadata");
        Require(!picture.hdr10Plus, "a Profile 8 picture has no HDR10+");
        av_frame_free(&picture.dovi);
        av_frame_free(&picture.hdr10Plus);
    }

    const auto tsPath{root / L"hdr10plus.ts"};
    WriteHevcTs(tsPath, pictures);
    const auto tsUtf8{tsPath.u8string()};
    {
        BaseLayerMetadataReader reader(reinterpret_cast<const char*>(tsUtf8.c_str()), nullptr);
        auto picture{reader.ForTime(0)};
        const auto* const plus{Plus(picture.hdr10Plus)};
        Require(std::abs(av_q2d(plus->params[0].average_maxrgb) - 0.05) < 0.0001, "MPEG-TS HDR10+");
        CheckStatic(reader.StreamStaticHdr());
        av_frame_free(&picture.dovi);
        av_frame_free(&picture.hdr10Plus);
    }

    std::vector<AccessUnit> shortScan(47U, SliceOnly());
    const auto shortPath{root / L"short.mkv"};
    WriteHevc(shortPath, true, shortScan);
    const auto shortUtf8{shortPath.u8string()};
    {
        BaseLayerMetadataReader reader(reinterpret_cast<const char*>(shortUtf8.c_str()), nullptr);
        auto picture{reader.ForTime(18400000)};
        Require(!picture.dovi && !picture.hdr10Plus && !reader.Absent(), "47 empty pictures stay unmarked");
        av_frame_free(&picture.dovi);
        av_frame_free(&picture.hdr10Plus);
    }

    std::vector<AccessUnit> emptyScan(48U, SliceOnly());
    const auto emptyPath{root / L"empty.mkv"};
    WriteHevc(emptyPath, true, emptyScan);
    const auto emptyUtf8{emptyPath.u8string()};
    {
        BaseLayerMetadataReader reader(reinterpret_cast<const char*>(emptyUtf8.c_str()), nullptr);
        auto picture{reader.ForTime(18800000)};
        Require(!picture.dovi && !picture.hdr10Plus && reader.Absent(), "48 empty pictures mark the stream absent");
        av_frame_free(&picture.dovi);
        av_frame_free(&picture.hdr10Plus);
    }

    std::filesystem::remove_all(root);
    std::puts("PASS base-layer metadata: mastering, HDR10+, hold, backward seek, flush, Profile 5 RPU, Profile 8 RPU, "
              "MPEG-TS HDR10+, absent scan, truncated SEI");
    return 0;
}
