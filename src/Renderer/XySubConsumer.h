#pragma once
// Subtitle consumer side of SubRenderIntf.h (XySubFilter and other subtitle
// renderers). The provider renders premultiplied RGBA bitmaps for the video
// output rectangle; they are drawn into the renderer's display-sized overlay,
// so text subtitles stay sharp at display resolution.

#include "build/OverlayPS.h"
#include "build/OverlayVS.h"

#ifdef _WIN32
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#endif

#include "DirectShow/Include/SubRenderIntf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <map>
#include <mutex>
#include <string>

class XySubBridge
{
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

  public:
    struct Info
    {
        SIZE original{}, arAdjusted{}, display{};
        RECT video{};
        REFERENCE_TIME frameDuration{0};
    };

    explicit XySubBridge() : delivered{::CreateEventW(nullptr, FALSE, FALSE, nullptr)} {}

    ~XySubBridge()
    {
        if (delivered)
        {
            ::CloseHandle(delivered);
        }
    }

    void Connect(ISubRenderProvider* const next)
    {
        std::lock_guard guard(lock);
        provider = next;
        frame.Reset();
    }

    // Returns the provider so the caller releases it outside any lock.
    [[nodiscard]] ComPtr<ISubRenderProvider> Disconnect()
    {
        std::lock_guard guard(lock);
        frame.Reset();
        return std::move(provider);
    }

    [[nodiscard]] bool Connected()
    {
        std::lock_guard guard(lock);
        return !!provider;
    }

    void Deliver(const REFERENCE_TIME start, const LPVOID context, ISubRenderFrame* const next)
    {
        const auto id{static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(context))};
        {
            std::lock_guard guard(lock);
            // Frames arrive in request order; an older one never replaces a newer.
            if (id < frameRequest)
            {
                return;
            }
            frame = next;
            frameRequest = id;
            frameStart = start;
        }
        ::SetEvent(delivered);
    }

    void Clear()
    {
        std::lock_guard guard(lock);
        frame.Reset();
    }

    void Update(const Info& next)
    {
        std::lock_guard guard(lock);
        info = next;
    }

    [[nodiscard]] Info Current()
    {
        std::lock_guard guard(lock);
        return info;
    }

    // Draws the subtitles for one presented picture into the bound overlay
    // target. "inverted" is the host callback's inverted-alpha target.
    [[nodiscard]] HRESULT Paint(ID3D11Device* const device,
                                ID3D11DeviceContext* const context,
                                const int width,
                                const int height,
                                const RECT& video,
                                const REFERENCE_TIME start,
                                const REFERENCE_TIME stop,
                                const bool inverted)
    {
        ComPtr<ISubRenderProvider> source;
        std::uint64_t id{0U};
        {
            std::lock_guard guard(lock);
            info.video = video;
            info.display = {width, height};
            source = provider;
            id = ++requested;
        }
        if (!source)
        {
            return S_FALSE;
        }
        // XySubFilter delivers inside RequestFrame; other providers may deliver
        // from their own thread, so wait briefly and fall back to the last frame.
        if (FAILED(source->RequestFrame(start, stop, reinterpret_cast<LPVOID>(static_cast<std::uintptr_t>(id)))))
        {
            return S_FALSE;
        }
        ComPtr<ISubRenderFrame> current;
        const ULONGLONG deadline{::GetTickCount64() + 40U};
        for (;;)
        {
            {
                std::lock_guard guard(lock);
                // A late frame is only reused for the same moment, never across a seek.
                if ((frameRequest >= id) || (::GetTickCount64() >= deadline))
                {
                    if ((frameRequest >= id) || (std::llabs(frameStart - start) < 5000000U))
                    {
                        current = frame;
                    }
                    break;
                }
            }
            ::WaitForSingleObject(delivered, static_cast<DWORD>(deadline - std::min(deadline, ::GetTickCount64())));
        }
        if (!current)
        {
            return S_FALSE;
        }
        const HRESULT hr{Prepare(device)};
        if (FAILED(hr))
        {
            return hr;
        }
        return Draw(context, current.Get(), width, height, video, inverted);
    }

    // ISubRenderOptions fields the consumer answers; others are E_INVALIDARG.
    [[nodiscard]] static HRESULT Get(const LPCSTR field, int* value)
    {
        if (!field || !value)
        {
            return E_POINTER;
        }
        if (::_stricmp(field, "supportedLevels"))
        {
            return E_INVALIDARG;
        }
        *value = 0U; // PC levels only
        return S_OK;
    }

    [[nodiscard]] HRESULT Get(const LPCSTR field, SIZE* value)
    {
        if (!field || !value)
        {
            return E_POINTER;
        }
        const auto i{Current()};
        if (!::_stricmp(field, "originalVideoSize"))
        {
            *value = i.original;
        }
        else if (!::_stricmp(field, "arAdjustedVideoSize"))
        {
            *value = i.arAdjusted;
        }
        else if (!::_stricmp(field, "displayModeSize"))
        {
            *value = i.display;
        }
        else
        {
            return E_INVALIDARG;
        }
        return S_OK;
    }

    [[nodiscard]] HRESULT Get(const LPCSTR field, RECT* value)
    {
        if (!field || !value)
        {
            return E_POINTER;
        }
        const auto i{Current()};
        if (!::_stricmp(field, "videoOutputRect") || !::_stricmp(field, "subtitleTargetRect") ||
            !::_stricmp(field, "croppedVideoOutputRect"))
        {
            *value = i.video;
        }
        else if (!::_stricmp(field, "fullscreenRect"))
        {
            *value = {0, 0, i.display.cx, i.display.cy};
        }
        else
        {
            return E_INVALIDARG;
        }
        return S_OK;
    }

    [[nodiscard]] HRESULT Get(const LPCSTR field, ULONGLONG* value)
    {
        if (!field || !value)
        {
            return E_POINTER;
        }
        if (::_stricmp(field, "frameRate"))
        {
            return E_INVALIDARG;
        }
        *value = static_cast<ULONGLONG>(std::max<REFERENCE_TIME>(0U, Current().frameDuration));
        return S_OK;
    }

    [[nodiscard]] HRESULT Get(const LPCSTR field, double* value)
    {
        if (!field || !value)
        {
            return E_POINTER;
        }
        if (::_stricmp(field, "refreshRate"))
        {
            return E_INVALIDARG;
        }
        *value = 0U; // allowed: unknown
        return S_OK;
    }

    [[nodiscard]] static HRESULT Get(const LPCSTR field, LPWSTR* value, int* chars)
    {
        if (!field || !value)
        {
            return E_POINTER;
        }
        const wchar_t* const text{!::_stricmp(field, "name")      ? L"FrankyRenderer"
                                  : !::_stricmp(field, "version") ? L"1.1"
                                                                  : nullptr};
        if (!text)
        {
            return E_INVALIDARG;
        }
        const std::size_t length{std::wcslen(text)};
        *value = static_cast<LPWSTR>(::LocalAlloc(LMEM_FIXED, (length + 1U) * sizeof(wchar_t)));
        if (!*value)
        {
            return E_OUTOFMEMORY;
        }
        std::memcpy(*value, text, (length + 1U) * sizeof(wchar_t));
        if (chars)
        {
            *chars = static_cast<int>(length);
        }
        return S_OK;
    }

  private:
    [[nodiscard]] HRESULT Prepare(ID3D11Device* const device)
    {
        if ((this->device.Get() == device) && blend)
        {
            return S_OK;
        }
        bitmaps.clear();
        this->device = device;
        vertexShader.Reset();
        pixelShader.Reset();
        layout.Reset();
        vertices.Reset();
        sampler.Reset();
        blend.Reset();
        invertedBlend.Reset();
        rasterizer.Reset();
        HRESULT hr{device->CreateVertexShader(OverlayVS, sizeof(OverlayVS), nullptr, &vertexShader)};
        if (SUCCEEDED(hr))
        {
            hr = device->CreatePixelShader(OverlayPS, sizeof(OverlayPS), nullptr, &pixelShader);
        }
        if (SUCCEEDED(hr))
        {
            const std::array<D3D11_INPUT_ELEMENT_DESC, 2U> elements{
                {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                 {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0}}};
            hr = device->CreateInputLayout(elements.data(), 2U, OverlayVS, sizeof(OverlayVS), &layout);
        }
        if (SUCCEEDED(hr))
        {
            D3D11_BUFFER_DESC buffer{};
            buffer.ByteWidth = 4U * 5U * sizeof(float);
            buffer.Usage = D3D11_USAGE_DYNAMIC;
            buffer.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            hr = device->CreateBuffer(&buffer, nullptr, &vertices);
        }
        if (SUCCEEDED(hr))
        {
            D3D11_SAMPLER_DESC sample{};
            sample.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sample.AddressU = sample.AddressV = sample.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sample.MaxLOD = D3D11_FLOAT32_MAX;
            hr = device->CreateSamplerState(&sample, &sampler);
        }
        if (SUCCEEDED(hr))
        {
            // Premultiplied "over". The host's target stores 1 - alpha until the
            // renderer inverts it afterwards: there coverage multiplies instead.
            D3D11_BLEND_DESC desc{};
            auto& target{desc.RenderTarget[0]};
            target.BlendEnable = TRUE;
            target.SrcBlend = D3D11_BLEND_ONE;
            target.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            target.BlendOp = D3D11_BLEND_OP_ADD;
            target.SrcBlendAlpha = D3D11_BLEND_ONE;
            target.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
            target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            target.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            hr = device->CreateBlendState(&desc, &blend);
            if (SUCCEEDED(hr))
            {
                target.SrcBlendAlpha = D3D11_BLEND_ZERO;
                hr = device->CreateBlendState(&desc, &invertedBlend);
            }
        }
        if (SUCCEEDED(hr))
        {
            D3D11_RASTERIZER_DESC desc{};
            desc.FillMode = D3D11_FILL_SOLID;
            desc.CullMode = D3D11_CULL_NONE;
            desc.ScissorEnable = TRUE;
            desc.DepthClipEnable = TRUE;
            hr = device->CreateRasterizerState(&desc, &rasterizer);
        }
        if (FAILED(hr))
        {
            blend.Reset();
        }
        return hr;
    }

    [[nodiscard]] HRESULT Draw(ID3D11DeviceContext* const context,
                               ISubRenderFrame* const source,
                               const int width,
                               const int height,
                               const RECT& video,
                               const bool inverted)
    {
        RECT output{}, clip{};
        int count{0};
        if (FAILED(source->GetOutputRect(&output)) || FAILED(source->GetClipRect(&clip)) ||
            FAILED(source->GetBitmapCount(&count)) || (output.right <= output.left) || (output.bottom <= output.top))
        {
            return S_FALSE;
        }
        // Bitmaps are positioned for "output"; map that onto the drawn video.
        const double sx{static_cast<double>(video.right - video.left) / (output.right - output.left)};
        const double sy{static_cast<double>(video.bottom - video.top) / (output.bottom - output.top)};
        const auto mapX{[&](const double x) { return video.left + (x - output.left) * sx; }};
        const auto mapY{[&](const double y) { return video.top + (y - output.top) * sy; }};
        D3D11_RECT scissor{static_cast<LONG>(std::floor(std::max(0., mapX(clip.left)))),
                           static_cast<LONG>(std::floor(std::max(0., mapY(clip.top)))),
                           static_cast<LONG>(std::ceil(std::min(static_cast<double>(width), mapX(clip.right)))),
                           static_cast<LONG>(std::ceil(std::min(static_cast<double>(height), mapY(clip.bottom))))};
        if ((scissor.right <= scissor.left) || (scissor.bottom <= scissor.top))
        {
            return S_FALSE;
        }

        UINT stride{5U * sizeof(float)}, offset{0U};
        auto buffer{vertices.Get()};
        auto sampling{sampler.Get()};
        context->IASetInputLayout(layout.Get());
        context->IASetVertexBuffers(0U, 1U, &buffer, &stride, &offset);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->VSSetShader(vertexShader.Get(), nullptr, 0);
        context->PSSetShader(pixelShader.Get(), nullptr, 0);
        context->PSSetSamplers(0, 1, &sampling);
        context->RSSetState(rasterizer.Get());
        context->RSSetScissorRects(1, &scissor);
        context->OMSetBlendState(inverted ? invertedBlend.Get() : blend.Get(), nullptr, 0xffffffff);

        std::map<ULONGLONG, ComPtr<ID3D11ShaderResourceView>> used;
        for (int index{0}; index < count; ++index)
        {
            ULONGLONG id{0U};
            POINT position{};
            SIZE size{};
            LPCVOID pixels{nullptr};
            int pitch{0};
            if (FAILED(source->GetBitmap(index, &id, &position, &size, &pixels, &pitch)) || (size.cx <= 0) ||
                (size.cy <= 0) || !pixels || (pitch < size.cx * 4))
            {
                continue;
            }
            auto view{bitmaps.count(id) ? bitmaps[id] : nullptr};
            if (!view)
            {
                // Premultiplied RGBA in memory order B, G, R, A.
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = static_cast<UINT>(size.cx);
                desc.Height = static_cast<UINT>(size.cy);
                desc.MipLevels = desc.ArraySize = 1;
                desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                desc.SampleDesc.Count = 1;
                desc.Usage = D3D11_USAGE_IMMUTABLE;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA initial{pixels, static_cast<UINT>(pitch), 0U};
                ComPtr<ID3D11Texture2D> texture;
                if (FAILED(device->CreateTexture2D(&desc, &initial, &texture)) ||
                    FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &view)))
                {
                    continue;
                }
            }
            used[id] = view;
            const float x0{static_cast<float>(mapX(position.x) / width * 2 - 1)},
                x1{static_cast<float>(mapX(position.x + size.cx) / width * 2 - 1)};
            const float y0{static_cast<float>(1 - mapY(position.y) / height * 2)},
                y1{static_cast<float>(1 - mapY(position.y + size.cy) / height * 2)};
            const std::array<float, 20U> quad{x0, y0, 0, 0, 0, x1, y0, 0, 1, 0, x0, y1, 0, 0, 1, x1, y1, 0, 1, 1};
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            {
                continue;
            }
            std::memcpy(mapped.pData, quad.data(), sizeof(quad));
            context->Unmap(buffer, 0);
            auto resource{view.Get()};
            context->PSSetShaderResources(0, 1, &resource);
            context->Draw(4, 0);
        }
        ID3D11ShaderResourceView* none{nullptr};
        context->PSSetShaderResources(0, 1, &none);
        // Keep only what this picture used; unchanged bitmaps keep their IDs.
        bitmaps = std::move(used);
        return S_OK;
    }

    std::mutex lock;
    ComPtr<ISubRenderProvider> provider;
    ComPtr<ISubRenderFrame> frame;
    std::uint64_t requested{0U}, frameRequest{0U};
    REFERENCE_TIME frameStart{0};
    HANDLE delivered{nullptr};
    Info info;

    // Render thread only.
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11VertexShader> vertexShader;
    ComPtr<ID3D11PixelShader> pixelShader;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> vertices;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> blend, invertedBlend;
    ComPtr<ID3D11RasterizerState> rasterizer;
    std::map<ULONGLONG, ComPtr<ID3D11ShaderResourceView>> bitmaps;
};
