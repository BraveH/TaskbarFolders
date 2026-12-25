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
    void TryAgain() {  // those that could not be read may be there by now
        for (auto at = bitmaps_.begin(); at != bitmaps_.end();) at = at->second ? std::next(at) : bitmaps_.erase(at);
    }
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

// A line of text being typed: a new name, or what to look for.
struct Typing {
    std::wstring text;
    size_t caret = 0;
    bool all = false;  // all of it is selected: the next letter replaces it
};

// By the first letter that has a direction.
bool WrittenRightToLeft(const std::wstring& text);

// What can be pressed besides the items.
enum class Part { None, Back, Search, Action, Check, Open, Cancel, Settings, Keep };

struct PageView {
    const std::vector<Item>* items = nullptr;
    const Layout* layout = nullptr;
    const wchar_t* title = L"";
    const wchar_t* back = nullptr;  // the parent folder's name; null in a root folder
    float scroll = 0;
    int hover = -1;     // under the pointer
    int selected = -1;  // chosen with the keyboard
    Part over = Part::None;
    const std::vector<char>* running = nullptr;  // per item: its program, or one in it, has a window open
    float callout = 0;  // where the callout points, along the taskbar, from the body's corner
    Side side = Side::Bottom;
    float scale = 1;        // device pixels per unit
    bool mirrored = false;  // right to left
    const wchar_t* empty = nullptr;  // what to say where there are no items
    const wchar_t* hint = nullptr;   // said in the title's place, quietly
    const wchar_t* action = nullptr;  // a button beside it
    const Typing* search = nullptr;  // looking for this: shown instead of the title, which says where until there is any
    const Typing* name = nullptr;    // the new name of item `renamed`
    int renamed = -1;
    int moving = -1;  // the item being dragged, where it is and where it would go
    float dragX = 0, dragY = 0;
    Landing landing;
    // The question before everything in a folder is opened, instead of the items.
    const Item* asked = nullptr;
    const wchar_t* question = nullptr;
    const wchar_t* besides = nullptr;  // a quieter line under it
    bool ticked = false;
    Part focus = Part::None;  // what the keyboard is on
    bool kept = false;        // open: the button for that is on
};

class Painter {
public:
    bool Create(IDWriteFactory* dwrite);
    void Release();

    // Both draw with the panel's top-left at the origin of the target's current transform, which
    // must map one unit to `view.scale` pixels.
    //
    // The bubble alone, for the test pictures; on screen the compositor puts it together.
    HRESULT DrawBubble(ID2D1RenderTarget* target, const Layout& layout, float callout, Side side);
    // How the names go under their icons, a line break in those that take two; as many as are likely to be
    // looked at. Returns how many lines the fullest cell has, notes included.
    int Label(const std::vector<Item>& items, std::vector<std::wstring>& labels);
    // What is in the bubble. `labels` caches the names as they are shown on this page.
    HRESULT DrawPage(ID2D1RenderTarget* target, const PageView& view, IconCache& icons, IWICImagingFactory* wic,
                     const std::wstring& iconDirectory, std::vector<std::wstring>& labels);

    // The buttons of the head: back, for a page with that parent name; what keeps the panel open; what looks for things;
    // the folder's settings; and, in the place of those three, one more.
    Box BackButton(const wchar_t* parent, const Layout& layout);
    static Box KeepButton(const Layout& layout) { return {layout.width - 84.0f, 7.0f, layout.width - 60.0f, 31.0f}; }
    static Box SearchButton(const Layout& layout) { return {layout.width - 58.0f, 7.0f, layout.width - 34.0f, 31.0f}; }
    static Box SettingsButton(const Layout& layout) { return {layout.width - 32.0f, 7.0f, layout.width - 8.0f, 31.0f}; }
    Box ActionButton(const wchar_t* text, const Layout& layout);

private:
    std::wstring Wrap(const std::wstring& name, float width);
    void DrawHead(ID2D1RenderTarget* target, const PageView& view, ID2D1SolidColorBrush* brush);
    void DrawQuestion(ID2D1RenderTarget* target, const PageView& view, IconCache& icons, IWICImagingFactory* wic,
                      const std::wstring& iconDirectory, ID2D1SolidColorBrush* brush);
    // A field with what is being typed in it, which moves along so that the caret stays in view.
    void DrawTyping(ID2D1RenderTarget* target, const Typing& typing, IDWriteTextFormat* format, const Box& box,
                    float scale, ID2D1SolidColorBrush* brush);
    // A text as it will be drawn, or null.
    Microsoft::WRL::ComPtr<IDWriteTextLayout> Lay(const std::wstring& text, IDWriteTextFormat* format, float width, float height);
    Microsoft::WRL::ComPtr<IDWriteTextLayout> Line(const std::wstring& text, IDWriteTextFormat* format, float width,
                                                   float height);
    std::wstring Shorten(const std::wstring& text, IDWriteTextFormat* format, float width);
    float Measure(const std::wstring& text, IDWriteTextFormat* format);
    void Text(ID2D1RenderTarget* target, const std::wstring& text, IDWriteTextFormat* format, const Box& box,
              ID2D1Brush* brush);
    // The same for one of our own, which may be longer in another language than there is room for.
    void Fitted(ID2D1RenderTarget* target, const std::wstring& text, IDWriteTextFormat* format, const Box& box,
                ID2D1Brush* brush) {
        Text(target, Shorten(text, format, box.right - box.left), format, box, brush);
    }
    void Icon(ID2D1RenderTarget* target, const Item& item, const Box& box, float scale, IconCache& icons,
              IWICImagingFactory* wic, const std::wstring& iconDirectory, ID2D1SolidColorBrush* brush, float strength = 1.0f);

    IDWriteFactory* dwrite_ = nullptr;  // owned by the caller
    Microsoft::WRL::ComPtr<IDWriteTextFormat> title_, label_, note_, back_, initial_;
};

}  // namespace tbf
