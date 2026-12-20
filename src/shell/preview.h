// The open windows of the program under the pointer, as small live pictures above its icon, the
// way the taskbar shows them. A window of its own that never takes the focus, owned by the panel.
// The pictures are DWM's thumbnails: the programs themselves are asked for nothing.
#pragma once
#include <windows.h>

#include <dcomp.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "draw.h"

namespace tbf {

constexpr UINT kPreviewChose = WM_APP + 8;  // posted to the panel; wParam is the window chosen

class Preview {
public:
    // The panel's devices, which the pictures' frame is drawn with.
    struct Tools {
        IDCompositionDesktopDevice* composition;
        IDWriteFactory* dwrite;
        IWICImagingFactory* wic;
    };

    static bool Register(HINSTANCE instance);
    static void Unregister(HINSTANCE instance);

    // `cell` is the icon's cell on screen. Returns false if there is nothing to show.
    bool Show(HINSTANCE instance, HWND owner, const Tools& tools, const std::vector<HWND>& windows,
              const std::wstring& icon, const RECT& cell, const RECT& monitor, float scale);
    void Hide();
    void Release();  // everything, before the devices go
    bool Shown() const { return shown_; }
    bool Fading() const { return fading_; }
    // The pointer is on the pictures or on the icon they belong to.
    bool Keeps(POINT screen) const;
    bool Covers(POINT screen) const;  // on the pictures themselves

    LRESULT Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void Fault();

#ifdef TBF_TEST
    static long Registered();  // thumbnails not yet given back
    void LoseOne() { loseOne_ = true; }
#endif

private:
    struct Card {
        HWND window = nullptr;
        HTHUMBNAIL thumbnail = nullptr;
        std::wstring title;
        RECT area = {};   // in the preview's window
        RECT close = {};  // its close button
    };

    bool CreateWindowAndVisuals(HINSTANCE instance, HWND owner, const Tools& tools);
    void Arrange();
    bool Paint();
    void Forget(Card& card);
    void Drop();
    void SetStrength(float strength);
    int CardAt(POINT point) const;
    RECT Bubble() const;  // on screen

    HWND window_ = nullptr;
    Tools tools_ = {};
    Microsoft::WRL::ComPtr<IDCompositionTarget> target_;
    Microsoft::WRL::ComPtr<IDCompositionVisual2> visual_;
    Microsoft::WRL::ComPtr<IDCompositionEffectGroup> fade_;
    Microsoft::WRL::ComPtr<IDCompositionSurface> surface_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> title_;
    IconCache icons_;
    SIZE surfaceSize_ = {}, size_ = {};
    std::vector<Card> cards_;
    std::wstring icon_;
    RECT cell_ = {}, monitor_ = {};
    float scale_ = 1;
    int hover_ = -1;
    bool overClose_ = false;
    bool shown_ = false;
    bool fading_ = false;
    bool tracking_ = false;
    ULONGLONG since_ = 0;  // when it appeared, for the fade
#ifdef TBF_TEST
    bool loseOne_ = false;
#endif
};

}  // namespace tbf
