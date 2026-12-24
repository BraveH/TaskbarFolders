// The open windows of the program under the pointer, as small live pictures above its icon, the
// way the taskbar shows them. The pictures are DWM's thumbnails: the programs themselves are asked for nothing.
#pragma once
#include <windows.h>

#include <dwmapi.h>

#include <string>
#include <vector>

#include "cards.h"
#include "draw.h"
#include "layer.h"

namespace tbf {

constexpr UINT kPreviewChose = WM_APP + 8;  // posted to the panel; wParam is the window chosen

class Preview : public Layer {
public:
    // As the panel has them, or as the Dock of RustyFiles does.
    struct Manner {
        bool dock = false;
        float size = 1;            // of a card, on the Dock's
        bool middleCloses = true;  // the middle mouse button
    };

    Preview() : Layer(kPreviewClass) {}
    // `cell` is the icon's cell on screen. Returns false if there is nothing to show.
    bool Show(HINSTANCE instance, HWND owner, const Tools& tools, const std::vector<HWND>& windows,
              const std::wstring& icon, const RECT& cell, const RECT& monitor, float scale, const Manner& manner);
    // The pointer is on the pictures or on the icon they belong to.
    bool Keeps(POINT screen) const;

    LRESULT Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) override;

#ifdef TBF_TEST
    static long Registered();  // thumbnails not yet given back
    void LoseOne() { loseOne_ = true; }
#endif

private:
    struct Card {
        HWND window = nullptr;
        HTHUMBNAIL thumbnail = nullptr;
        std::wstring title;
        cards::Card at;
        Box close = {};
        bool live = false;  // there is a picture: on the Dock's, one that is minimised has its icon instead
    };

    const cards::Style& Style() const { return manner_.dock ? cards::kDocks : cards::kPanels; }
    void Arrange();
    HRESULT Prepare() override;
    void Forget() override { title_.Reset(); }
    void Drop() override;
    void Draw(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush) override;
    void Strengthen(float strength) override;
    void GiveBack(Card& card);
    int CardAt(float x, float y) const;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> title_;
    IconCache icons_;
    std::vector<Card> cards_;
    std::wstring icon_;
    RECT cell_ = {}, monitor_ = {};
    Manner manner_;
    int hover_ = -1;
    bool overClose_ = false;
    bool tracking_ = false;
#ifdef TBF_TEST
    bool loseOne_ = false;
#endif
};

}  // namespace tbf
