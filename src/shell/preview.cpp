#include "preview.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "../common/words.h"
#include "log.h"
#include "theme.h"

using Microsoft::WRL::ComPtr;

namespace tbf {
namespace {

constexpr DWORD kFadeMs = 130;
constexpr float kIconSide = 16.0f, kCloseSide = 22.0f, kNoPicture = 48.0f;  // the last: the icon in place of a picture

#ifdef TBF_TEST
long g_registered;
#endif

D2D1_RECT_F Rect(const Box& box) {
    return D2D1::RectF(box.left, box.top, box.right, box.bottom);
}

}  // namespace

#ifdef TBF_TEST
long Preview::Registered() {
    return g_registered;
}
#endif

HRESULT Preview::Prepare() {
    HRESULT hr = tools_.dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                                 DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, words::Language(), &title_);
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(hr)) hr = tools_.dwrite->CreateEllipsisTrimmingSign(title_.Get(), &ellipsis);
    if (SUCCEEDED(hr)) {
        const DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        title_->SetTrimming(&trimming, ellipsis.Get());
        title_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        title_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    return hr;
}

bool Preview::Show(HINSTANCE instance, HWND owner, const Tools& tools, const std::vector<HWND>& windows,
                   const std::wstring& icon, const RECT& cell, const RECT& monitor, float scale, const Manner& manner) {
    Hide();
    if (windows.empty() || !Create(instance, owner, tools)) return false;
    icon_ = icon;
    cell_ = cell;
    monitor_ = monitor;
    scale_ = scale;
    manner_ = manner;
    hover_ = -1;
    overClose_ = false;
    for (const HWND window : windows) {
        Card card;
        card.window = window;
        wchar_t title[256] = {};
        InternalGetWindowText(window, title, ARRAYSIZE(title));
        card.title = title;
        if (FAILED(DwmRegisterThumbnail(window_, window, &card.thumbnail))) card.thumbnail = nullptr;
#ifdef TBF_TEST
        if (card.thumbnail) ++g_registered;
#endif
        cards_.push_back(std::move(card));
    }
    shown_ = true;
    Arrange();
    if (cards_.empty()) return false;
    Appear(manner_.dock ? 0 : kFadeMs, 0);  // the Dock's are there at once
    return true;
}

// Places the cards above the icon, no more of them than there is room for.
void Preview::Arrange() {
    const cards::Style& style = Style();
    const LONG margin = Pixels(8.0f), gap = Pixels(style.gap);
    const float room = (monitor_.right - monitor_.left) / scale_ - 16.0f;
    std::vector<cards::Shape> shapes;
    for (const Card& card : cards_) {
        SIZE source = {};
        if (card.thumbnail && !(manner_.dock && IsIconic(card.window))) DwmQueryThumbnailSourceSize(card.thumbnail, &source);
        shapes.push_back({source.cx, source.cy});
    }
    const cards::Sheet sheet = manner_.dock
                                   ? cards::AsOnTheDock(shapes, room, (cell_.top - gap - margin - monitor_.top) / scale_, manner_.size)
                                   : cards::InARow(shapes.size(), room);
    for (size_t i = sheet.cards.size(); i < cards_.size(); ++i) GiveBack(cards_[i]);
    cards_.resize(sheet.cards.size());

    for (size_t i = 0; i < cards_.size(); ++i) {
        Card& card = cards_[i];
        card.at = sheet.cards[i];
        const float x = card.at.all.right - style.end, y = card.at.all.top + style.middle, half = kCloseSide / 2;
        card.close = {x - half, y - half, x + half, y + half};
        card.live = false;
        if (!card.thumbnail) continue;
        // As large as fits, in the program's own proportions, never larger than the window itself.
        DWM_THUMBNAIL_PROPERTIES properties = {};
        properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE;
        const cards::Shape& source = shapes[i];
        if (source.width > 0 && source.height > 0) {
            const Box& picture = card.at.picture;
            const LONG shade = Pixels(kShade);
            const RECT box = {shade + Pixels(picture.left), shade + Pixels(picture.top), shade + Pixels(picture.right), shade + Pixels(picture.bottom)};
            const float fit = (std::min)({static_cast<float>(box.right - box.left) / source.width,
                                          static_cast<float>(box.bottom - box.top) / source.height, 1.0f});
            const LONG width = std::lround(source.width * fit), height = std::lround(source.height * fit);
            const LONG left = (box.left + box.right - width) / 2, top = (box.top + box.bottom - height) / 2;
            properties.rcDestination = {left, top, left + width, top + height};
            properties.fVisible = TRUE;
            card.live = true;
        }
        DwmUpdateThumbnailProperties(card.thumbnail, &properties);
    }

    // Centred over the icon and kept on the monitor; below the icon when there is no room above.
    const LONG wide = Pixels(sheet.width), tall = Pixels(sheet.height);
    LONG x = (cell_.left + cell_.right - wide) / 2;
    x = (std::max)(x, monitor_.left + margin);
    x = (std::min)(x, monitor_.right - margin - wide);
    LONG y = cell_.top - gap - tall;
    if (y < monitor_.top + margin) y = cell_.bottom + gap;
    if (!Place(x, y, sheet.width, sheet.height, Rounded(style.corner))) Hide();
}

void Preview::Draw(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush) {
    const cards::Style& style = Style();
    const Theme& theme = Colours();
    const auto picture = [&](float side) {
        const UINT pixels = static_cast<UINT>(std::lround(side * scale_));
        return icon_.empty() ? nullptr : icons_.Get(target, tools_.wic, icon_, pixels);
    };
    ID2D1Bitmap* const icon = picture(kIconSide);
    for (size_t i = 0; i < cards_.size(); ++i) {
        const Card& card = cards_[i];
        const Box &all = card.at.all, &close = card.close;
        const bool over = static_cast<int>(i) == hover_, closes = over || manner_.dock;  // there it always shows
        const float middle = all.top + style.middle;
        if (over) {
            brush->SetColor(D2D1::ColorF(theme.ink, theme.hover));
            target->FillRoundedRectangle(D2D1::RoundedRect(Rect(all), RoundedRow(style.cardCorner), RoundedRow(style.cardCorner)), brush);
        }
        float textLeft = all.left + style.inset;
        if (icon) {
            target->DrawBitmap(icon, D2D1::RectF(textLeft, middle - kIconSide / 2, textLeft + kIconSide, middle + kIconSide / 2));
            textLeft += kIconSide + 6.0f;
        }
        brush->SetColor(D2D1::ColorF(theme.ink, theme.text));
        const float textRight = closes ? close.left - 3.0f : all.right - style.inset;
        target->DrawText(card.title.c_str(), static_cast<UINT32>(card.title.size()), title_.Get(),
                         D2D1::RectF(textLeft, middle - 13.0f, textRight, middle + 13.0f), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if (manner_.dock && !card.live) {
            const D2D1_RECT_F tile = Rect(card.at.picture);
            brush->SetColor(D2D1::ColorF(0x000000, theme.light ? 0.10f : 0.28f));
            target->FillRoundedRectangle(D2D1::RoundedRect(tile, 4.0f, 4.0f), brush);
            const float x = (tile.left + tile.right - kNoPicture) / 2, y = (tile.top + tile.bottom - kNoPicture) / 2;
            if (ID2D1Bitmap* const large = picture(kNoPicture))
                target->DrawBitmap(large, D2D1::RectF(x, y, x + kNoPicture, y + kNoPicture));
        }
        if (!closes) continue;
        const bool overIt = over && overClose_;
        if (overIt) {
            const float round = manner_.dock ? kCloseSide / 2 : 4.0f;
            brush->SetColor(manner_.dock ? D2D1::ColorF(theme.ink, theme.hover) : D2D1::ColorF(0xC42B1C, 1.0f));
            target->FillRoundedRectangle(D2D1::RoundedRect(Rect(close), round, round), brush);
        }
        const float x = (close.left + close.right) / 2, y = (close.top + close.bottom) / 2;
        brush->SetColor(manner_.dock ? D2D1::ColorF(theme.ink, over ? theme.text : theme.quiet)
                                     : D2D1::ColorF(overIt ? 0xFFFFFF : theme.ink, 0.95f));  // white on the red
        target->DrawLine(D2D1::Point2F(x - 4.0f, y - 4.0f), D2D1::Point2F(x + 4.0f, y + 4.0f), brush, 1.2f);
        target->DrawLine(D2D1::Point2F(x - 4.0f, y + 4.0f), D2D1::Point2F(x + 4.0f, y - 4.0f), brush, 1.2f);
    }
}

// The frame is the compositor's and the pictures are DWM's, so both are faded.
void Preview::Strengthen(float strength) {
    DWM_THUMBNAIL_PROPERTIES properties = {};
    properties.dwFlags = DWM_TNP_OPACITY;
    properties.opacity = static_cast<BYTE>(std::lround(strength * 255));
    for (const Card& card : cards_)
        if (card.thumbnail) DwmUpdateThumbnailProperties(card.thumbnail, &properties);
}

void Preview::GiveBack(Card& card) {
    if (!card.thumbnail) return;
#ifdef TBF_TEST
    if (loseOne_) {  // the canary: one thumbnail is never given back
        loseOne_ = false;
        card.thumbnail = nullptr;
        return;
    }
    --g_registered;
#endif
    DwmUnregisterThumbnail(card.thumbnail);
    card.thumbnail = nullptr;
}

// Gives the thumbnails and the icon back. Needs no window: ours may already have gone with its owner.
void Preview::Drop() {
    for (Card& card : cards_) GiveBack(card);
    cards_.clear();
    cards_.shrink_to_fit();
    icons_.Clear();
    hover_ = -1;
}

bool Preview::Keeps(POINT screen) const {
    if (!shown_) return false;
    RECT near_ = Bubble();
    InflateRect(&near_, 4, 6);
    return PtInRect(&near_, screen) || PtInRect(&cell_, screen);
}

int Preview::CardAt(float x, float y) const {
    for (size_t i = 0; i < cards_.size(); ++i)
        if (cards_[i].at.all.Has(x, y)) return static_cast<int>(i);
    return -1;
}

LRESULT Preview::Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    const float x = GET_X_LPARAM(lParam) / scale_ - kShade, y = GET_Y_LPARAM(lParam) / scale_ - kShade;
    switch (message) {
        case WM_MOUSEMOVE: {
            if (!tracking_) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
                tracking_ = TrackMouseEvent(&track) != FALSE;
            }
            const int card = CardAt(x, y);
            const bool close = card >= 0 && cards_[card].close.Has(x, y);
            if (card != hover_ || close != overClose_) {
                hover_ = card;
                overClose_ = close;
                Paint();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            tracking_ = false;
            if (shown_ && hover_ != -1) {
                hover_ = -1;
                Paint();
            }
            return 0;
        case WM_LBUTTONUP:
        case WM_MBUTTONUP: {
            const int card = CardAt(x, y);
            if (card < 0 || (message == WM_MBUTTONUP && !manner_.middleCloses)) return 0;
            const HWND chosen = cards_[card].window;
            if (message == WM_LBUTTONUP && !cards_[card].close.Has(x, y)) {
                PostMessageW(GetWindow(window, GW_OWNER), kPreviewChose, reinterpret_cast<WPARAM>(chosen), 0);
                return 0;
            }
            // As the title bar's close button would; the program may still ask about unsaved work.
            PostMessageW(chosen, WM_SYSCOMMAND, SC_CLOSE, 0);
            GiveBack(cards_[card]);
            cards_.erase(cards_.begin() + card);
            hover_ = -1;
            if (cards_.empty()) Hide();
            else Arrange();
            return 0;
        }
    }
    return Layer::Handle(window, message, wParam, lParam);
}

}  // namespace tbf
