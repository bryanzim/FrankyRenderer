#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DolbyVision/Runtime.h"
#include "Renderer/Backend.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <map>
#include <thread>

int main()
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    try
    {
        DvGpu conversion(nullptr);
        PlaceboBackend backend;
        check(SUCCEEDED(backend.SetDevice(conversion.d3d->device)), "shared decoder device");
        RenderSettings settings;
        settings.peakDetect = settings.colorAdjustment = settings.autoHdr = false;
        settings.ditherMethod = 3;
        check(SUCCEEDED(backend.SetSettings(settings)), "settings");
        VideoFrame frame;
        frame.width = frame.height = 64;
        frame.stride = 64;
        frame.format = PixelFormat::NV12;
        frame.color = pl_color_space_bt709;
        std::vector<std::uint8_t> video(64U * 64U * 3U / 2U, 128U);
        for (int y{0}; y < 64; ++y)
        {
            for (int x{0}; x < 64; ++x)
            {
                video[y * 64 + x] = static_cast<std::uint8_t>(40U + (x >= 32 ? 45U : 0U) + (y >= 32 ? 95U : 0U));
            }
        }
        check(SUCCEEDED(backend.Upload(frame, video.data(), video.size())), "static test video");
        std::map<int, std::vector<std::uint8_t>> reference;
        for (const int size : {64, 72, 80, 88})
        {
            check(SUCCEEDED(backend.RenderOffscreen(size, size, reference[size])), "baseline resized image");
        }
        const std::vector<std::uint16_t> data(64U * 64U * 3U / 2U, 512U << 6U);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = 64;
        desc.ArraySize = desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_P010;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_DECODER | D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{data.data(), 128U, 0U};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        check(SUCCEEDED(conversion.d3d->device->CreateTexture2D(&desc, &init, &texture)), "conversion input");
        AVFrame input{};
        input.format = AV_PIX_FMT_D3D11;
        input.width = input.height = 64;
        input.data[0U] = reinterpret_cast<std::uint8_t*>(texture.Get());
        std::atomic<bool> stop{false}, failed{false};
        std::atomic<unsigned> work{0U};
        std::thread worker(
            [&]
            {
                try
                {
                    while (!stop)
                    {
                        std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 3U> planes{};
                        UploadDvPlanes(&input, conversion.splitShader.Get(), planes.data());
                        pl_gpu_finish(conversion.d3d->gpu);
                        ++work;
                    }
                }
                catch (...)
                {
                    failed = true;
                }
            });
        unsigned corrupt{0U};
        for (unsigned i{0U}; i < 600U; ++i)
        {
            const int size{static_cast<int>(64U + 8U * (i % 4U))};
            std::vector<std::uint8_t> pixels;
            if (FAILED(backend.RenderOffscreen(size, size, pixels)) || (pixels != reference[size]))
            {
                ++corrupt;
            }
        }
        stop = true;
        worker.join();
        std::printf("Concurrent DV conversion/redraw: conversions=%u corrupt=%u worker_failure=%d\n",
                    work.load(),
                    corrupt,
                    failed.load());
        check((work > 0U) && !failed && (corrupt == 0U), "concurrent resize/redraw pixel integrity");
        std::puts("PASS concurrent DV conversion and resized redraw preserve actual pixels");
        return 0;
    }
    catch (std::exception& e)
    {
        std::fprintf(stderr, "FAIL %s\n", e.what());
        return 1;
    }
}
