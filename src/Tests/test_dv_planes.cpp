#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "DolbyVision/Runtime.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

using Microsoft::WRL::ComPtr;

int main()
{
    try
    {
        DvGpu gpu(nullptr);
        ComPtr<ID3D11DeviceContext> context;
        gpu.d3d->device->GetImmediateContext(&context);
        for (const UINT flags : {static_cast<UINT>(D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_DECODER),
                                 static_cast<UINT>(D3D11_BIND_DECODER)})
        {
            constexpr UINT width{128U}, allocatedHeight{80U}, height{64U}, slice{2U};
            std::array<std::vector<std::uint16_t>, 3U> bytes{};
            std::array<D3D11_SUBRESOURCE_DATA, 3U> initial{};
            for (UINT layer{0U}; layer < 3U; ++layer)
            {
                bytes[layer].resize(width * allocatedHeight * 3U / 2U);
                for (UINT y{0U}; y < allocatedHeight; ++y)
                {
                    for (UINT x{0U}; x < width; ++x)
                    {
                        bytes[layer][y * width + x] =
                            static_cast<std::uint16_t>(((x + 2U * y + 17U * layer) % 1024U) << 6U);
                    }
                }
                for (UINT y{0U}; y < allocatedHeight / 2U; ++y)
                {
                    for (UINT x{0U}; x < width; x += 2U)
                    {
                        bytes[layer][width * allocatedHeight + y * width + x] =
                            static_cast<std::uint16_t>((123U + layer) << 6U);
                        bytes[layer][width * allocatedHeight + y * width + x + 1U] =
                            static_cast<std::uint16_t>((789U - layer) << 6U);
                    }
                }
                initial[layer] = {bytes[layer].data(), width * 2U, 0U};
            }
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = allocatedHeight;
            desc.MipLevels = 1;
            desc.ArraySize = 3;
            desc.Format = DXGI_FORMAT_P010;
            desc.SampleDesc.Count = 1;
            desc.BindFlags = flags;
            ComPtr<ID3D11Texture2D> texture;
            const auto created{gpu.d3d->device->CreateTexture2D(&desc, initial.data(), &texture)};
            if (FAILED(created))
            {
                std::printf("texture HRESULT=%08lx bind=%u\n", created, flags);
            }
            check(SUCCEEDED(created), "test decoder texture");
            AVFrame input{};
            input.format = AV_PIX_FMT_D3D11;
            input.width = width;
            input.height = height;
            input.data[0U] = reinterpret_cast<std::uint8_t*>(texture.Get());
            input.data[1U] = reinterpret_cast<std::uint8_t*>(static_cast<UINT_PTR>(slice));
            context->CSSetShader(gpu.splitShader.Get(), nullptr, 0);
            std::array<ComPtr<ID3D11Texture2D>, 3U> planes{};
            UploadDvPlanes(&input, gpu.splitShader.Get(), planes.data());
            pl_gpu_finish(gpu.d3d->gpu);
            ComPtr<ID3D11ComputeShader> restored;
            context->CSGetShader(&restored, nullptr, nullptr);
            check(restored.Get() == gpu.splitShader.Get(), "shared context bindings preserved");
            for (UINT p{0U}; p < 3U; ++p)
            {
                D3D11_TEXTURE2D_DESC shape{};
                planes[p]->GetDesc(&shape);
                shape.Usage = D3D11_USAGE_STAGING;
                shape.BindFlags = 0;
                shape.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                ComPtr<ID3D11Texture2D> readback;
                check(SUCCEEDED(gpu.d3d->device->CreateTexture2D(&shape, nullptr, &readback)), "plane readback");
                context->CopyResource(readback.Get(), planes[p].Get());
                D3D11_MAPPED_SUBRESOURCE mapped{};
                check(SUCCEEDED(context->Map(readback.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "map plane");
                bool correct{true};
                for (UINT y{0U}; y < shape.Height; ++y)
                {
                    const auto row{reinterpret_cast<const std::uint16_t*>(
                        static_cast<const std::uint8_t*>(mapped.pData) + y * mapped.RowPitch)};
                    for (UINT x{0U}; x < shape.Width; ++x)
                    {
                        const unsigned expected{p == 0U   ? (x + 2U * y + 17U * slice) % 1024U
                                                : p == 1U ? 123U + slice
                                                          : 789U - slice};
                        correct &= row[x] == expected;
                    }
                }
                context->Unmap(readback.Get(), 0);
                check(correct, "exact 10-bit plane values, array slice and padded surface");
            }
            std::printf("PASS DV GPU planes: bind=%u, slice=2, padded height, exact 10-bit Y/U/V, preserved context\n",
                        flags);
        }
        return 0;
    }
    catch (std::exception& error)
    {
        std::fprintf(stderr, "FAIL DV planes: %s\n", error.what());
        return 1;
    }
}
