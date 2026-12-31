#pragma once

#include "Renderer/Filter.h"
#include "UI/Direct2DFrame.h"
#include "UI/Direct2DSettingsHost.h"

class Direct2DSettingsPage final : public CBasePropertyPage
{
    IPlaceboSettings* config{nullptr};
    PlaceboSettings draft;
    HWND view{nullptr};
    Direct2DFrame frame;
    SIZE preferredSize{};
    static constexpr UINT_PTR GraphTimer{0x7f20U};

  public:
    Direct2DSettingsPage(IUnknown* const outer, HRESULT* hr);
    [[nodiscard]] HRESULT OnConnect(IUnknown* const object) override;
    [[nodiscard]] HRESULT OnDisconnect() override;
    [[nodiscard]] HRESULT OnActivate() override;
    [[nodiscard]] HRESULT OnDeactivate() override;
    [[nodiscard]] HRESULT OnApplyChanges() override;
    [[nodiscard]] INT_PTR OnReceiveMessage(const HWND h, const UINT msg, const WPARAM w, const LPARAM l) override;
};
