#pragma once

// The actual MPC/LAV side-data sample and MPC allocation loop are reused.
// No MPC pixel processing or decoder implementation is involved.

#include "Renderer/MediaSampleSideData.h"

#include <algorithm>

class SideDataSample final : public CMediaSampleSideData
{
  public:
    SideDataSample(
        const LPCTSTR name, CBaseAllocator* const allocator, HRESULT* const hr, const LPBYTE bytes, const LONG length)
        : CMediaSampleSideData(name, allocator, hr, bytes, length)
    {
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return CMediaSample::AddRef();
    }
};

class SideDataAllocator final : public CMemAllocator
{
    // A media type the upstream filter accepted in QueryAccept, handed to it
    // with the next buffer (DirectShow dynamic format change from downstream).
    CMediaType pending;
    bool hasPending{false};
    // The CPU Queue holds decoded pictures: the decoder needs that many
    // buffers more than it asks for.
    long minimumBuffers{0};

  protected:
    [[nodiscard]] HRESULT Alloc() override;

  public:
    explicit SideDataAllocator(HRESULT* const hr) : CMemAllocator(NAME("libplacebo side-data allocator"), nullptr, hr)
    {
    }

    void SetMinimumBuffers(const long count)
    {
        CAutoLock guard(this);
        minimumBuffers = count;
    }

    STDMETHODIMP SetProperties(ALLOCATOR_PROPERTIES* const request, ALLOCATOR_PROPERTIES* const actual) override
    {
        if (!request)
        {
            return E_POINTER;
        }
        ALLOCATOR_PROPERTIES wanted{*request};
        {
            CAutoLock guard(this);
            wanted.cBuffers = (std::max)(wanted.cBuffers, minimumBuffers);
        }
        return CMemAllocator::SetProperties(&wanted, actual);
    }

    void SetPendingType(const CMediaType& type)
    {
        CAutoLock guard(this);
        pending = type;
        hasPending = true;
    }

    // A picture with a type reached the renderer: the upstream filter knows.
    void ClearPendingType()
    {
        CAutoLock guard(this);
        hasPending = false;
    }

    // Makes every buffer hold at least this many bytes, for a filter that
    // reconnects with a larger picture. Fails while buffers are still in use.
    [[nodiscard]] HRESULT Grow(const long bytes)
    {
        ALLOCATOR_PROPERTIES have{}, actual{};
        HRESULT hr{GetProperties(&have)};
        if (FAILED(hr) || (have.cbBuffer >= bytes))
        {
            return hr;
        }
        const bool committed{m_bCommitted != FALSE};
        if (committed)
        {
            Decommit();
        }
        have.cbBuffer = bytes;
        hr = SetProperties(&have, &actual);
        if (committed)
        {
            const HRESULT again{Commit()};
            if (SUCCEEDED(hr))
            {
                hr = again;
            }
        }
        return hr;
    }

    STDMETHODIMP
    GetBuffer(IMediaSample** sample, REFERENCE_TIME* const start, REFERENCE_TIME* const end, const DWORD flags) override
    {
        const HRESULT hr{CMemAllocator::GetBuffer(sample, start, end, flags)};
        if (FAILED(hr) || !sample || !*sample)
        {
            return hr;
        }
        // Every buffer brings the type until a picture with it arrives: the
        // filter may switch on a buffer that a flush then drops, and the
        // renderer would never learn the new row order (issue 64).
        CAutoLock guard(this);
        if (hasPending)
        {
            (*sample)->SetMediaType(&pending);
        }
        return hr;
    }
};
