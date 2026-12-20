// Draws one page of the panel with Direct2D, in the style of the macOS Dock's grid stacks.
#pragma once
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "config.h"
#include "layout.h"

namespace tbf {

// Icon pictures for the page on screen. Emptied when the panel closes, so nothing accumulates.
class IconCache {
public:
    // The PNG at `path` as a square bitmap of `pixels` a side, or null if it cannot be read.
    ID2D1Bitmap* Get(ID2D1RenderTarget* target, IWICImagingFactory* wic, const std::wstring& path, UINT pixels);
    void Clear() { bitmaps_.clear(); }
    size_t Size() const { return bitmaps_.size(); }
    // Some picture that was read (entries for unreadable files are null), for the leak canary.
    ID2D1Bitmap* Any() const {
        for (const auto& [key, bitmap] : bitmaps_)
            if (bitmap) return bitmap.Get();
        return nullptr;
    }

private:
    std::map<std::pair<std::wstring, UINT>, Microsoft::WRL::ComPtr<ID2D1Bitmap>> bitmaps_;
};

// The bubble's colours and shadow, shared with the compositor's copy of it (chrome.cpp).
D2D1_COLOR_F BubbleFill();
D2D1_COLOR_F BubbleEdge();  // the line around it, as it looks over the fill
D2D1_COLOR_F BubbleLine();  // the same line, to draw over the fill
void DrawBubbleShadow(ID2D1RenderTarget* target, ID2D1Geometry* outline, ID2D1SolidColorBrush* brush);

struct PageView {
    const std::vector<Item>* items = nullptr;
    const Layout* layout = nullptr;
    const wchar_t* title = L"";
    const wchar_t* back = nullptr;  // the parent folder's name; null in a root folder
    float scroll = 0;
    int hover = -1;     // under the pointer
    int selected = -1;  // chosen with the keyboard
    bool overBack = false;
    const std::vector<char>* running = nullptr;  // per item: its program has a window open
    float calloutX = 0;  // where the callout points, from the panel's left edge
    float scale = 1;     // device pixels per unit
};

class Painter {
public:
    bool Create(IDWriteFactory* dwrite);
    void Release();

    // Both draw with the panel's top-left at the origin of the target's current transform, which
    // must map one unit to `view.scale` pixels.
    //
    // The bubble alone, for the test pictures; on screen the compositor puts it together.
    HRESULT DrawBubble(ID2D1RenderTarget* target, const Layout& layout, float calloutX);
    // What is in the bubble. `labels` caches the shortened names for this page.
    HRESULT DrawPage(ID2D1RenderTarget* target, const PageView& view, IconCache& icons, IWICImagingFactory* wic,
                     const std::wstring& iconDirectory, std::vector<std::wstring>& labels);

    // The back button for a page with that parent name.
    Box BackButton(const wchar_t* parent, const Layout& layout);

private:
    std::wstring Shorten(const std::wstring& text, IDWriteTextFormat* format, float width);
    float Measure(const std::wstring& text, IDWriteTextFormat* format);
    void Text(ID2D1RenderTarget* target, const std::wstring& text, IDWriteTextFormat* format, const Box& box,
              ID2D1Brush* brush);
    void Icon(ID2D1RenderTarget* target, const Item& item, const Box& box, float scale, IconCache& icons,
              IWICImagingFactory* wic, const std::wstring& iconDirectory, ID2D1SolidColorBrush* brush);

    IDWriteFactory* dwrite_ = nullptr;  // owned by the caller
    Microsoft::WRL::ComPtr<IDWriteTextFormat> title_, label_, back_, initial_;
};

}  // namespace tbf
