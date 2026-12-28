#pragma once

// Retains the decoded sample and matched layer textures until presentation completes.

#include "Transport.h"

#ifdef _WIN32
#include <Windows.h>
#include <wrl/client.h>
#endif

#include <array>
#include <atomic>
#include <memory>

struct DvPicture
{
    DvFrameInfo info{};
    std::array<std::array<Microsoft::WRL::ComPtr<ID3D11Texture2D>, 3U>, 2U> planes{};
};

class DvSample final : public IMediaSample, public IDvLayerSample
{
    std::atomic<ULONG> refs{1U};
    Microsoft::WRL::ComPtr<IMediaSample> original;
    std::shared_ptr<DvPicture> picture;

  public:
    DvSample(IMediaSample* const sample, std::shared_ptr<DvPicture> p) : original{sample}, picture{std::move(p)} {}

    STDMETHODIMP QueryInterface(REFIID id, void** out) override
    {
        if (!out)
        {
            return E_POINTER;
        }
        *out = nullptr;
        if ((id == IID_IUnknown) || (id == IID_IMediaSample))
        {
            *out = static_cast<IMediaSample*>(this);
        }
        else if (id == __uuidof(IDvLayerSample))
        {
            *out = static_cast<IDvLayerSample*>(this);
        }
        else
        {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return ++refs;
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        auto n{--refs};
        if (!n)
        {
            delete this;
        }
        return n;
    }

    HRESULT STDMETHODCALLTYPE GetInfo(const UINT v, const UINT bytes, DvFrameInfo* info) override
    {
        if (!info)
        {
            return E_POINTER;
        }
        if ((v != DvTransportVersion) || (bytes != sizeof(DvFrameInfo)))
        {
            return E_INVALIDARG;
        }
        *info = picture->info;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPlane(const UINT l, const UINT p, ID3D11Texture2D** texture) override
    {
        if (!texture)
        {
            return E_POINTER;
        }
        *texture = nullptr;
        if ((l >= 2U) || (p >= 3U))
        {
            return E_INVALIDARG;
        }
        return picture->planes[l][p].CopyTo(texture);
    }

    STDMETHODIMP GetPointer(BYTE** p) override
    {
        return original->GetPointer(p);
    }

    STDMETHODIMP_(long) GetSize() override
    {
        return original->GetSize();
    }

    STDMETHODIMP GetTime(REFERENCE_TIME* const a, REFERENCE_TIME* const b) override
    {
        return original->GetTime(a, b);
    }

    STDMETHODIMP SetTime(REFERENCE_TIME* const a, REFERENCE_TIME* const b) override
    {
        return original->SetTime(a, b);
    }

    STDMETHODIMP IsSyncPoint() override
    {
        return original->IsSyncPoint();
    }

    STDMETHODIMP SetSyncPoint(const BOOL b) override
    {
        return original->SetSyncPoint(b);
    }

    STDMETHODIMP IsPreroll() override
    {
        return original->IsPreroll();
    }

    STDMETHODIMP SetPreroll(const BOOL b) override
    {
        return original->SetPreroll(b);
    }

    STDMETHODIMP_(long) GetActualDataLength() override
    {
        return original->GetActualDataLength();
    }

    STDMETHODIMP SetActualDataLength(const long n) override
    {
        return original->SetActualDataLength(n);
    }

    STDMETHODIMP GetMediaType(AM_MEDIA_TYPE** t) override
    {
        return original->GetMediaType(t);
    }

    STDMETHODIMP SetMediaType(AM_MEDIA_TYPE* const t) override
    {
        return original->SetMediaType(t);
    }

    STDMETHODIMP IsDiscontinuity() override
    {
        return original->IsDiscontinuity();
    }

    STDMETHODIMP SetDiscontinuity(const BOOL b) override
    {
        return original->SetDiscontinuity(b);
    }

    STDMETHODIMP GetMediaTime(LONGLONG* const a, LONGLONG* const b) override
    {
        return original->GetMediaTime(a, b);
    }

    STDMETHODIMP SetMediaTime(LONGLONG* const a, LONGLONG* const b) override
    {
        return original->SetMediaTime(a, b);
    }
};
