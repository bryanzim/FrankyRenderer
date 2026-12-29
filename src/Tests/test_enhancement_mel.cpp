// Profile 7 MEL pictures from a synthetic file, including a backward request, a separate enhancement track,
// a playlist clip switch, a Blu-ray MPEG-TS whose layers are PIDs 0x1011 and 0x1015, and a combined
// track whose RPU sits inside a type-63 enhancement wrapper.

#include "DolbyVision/BlurayPlaylist.h"

extern "C"
{
#include <libavutil/frame.h>
#include <libavutil/log.h>
}

#ifdef _WIN32
#include <Windows.h>
#endif

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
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

// MEL RPU body. The type-62 NAL is 7C 01 followed by this body.
static constexpr auto MelBody{std::to_array<std::uint8_t>({
    0x19, 0x08, 0x09, 0x08, 0x40, 0x61, 0x36, 0x50, 0xaf, 0x00, 0x3f, 0xf8, 0x01, 0xff, 0xc0, 0x0f, 0xfc, 0x00,
    0x1f, 0xff, 0xa0, 0x00, 0x00, 0x10, 0x00, 0x00, 0x0d, 0x00, 0x00, 0x03, 0x00, 0x80, 0x00, 0x00, 0x68, 0x00,
    0x00, 0x04, 0x00, 0x00, 0x03, 0x00, 0x00, 0x40, 0x00, 0x00, 0x20, 0x00, 0x00, 0x20, 0x00, 0x00, 0x03, 0x00,
    0x04, 0x00, 0x00, 0x03, 0x02, 0x00, 0x00, 0x03, 0x02, 0x00, 0x00, 0x03, 0x00, 0x00, 0x40, 0x00, 0x00, 0x20,
    0x00, 0x00, 0x20, 0x00, 0x00, 0x39, 0x2b, 0x30, 0x00, 0x01, 0xaf, 0x51, 0x2b, 0x37, 0xcf, 0xe7, 0x58, 0xe1,
    0x2b, 0x32, 0x26, 0x50, 0x00, 0x00, 0x08, 0x00, 0x00, 0x03, 0x00, 0x40, 0x00, 0x00, 0x03, 0x00, 0x40, 0x00,
    0x00, 0x03, 0x00, 0xe1, 0xb1, 0x12, 0x18, 0x0c, 0x30, 0x52, 0xf1, 0x84, 0x70, 0x28, 0xa0, 0x00, 0x00, 0x0d,
    0x31, 0xf2, 0xd7, 0xff, 0xf8, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x03, 0x01, 0x00,
    0x7c, 0x07, 0x0a, 0x8c, 0x30, 0x08, 0x00, 0x41, 0x0a, 0x9e, 0x00, 0xc0, 0x28, 0x21, 0x58, 0x58, 0x00, 0x4a,
    0xf8, 0x00, 0x6c, 0xb0, 0x00, 0x02, 0x02, 0x1a, 0x89, 0x59, 0x88, 0x05, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03,
    0x00, 0x00, 0x03, 0x00, 0x12, 0x0c, 0x07, 0xd0, 0x00, 0x02, 0x05, 0xd2, 0x00, 0x5e, 0x25, 0x8d, 0xd4, 0xa6,
    0x80})};

[[nodiscard]] static std::vector<std::uint8_t> MelTrack(const std::uint8_t number,
                                                       const std::uint8_t flags,
                                                       const std::uint8_t preferred)
{
    std::vector<std::uint8_t> video;
    PutElement(video, {0xB0U}, {0x40U});
    PutElement(video, {0xBAU}, {0x40U});

    std::vector<std::uint8_t> hvcc(23U);
    hvcc[0] = 1U;
    hvcc[21] = 3U;

    // dvcC: version 1.0, profile 7, level 6, compatibility 6. flags selects RPU and layers.
    std::vector<std::uint8_t> dv(24U);
    dv[0] = 1U;
    dv[2] = 14U;
    dv[3] = flags;
    dv[4] = 0x60U;
    std::vector<std::uint8_t> mapping;
    PutElement(mapping, {0x41U, 0xE7U}, {0x64U, 0x76U, 0x63U, 0x43U});
    PutElement(mapping, {0x41U, 0xEDU}, dv);

    std::vector<std::uint8_t> track;
    PutElement(track, {0xD7U}, {number});
    PutElement(track, {0x73U, 0xC5U}, {number});
    PutElement(track, {0x83U}, {0x01U});
    PutElement(track, {0x88U}, {preferred});
    PutElement(track, {0x86U}, {'V', '_', 'M', 'P', 'E', 'G', 'H', '/', 'I', 'S', 'O', '/', 'H', 'E', 'V', 'C'});
    PutElement(track, {0xE0U}, video);
    PutElement(track, {0x63U, 0xA2U}, hvcc);
    PutElement(track, {0x41U, 0xE4U}, mapping);
    return track;
}

[[nodiscard]] static std::vector<std::uint8_t> LengthPrefixed(const std::vector<std::uint8_t>& nal)
{
    std::vector<std::uint8_t> packet;
    Put32(packet, static_cast<std::uint32_t>(nal.size()));
    packet.insert(packet.end(), nal.begin(), nal.end());
    return packet;
}

static void PutBlock(std::vector<std::uint8_t>& cluster,
                     const std::uint8_t track,
                     const unsigned stamp,
                     const std::vector<std::uint8_t>& packet)
{
    std::vector<std::uint8_t> block{track,
                                    static_cast<std::uint8_t>(stamp >> 8U),
                                    static_cast<std::uint8_t>(stamp),
                                    0x80U};
    block.insert(block.end(), packet.begin(), packet.end());
    PutElement(cluster, {0xA3U}, block);
}

static void WriteMel(const std::filesystem::path& path,
                     const unsigned startMs,
                     const bool separateTrack = false,
                     const bool wrapped = false)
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

    std::vector<std::uint8_t> tracks;
    // flags 55: RPU, enhancement, and base. flags 54: RPU and enhancement only.
    PutElement(tracks, {0xAEU}, MelTrack(1U, 55U, 1U));
    if (separateTrack)
    {
        PutElement(tracks, {0xAEU}, MelTrack(2U, 54U, 0U));
    }

    std::vector<std::uint8_t> nal{0x7cU, 0x01U};
    nal.insert(nal.end(), MelBody.begin(), MelBody.end());
    // Type 63 is the unspecified NAL that carries an enhancement-layer unit.
    // The reader drops that two-byte header and keeps the unit inside.
    std::vector<std::uint8_t> wrapper{0x7EU, 0x01U};
    wrapper.insert(wrapper.end(), nal.begin(), nal.end());
    const auto rpu{LengthPrefixed(wrapped ? wrapper : nal)};
    const auto slice{LengthPrefixed({0x02U, 0x01U, 0x00U})};

    std::vector<std::uint8_t> clusterTime;
    if (startMs > 0xFFU)
    {
        Put16(clusterTime, startMs);
    }
    else
    {
        clusterTime.push_back(static_cast<std::uint8_t>(startMs));
    }
    std::vector<std::uint8_t> cluster;
    PutElement(cluster, {0xE7U}, clusterTime);
    for (unsigned i{0U}; i < 2U; ++i)
    {
        const unsigned stamp{i * 40U};
        if (separateTrack)
        {
            PutBlock(cluster, 0x81U, stamp, slice);
            PutBlock(cluster, 0x82U, stamp, rpu);
        }
        else
        {
            PutBlock(cluster, 0x81U, stamp, rpu);
        }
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

using PlaylistItem = std::pair<std::string, std::pair<std::uint32_t, std::uint32_t>>;

[[nodiscard]] static std::vector<std::uint8_t> Playlist(const std::vector<PlaylistItem>& items)
{
    std::vector<std::uint8_t> data{'M', 'P', 'L', 'S', '0', '2', '0', '0'};
    Put32(data, 20U);
    data.resize(20U);
    Put32(data, 0U);
    Put16(data, 0U);
    Put16(data, static_cast<unsigned>(items.size()));
    Put16(data, 0U);
    for (const auto& item : items)
    {
        Put16(data, 20U);
        for (std::size_t i{0U}; i < 5U; ++i)
        {
            data.push_back(static_cast<std::uint8_t>(item.first[i]));
        }
        data.resize(data.size() + 7U);
        Put32(data, item.second.first);
        Put32(data, item.second.second);
    }
    return data;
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

// UHD Blu-ray signals the layers by PID. Dummy HEVC headers and an IDR make the
// demuxer name both streams HEVC and mark each access unit as a keyframe.
static void WriteBlurayTs(const std::filesystem::path& path, const unsigned startPts)
{
    static constexpr auto Headers{std::to_array<std::uint8_t>(
        {0x00, 0x00, 0x00, 0x01, 0x40, 0x01, 0x0c, 0x01, 0xff, 0xff, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0x90,
         0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x78, 0x99, 0x98, 0x09, 0x00, 0x00, 0x00, 0x01, 0x42, 0x01,
         0x01, 0x01, 0x60, 0x00, 0x00, 0x03, 0x00, 0x90, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x78, 0xa0,
         0x03, 0xc0, 0x80, 0x10, 0xe5, 0x96, 0x56, 0x69, 0x24, 0xca, 0xe0, 0x10, 0x00, 0x00, 0x03, 0x00, 0x10,
         0x00, 0x00, 0x03, 0x01, 0xe0, 0x80, 0x00, 0x00, 0x00, 0x01, 0x44, 0x01, 0xc1, 0x72, 0xb4, 0x62, 0x40})};
    static constexpr auto Idr{std::to_array<std::uint8_t>(
        {0x00, 0x00, 0x00, 0x01, 0x26, 0x01, 0xaf, 0x00, 0x00, 0x03, 0x00, 0x00, 0x03, 0x00, 0x80})};

    std::vector<std::uint8_t> base(Headers.begin(), Headers.end());
    base.insert(base.end(), Idr.begin(), Idr.end());
    std::vector<std::uint8_t> enhancement{base};
    enhancement.insert(enhancement.end(), {0x00U, 0x00U, 0x00U, 0x01U, 0x7CU, 0x01U});
    enhancement.insert(enhancement.end(), MelBody.begin(), MelBody.end());

    std::vector<std::uint8_t> file;
    std::uint8_t patCount{0U}, pmtCount{0U}, baseCount{0U}, enhancementCount{0U};
    PutTs(file, 0U, patCount, Section({0x00U, 0xB0U, 0x0DU, 0x00U, 0x01U, 0xC1U, 0x00U, 0x00U, 0x00U, 0x01U, 0xF0U, 0x00U}));
    PutTs(file,
          0x1000U,
          pmtCount,
          Section({0x02U, 0xB0U, 0x17U, 0x00U, 0x01U, 0xC1U, 0x00U, 0x00U, 0xE0U, 0x00U, 0xF0U, 0x00U, 0x24U, 0xF0U,
                   0x11U, 0xF0U, 0x00U, 0x24U, 0xF0U, 0x15U, 0xF0U, 0x00U}));
    // Two pictures, then one more access unit so the demuxer flushes the second.
    for (unsigned i{0U}; i < 3U; ++i)
    {
        const unsigned pts{startPts + (i * 3600U)};
        PutPes(file, 0x1011U, baseCount, pts, base);
        PutPes(file, 0x1015U, enhancementCount, pts, enhancement);
    }

    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    Require(static_cast<bool>(output), "transport stream file");
    output.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    Require(static_cast<bool>(output), "transport stream bytes");
}

static void WriteBytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& data)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    Require(static_cast<bool>(file), "playlist file");
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    Require(static_cast<bool>(file), "playlist bytes");
}

[[nodiscard]] static bool HasDovi(const AVFrame* const frame)
{
    return (frame != nullptr) && (av_frame_get_side_data(frame, AV_FRAME_DATA_DOVI_METADATA) != nullptr);
}

static void ExpectMel(AVFrame*& frame, const char* const message)
{
    Require(HasDovi(frame), message);
    av_frame_free(&frame);
}

int main()
{
    av_log_set_level(AV_LOG_ERROR);
    const auto root{std::filesystem::temp_directory_path() /
                    ("FrankyEnhancementMel_" + std::to_string(::GetCurrentProcessId()))};
    std::filesystem::create_directories(root);
    const auto film{root / L"mel.mkv"};
    WriteMel(film, 0U);
    const auto filmUtf8{film.u8string()};
    try
    {
        EnhancementReader reader(reinterpret_cast<const char*>(filmUtf8.c_str()), nullptr);
        AVFrame* first{reader.ForTime(0)};
        ExpectMel(first, "first MEL picture");
        Require(reader.MetadataOnly(), "MEL stays on the metadata path");

        AVFrame* second{reader.ForTime(400000)};
        ExpectMel(second, "second MEL picture");

        AVFrame* again{reader.ForTime(0)};
        ExpectMel(again, "a backward request returns the first MEL picture");
    }
    catch (const std::exception& error)
    {
        std::printf("FAIL enhancement reader: %s\n", error.what());
        std::filesystem::remove_all(root);
        return 1;
    }

    const auto layers{root / L"layers.mkv"};
    WriteMel(layers, 0U, true);
    const auto layersUtf8{layers.u8string()};
    try
    {
        EnhancementReader reader(reinterpret_cast<const char*>(layersUtf8.c_str()), nullptr);
        AVFrame* picture{reader.ForTime(0)};
        ExpectMel(picture, "separate enhancement track MEL picture");
        Require(reader.MetadataOnly(), "a separate MEL track stays on the metadata path");
    }
    catch (const std::exception& error)
    {
        std::printf("FAIL separate enhancement track: %s\n", error.what());
        std::filesystem::remove_all(root);
        return 1;
    }

    const auto playlistDir{root / L"BDMV" / L"PLAYLIST"};
    const auto streamDir{root / L"BDMV" / L"STREAM"};
    std::filesystem::create_directories(playlistDir);
    std::filesystem::create_directories(streamDir);
    WriteMel(streamDir / L"00001.m2ts", 0U);
    WriteMel(streamDir / L"00002.m2ts", 2000U);
    const auto playlist{playlistDir / L"00001.mpls"};
    WriteBytes(playlist, Playlist({{"00001", {0U, 45000U}}, {"00002", {90000U, 180000U}}}));
    try
    {
        TitleEnhancementReader title(playlist.wstring(), nullptr, nullptr);
        AVFrame* opening{title.ForTime(0)};
        ExpectMel(opening, "playlist opens the first clip");

        AVFrame* next{title.ForTime(10000000)};
        ExpectMel(next, "playlist switches to the second clip");

        AVFrame* back{title.ForTime(0)};
        ExpectMel(back, "playlist returns to the first clip");
    }
    catch (const std::exception& error)
    {
        std::printf("FAIL title enhancement reader: %s\n", error.what());
        std::filesystem::remove_all(root);
        return 1;
    }

    const auto transport{root / L"bluray.m2ts"};
    WriteBlurayTs(transport, 0U);
    const auto transportUtf8{transport.u8string()};
    try
    {
        EnhancementReader reader(reinterpret_cast<const char*>(transportUtf8.c_str()), nullptr);
        AVFrame* first{reader.ForTime(0)};
        ExpectMel(first, "Blu-ray PID MEL picture");
        Require(reader.MetadataOnly(), "a Blu-ray MEL clip stays on the metadata path");

        AVFrame* second{reader.ForTime(400000)};
        ExpectMel(second, "second Blu-ray PID MEL picture");

        AVFrame* again{reader.ForTime(0)};
        ExpectMel(again, "a backward request returns the first Blu-ray MEL picture");
    }
    catch (const std::exception& error)
    {
        std::printf("FAIL Blu-ray enhancement reader: %s\n", error.what());
        std::filesystem::remove_all(root);
        return 1;
    }

    const auto discDir{root / L"disc" / L"BDMV" / L"PLAYLIST"};
    const auto discStream{root / L"disc" / L"BDMV" / L"STREAM"};
    std::filesystem::create_directories(discDir);
    std::filesystem::create_directories(discStream);
    WriteBlurayTs(discStream / L"00001.m2ts", 0U);
    // The second clip's IN time is 2 s, so its pictures start at that timestamp.
    WriteBlurayTs(discStream / L"00002.m2ts", 180000U);
    const auto discPlaylist{discDir / L"00001.mpls"};
    WriteBytes(discPlaylist, Playlist({{"00001", {0U, 45000U}}, {"00002", {90000U, 180000U}}}));
    try
    {
        TitleEnhancementReader title(discPlaylist.wstring(), nullptr, nullptr);
        AVFrame* opening{title.ForTime(0)};
        ExpectMel(opening, "Blu-ray playlist opens the first transport-stream clip");

        AVFrame* next{title.ForTime(10000000)};
        ExpectMel(next, "Blu-ray playlist switches to the second transport-stream clip");

        AVFrame* back{title.ForTime(0)};
        ExpectMel(back, "Blu-ray playlist returns to the first transport-stream clip");
    }
    catch (const std::exception& error)
    {
        std::printf("FAIL Blu-ray title enhancement reader: %s\n", error.what());
        std::filesystem::remove_all(root);
        return 1;
    }

    const auto wrapped{root / L"wrapped.mkv"};
    WriteMel(wrapped, 0U, false, true);
    const auto wrappedUtf8{wrapped.u8string()};
    try
    {
        EnhancementReader reader(reinterpret_cast<const char*>(wrappedUtf8.c_str()), nullptr);
        AVFrame* picture{reader.ForTime(0)};
        ExpectMel(picture, "type-63 wrapper MEL picture");
        Require(reader.MetadataOnly(), "a wrapped MEL picture stays on the metadata path");
    }
    catch (const std::exception& error)
    {
        std::printf("FAIL type-63 enhancement wrapper: %s\n", error.what());
        std::filesystem::remove_all(root);
        return 1;
    }

    std::filesystem::remove_all(root);
    std::puts("PASS enhancement MEL: picture match, backward seek, separate track, playlist clip switch, "
              "Blu-ray PIDs, type-63 wrapper");
    return 0;
}
