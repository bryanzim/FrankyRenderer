#pragma once

// Saves and restores the pipeline state host overlay painters may change.
// Replaces SwapDeviceContextState: RTSS treats any process that calls it as
// Direct3D 10 and then draws no on-screen display into the D3D11 swapchain.

#ifdef _WIN32
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#endif

#include <array>
#include <cstddef>

class D3D11PipelineState
{
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    static constexpr UINT Buffers{D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT};
    static constexpr UINT Resources{16U};
    static constexpr UINT Samplers{D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT};
    static constexpr UINT Vertices{16U};
    static constexpr UINT Targets{D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT};
    static constexpr UINT Views{D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE};

    struct Stage
    {
        std::array<ID3D11Buffer*, Buffers> buffers{};
        std::array<ID3D11ShaderResourceView*, Resources> resources{};
        std::array<ID3D11SamplerState*, Samplers> samplers{};
    };

    bool saved{false};
    Ptr<ID3D11VertexShader> vs;
    Ptr<ID3D11HullShader> hs;
    Ptr<ID3D11DomainShader> ds;
    Ptr<ID3D11GeometryShader> gs;
    Ptr<ID3D11PixelShader> ps;
    Ptr<ID3D11ComputeShader> cs;
    std::array<Stage, 6U> stages{};
    Ptr<ID3D11InputLayout> layout;
    D3D11_PRIMITIVE_TOPOLOGY topology{D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED};
    std::array<ID3D11Buffer*, Vertices> vertexBuffers{};
    std::array<UINT, Vertices> strides{};
    std::array<UINT, Vertices> offsets{};
    Ptr<ID3D11Buffer> indexBuffer;
    DXGI_FORMAT indexFormat{DXGI_FORMAT_UNKNOWN};
    UINT indexOffset{0U};
    Ptr<ID3D11RasterizerState> rasterizer;
    std::array<D3D11_VIEWPORT, Views> viewports{};
    UINT viewportCount{0U};
    std::array<D3D11_RECT, Views> scissors{};
    UINT scissorCount{0U};
    std::array<ID3D11RenderTargetView*, Targets> targets{};
    Ptr<ID3D11DepthStencilView> depthView;
    Ptr<ID3D11BlendState> blend;
    std::array<float, 4U> blendFactor{};
    UINT sampleMask{0xffffffffU};
    Ptr<ID3D11DepthStencilState> depth;
    UINT stencilRef{0U};

    template <class T, std::size_t N> static void Release(std::array<T*, N>& items)
    {
        for (auto& item : items)
        {
            if (item)
            {
                item->Release();
            }
            item = nullptr;
        }
    }

  public:
    explicit D3D11PipelineState() = default;
    D3D11PipelineState(const D3D11PipelineState&) = delete;
    D3D11PipelineState& operator=(D3D11PipelineState&) = delete;

    ~D3D11PipelineState()
    {
        Reset();
    }

    void Reset()
    {
        for (auto& stage : stages)
        {
            Release(stage.buffers);
            Release(stage.resources);
            Release(stage.samplers);
        }
        Release(vertexBuffers);
        Release(targets);
        vs.Reset();
        hs.Reset();
        ds.Reset();
        gs.Reset();
        ps.Reset();
        cs.Reset();
        layout.Reset();
        indexBuffer.Reset();
        rasterizer.Reset();
        depthView.Reset();
        blend.Reset();
        depth.Reset();
        saved = false;
    }

    void Save(ID3D11DeviceContext* const c)
    {
        Reset();
        c->VSGetShader(&vs, nullptr, nullptr);
        c->HSGetShader(&hs, nullptr, nullptr);
        c->DSGetShader(&ds, nullptr, nullptr);
        c->GSGetShader(&gs, nullptr, nullptr);
        c->PSGetShader(&ps, nullptr, nullptr);
        c->CSGetShader(&cs, nullptr, nullptr);
#define FRANKY_SAVE_STAGE(prefix, i)                                                                                   \
    c->prefix##GetConstantBuffers(0, Buffers, stages[i].buffers.data());                                               \
    c->prefix##GetShaderResources(0, Resources, stages[i].resources.data());                                           \
    c->prefix##GetSamplers(0, Samplers, stages[i].samplers.data())
        FRANKY_SAVE_STAGE(VS, 0);
        FRANKY_SAVE_STAGE(HS, 1);
        FRANKY_SAVE_STAGE(DS, 2);
        FRANKY_SAVE_STAGE(GS, 3);
        FRANKY_SAVE_STAGE(PS, 4);
        FRANKY_SAVE_STAGE(CS, 5);
#undef FRANKY_SAVE_STAGE
        c->IAGetInputLayout(&layout);
        c->IAGetPrimitiveTopology(&topology);
        c->IAGetVertexBuffers(0U, Vertices, vertexBuffers.data(), strides.data(), offsets.data());
        c->IAGetIndexBuffer(&indexBuffer, &indexFormat, &indexOffset);
        c->RSGetState(&rasterizer);
        viewportCount = Views;
        c->RSGetViewports(&viewportCount, viewports.data());
        scissorCount = Views;
        c->RSGetScissorRects(&scissorCount, scissors.data());
        c->OMGetRenderTargets(Targets, targets.data(), &depthView);
        c->OMGetBlendState(&blend, blendFactor.data(), &sampleMask);
        c->OMGetDepthStencilState(&depth, &stencilRef);
        saved = true;
    }

    // Without a saved state the context keeps its cleared defaults.
    void Restore(ID3D11DeviceContext* const c) const
    {
        if (!saved)
        {
            return;
        }
        c->VSSetShader(vs.Get(), nullptr, 0);
        c->HSSetShader(hs.Get(), nullptr, 0);
        c->DSSetShader(ds.Get(), nullptr, 0);
        c->GSSetShader(gs.Get(), nullptr, 0);
        c->PSSetShader(ps.Get(), nullptr, 0);
        c->CSSetShader(cs.Get(), nullptr, 0);
#define FRANKY_RESTORE_STAGE(prefix, i)                                                                                \
    c->prefix##SetConstantBuffers(0, Buffers, stages[i].buffers.data());                                               \
    c->prefix##SetShaderResources(0, Resources, stages[i].resources.data());                                           \
    c->prefix##SetSamplers(0, Samplers, stages[i].samplers.data())
        FRANKY_RESTORE_STAGE(VS, 0);
        FRANKY_RESTORE_STAGE(HS, 1);
        FRANKY_RESTORE_STAGE(DS, 2);
        FRANKY_RESTORE_STAGE(GS, 3);
        FRANKY_RESTORE_STAGE(PS, 4);
        FRANKY_RESTORE_STAGE(CS, 5);
#undef FRANKY_RESTORE_STAGE
        c->IASetInputLayout(layout.Get());
        c->IASetPrimitiveTopology(topology);
        c->IASetVertexBuffers(0U, Vertices, vertexBuffers.data(), strides.data(), offsets.data());
        c->IASetIndexBuffer(indexBuffer.Get(), indexFormat, indexOffset);
        c->RSSetState(rasterizer.Get());
        c->RSSetViewports(viewportCount, viewports.data());
        c->RSSetScissorRects(scissorCount, scissors.data());
        c->OMSetRenderTargets(Targets, targets.data(), depthView.Get());
        c->OMSetBlendState(blend.Get(), blendFactor.data(), sampleMask);
        c->OMSetDepthStencilState(depth.Get(), stencilRef);
    }
};
