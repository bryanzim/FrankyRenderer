/*
 *      Copyright (C) 2010-2017 Hendrik Leppkes
 *      http://www.1f0.de
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "Renderer/MediaSampleSideData.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <cstddef>
#include <cstring>
#include <malloc.h>

CMediaSampleSideData::CMediaSampleSideData(
    const LPCTSTR pName, CBaseAllocator* const pAllocator, HRESULT* const phr, const LPBYTE pBuffer, const LONG length)
    : CMediaSample(pName, pAllocator, phr, pBuffer, length)
{
}

CMediaSampleSideData::~CMediaSampleSideData()
{
    ReleaseSideData();
}

STDMETHODIMP CMediaSampleSideData::QueryInterface(REFIID riid, __deref_out void** ppv)
{
    CheckPointer(ppv, E_POINTER);
    ValidateReadWritePtr(ppv, sizeof(PVOID));

    if (riid == __uuidof(IMediaSideData))
    {
        return ::GetInterface(static_cast<IMediaSideData*>(this), ppv);
    }
    else
    {
        return __super::QueryInterface(riid, ppv);
    }
}

STDMETHODIMP_(ULONG) CMediaSampleSideData::Release()
{
    /* Decrement our own private reference count */
    LONG lRef;
    if (m_cRef == 1)
    {
        lRef = 0;
        m_cRef = 0;
    }
    else
    {
        lRef = InterlockedDecrement(&m_cRef);
    }
    ASSERT(lRef >= 0);

    /* Did we release our final reference count */
    if (lRef == 0)
    {
        /* Free all resources */
        if (m_dwFlags & Sample_TypeChanged)
        {
            SetMediaType(nullptr);
        }
        ASSERT(m_pMediaType == nullptr);
        m_dwFlags = 0;
        m_dwTypeSpecificFlags = 0;
        m_dwStreamId = AM_STREAM_MEDIA;

        ReleaseSideData();

        /* This may cause us to be deleted */
        // Our refcount is reliably 0 thus no-one will mess with us
        m_pAllocator->ReleaseBuffer(this);
    }
    return static_cast<ULONG>(lRef);
}

void CMediaSampleSideData::ReleaseSideData()
{
    CAutoLock Lock(&m_csSideData);

    for (const auto& [guid, sd] : m_SideData)
    {
        _aligned_free(sd.pData);
    }

    m_SideData.clear();
}

// IMediaSideData
STDMETHODIMP CMediaSampleSideData::SetSideData(GUID guidType, const BYTE* pData, size_t size) noexcept
try
{
    if (!pData || !size)
    {
        return E_POINTER;
    }

    CAutoLock Lock(&m_csSideData);

    const auto it{m_SideData.find(guidType)};
    if (it != m_SideData.end())
    {
        SideDataEntry* const sd{&(it->second)};
        BYTE* const newData{reinterpret_cast<BYTE*>(_aligned_realloc(sd->pData, size, 16U))};
        if (newData)
        {
            sd->size = size;
            sd->pData = newData;
            std::memcpy(newData, pData, size);
        }
        else
        {
            return E_OUTOFMEMORY;
        }
    }
    else
    {
        SideDataEntry sd;
        sd.pData = reinterpret_cast<BYTE*>(_aligned_malloc(size, 16U));
        if (sd.pData)
        {
            sd.size = size;
            std::memcpy(sd.pData, pData, size);
        }
        else
        {
            return E_OUTOFMEMORY;
        }

        m_SideData[guidType] = sd;
    }

    return S_OK;
}
catch (...)
{
    return E_OUTOFMEMORY;
}

STDMETHODIMP CMediaSampleSideData::GetSideData(GUID guidType, const BYTE** pData, size_t* pSize) noexcept
try
{
    if (!pData || !pSize)
    {
        return E_POINTER;
    }

    CAutoLock Lock(&m_csSideData);

    const auto it{m_SideData.find(guidType)};
    if (it != m_SideData.end())
    {
        *pData = it->second.pData;
        *pSize = it->second.size;

        return S_OK;
    }

    return E_FAIL;
}
catch (...)
{
    return E_FAIL;
}
