// UHD Blu-ray Profile 7 layer PIDs: base 0x1011 and enhancement 0x1015.

#include "DolbyVision/EnhancementReader.h"

extern "C"
{
#include <libavcodec/codec_id.h>
#include <libavformat/avformat.h>
}

#include <cstdio>
#include <cstdlib>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

static void AddStream(AVFormatContext* const context, const int id, const AVCodecID codec)
{
    AVStream* const stream{avformat_new_stream(context, nullptr)};
    Require(stream != nullptr, "stream");
    stream->id = id;
    stream->codecpar->codec_id = codec;
}

int main()
{
    Require(BlurayLayers(nullptr) == std::pair{-1, -1}, "no context");

    AVInputFormat mpegts{};
    mpegts.name = "mpegts";
    AVInputFormat other{};
    other.name = "matroska";

    AVFormatContext* context{avformat_alloc_context()};
    Require(context != nullptr, "format context");
    context->iformat = &other;
    AddStream(context, 0x1011, AV_CODEC_ID_HEVC);
    AddStream(context, 0x1015, AV_CODEC_ID_HEVC);
    Require(BlurayLayers(context) == std::pair{-1, -1}, "only an MPEG-TS names the Blu-ray layers");
    avformat_free_context(context);

    context = avformat_alloc_context();
    Require(context != nullptr, "format context");
    context->iformat = &mpegts;
    AddStream(context, 0x1011, AV_CODEC_ID_HEVC);
    Require(BlurayLayers(context) == std::pair{-1, -1}, "base layer alone");
    AddStream(context, 0x1100, AV_CODEC_ID_HEVC);
    AddStream(context, 0x1015, AV_CODEC_ID_H264);
    Require(BlurayLayers(context) == std::pair{-1, -1}, "enhancement PID must be HEVC");
    AddStream(context, 0x1015, AV_CODEC_ID_HEVC);
    Require(BlurayLayers(context) == std::pair{0, 3}, "base and enhancement stream indices");
    avformat_free_context(context);

    std::puts("PASS Blu-ray layers: MPEG-TS PIDs 0x1011 and 0x1015, HEVC only");
    return 0;
}
