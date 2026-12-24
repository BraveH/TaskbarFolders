#include "menu.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "../common/words.h"
#include "layout.h"
#include "log.h"
#include "theme.h"

using Microsoft::WRL::ComPtr;

namespace tbf {
namespace {

constexpr DWORD kFadeMs = 120;
constexpr float kRise = 6.0f;
constexpr float kMargin = 8.0f;  // to the edges of the screen

}  // namespace

HRESULT Menu::Prepare() {
    const auto make = [this](ComPtr<IDWriteTextFormat>& format, float size, DWRITE_FONT_WEIGHT weight) {
        HRESULT hr = tools_.dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                     DWRITE_FONT_STRETCH_NORMAL, size, words::Language(), &format);
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(hr)) hr = tools_.dwrite->CreateEllipsisTrimmingSign(format.Get(), &ellipsis);
        if (FAILED(hr)) return hr;
        const DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        format->SetTrimming(&trimming, ellipsis.Get());
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    };
    HRESULT hr = make(text_, 13.0f, DWRITE_FONT_WEIGHT_NORMAL);
    if (SUCCEEDED(hr)) hr = make(strong_, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    if (SUCCEEDED(hr)) hr = make(title_, 12.0f, DWRITE_FONT_WEIGHT_NORMAL);
    return hr;
}

void Menu::Forget() {
    text_.Reset();
    strong_.Reset();
    title_.Reset();
}

void Menu::Drop() {
    icons_.Clear();
    always_.clear();
    rows_.clear();
    sections_.clear();
    always_.shrink_to_fit();
    rows_.shrink_to_fit();
    sections_.shrink_to_fit();
    picked_ = -1;
}

bool Menu::Show(HINSTANCE instance, HWND owner, const Tools& tools, std::vector<rows::Row> always, const Where& where) {
    Hide();
    if (always.empty() || !Create(instance, owner, tools)) return false;
    ++token_;
    always_ = std::move(always);
    where_ = where;
    cell_ = where.cell ? *where.cell : RECT();
    where_.cell = where.cell ? &cell_ : nullptr;
    scale_ = where.scale;
    GetCursorPos(&moved_);
    const DWRITE_READING_DIRECTION direction = where.mirrored ? DWRITE_READING_DIRECTION_RIGHT_TO_LEFT : DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
    for (const auto& format : {text_, strong_, title_}) format->SetReadingDirection(direction);
    shown_ = true;
    if (!Arrange()) return false;
    Appear(kFadeMs, where_.dock ? kRise : 0);
    return true;
}

void Menu::Add(std::vector<rows::Section> sections) {
    if (!shown_) return;
    const int command = picked_ >= 0 ? rows_[picked_].command : 0;
    sections_ = std::move(sections);
    picked_ = -1;
    if (!Arrange()) return;
    for (size_t i = 0; command && i < rows_.size(); ++i)
        if (rows_[i].command == command) picked_ = static_cast<int>(i);
    if (picked_ >= 0) Paint();
}

float Menu::Widest() {
    const rows::Style& style = Style();
    if (style.least == style.most) return style.most;
    float widest = 0;
    for (const rows::Row& row : rows_) {
        ComPtr<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS size = {};
        if (row.kind == rows::Row::Kind::Line) continue;
        if (SUCCEEDED(tools_.dwrite->CreateTextLayout(row.text.c_str(), static_cast<UINT32>(row.text.size()),
                                                      row.strong ? strong_.Get() : text_.Get(), 10000.0f, style.row, &layout)) &&
            SUCCEEDED(layout->GetMetrics(&size)))
            widest = (std::max)(widest, size.widthIncludingTrailingWhitespace);
    }
    const float around = 2 * (style.pad + style.inset) + rows::kPicture + style.between + 14.0f;
    return (std::clamp)(std::ceil(widest + around), style.least, style.most);
}

bool Menu::Arrange() {
    const rows::Style& style = Style();
    const RECT& monitor = where_.monitor;
    const LONG margin = Pixels(kMargin), icon = Pixels(metrics::kIconTop - style.gap);
    const float room = (where_.cell ? cell_.top + icon - monitor.top - margin : monitor.bottom - monitor.top - 2 * margin) / scale_;
    rows_ = rows::Compose(sections_, always_, style, room);
    width_ = Widest();
    const float height = rows::Height(rows_, style);
    const LONG wide = Pixels(width_), tall = Pixels(height);
    LONG x = 0, y = 0;
    if (where_.cell) {
        x = (cell_.left + cell_.right - wide) / 2;
        y = cell_.top + icon - tall;
        if (y < monitor.top + margin) y = cell_.bottom + Pixels(2.0f);
    } else {
        x = where_.mirrored ? where_.at.x - wide : where_.at.x;
        if (x + wide > monitor.right - margin) x = where_.at.x - wide;
        if (x < monitor.left + margin) x = where_.at.x;
        y = where_.at.y;
        if (y + tall > monitor.bottom - margin) y = where_.at.y - tall;
    }
    x = (std::max)((std::min)(x, monitor.right - margin - wide), monitor.left + margin);
    y = (std::max)((std::min)(y, monitor.bottom - margin - tall), monitor.top + margin);
    if (Place(x, y, width_, height, Rounded(style.corner))) return true;
    Hide();
    return false;
}

void Menu::Draw(ID2D1DeviceContext* target, ID2D1SolidColorBrush* brush) {
    const rows::Style& style = Style();
    const Theme& theme = Colours();
    const bool contrast = theme.line >= 1.0f;
    const float left = style.pad, right = width_ - style.pad;
    float top = style.pad;
    for (size_t i = 0; i < rows_.size(); ++i) {
        const rows::Row& row = rows_[i];
        const float bottom = top + rows::HeightOf(row, style), middle = (top + bottom) / 2;
        const D2D1_COLOR_F ink = D2D1::ColorF(theme.ink, contrast ? 1.0f : theme.text);
        if (row.kind == rows::Row::Kind::Line) {
            brush->SetColor(D2D1::ColorF(theme.ink, contrast ? 1.0f : theme.rule));
            target->FillRectangle(D2D1::RectF(left + style.side, middle - 0.5f, right - style.side, middle + 0.5f), brush);
        } else if (row.kind == rows::Row::Kind::Title) {
            brush->SetColor(D2D1::ColorF(theme.ink, contrast ? 1.0f : theme.quiet));
            target->DrawText(row.text.c_str(), static_cast<UINT32>(row.text.size()), title_.Get(),
                             D2D1::RectF(left + style.inset, top + 6.0f, right - style.inset, bottom - 1.0f), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        } else {
            const bool picked = static_cast<int>(i) == picked_;
            brush->SetColor(contrast ? D2D1::ColorF(theme.accent, 1.0f) : D2D1::ColorF(theme.ink, theme.hover));
            if (picked) target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(left, top, right, bottom), RoundedRow(style.rowCorner), RoundedRow(style.rowCorner)), brush);
            brush->SetColor(picked && contrast ? D2D1::ColorF(theme.onAccent, 1.0f) : ink);
            const float lead = where_.mirrored ? right - style.inset - rows::kPicture : left + style.inset;
            ID2D1Bitmap* const picture =
                row.picture.empty() ? nullptr
                                    : icons_.Get(target, tools_.wic, row.picture, static_cast<UINT>(std::lround(rows::kPicture * scale_)));
            if (picture)
                target->DrawBitmap(picture, D2D1::RectF(lead, middle - rows::kPicture / 2, lead + rows::kPicture, middle + rows::kPicture / 2));
            else
                DrawSign(target, row.sign, lead + (rows::kPicture - rows::kSign) / 2, middle - rows::kSign / 2, rows::kSign, brush);
            const float text = rows::kPicture + style.between;
            const D2D1_RECT_F place = where_.mirrored ? D2D1::RectF(left + style.inset, top, lead - style.between, bottom)
                                                      : D2D1::RectF(lead + text, top, right - style.inset, bottom);
            target->DrawText(row.text.c_str(), static_cast<UINT32>(row.text.size()), row.strong ? strong_.Get() : text_.Get(), place, brush,
                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        top = bottom;
    }
}

RECT Menu::Area(int row) const {
    const RECT bubble = Bubble();
    const float top = rows::TopOf(rows_, Style(), row);
    const LONG pad = Pixels(Style().pad);
    return {bubble.left + pad, bubble.top + Pixels(top), bubble.right - pad, bubble.top + Pixels(top + rows::HeightOf(rows_[row], Style()))};
}

int Menu::RowAt(POINT screen) const {
    if (!Covers(screen)) return -1;
    return rows::At(rows_, Style(), (screen.y - Bubble().top) / scale_);
}

void Menu::Pick(int row) {
    if (!shown_ || row == picked_ || row >= static_cast<int>(rows_.size())) return;
    picked_ = row;
    Paint();
}

void Menu::Choose(int row) {
    if (!shown_ || row < 0 || row >= static_cast<int>(rows_.size()) || rows_[row].kind != rows::Row::Kind::Entry) return;
    PostMessageW(GetWindow(window_, GW_OWNER), kMenuChose, rows_[row].command, token_);
}

bool Menu::Key(WPARAM key, bool shift) {
    switch (key) {
        case VK_DOWN: Pick(rows::Next(rows_, picked_, true)); return true;
        case VK_UP: Pick(rows::Next(rows_, picked_, false)); return true;
        case VK_TAB: Pick(rows::Next(rows_, picked_, !shift)); return true;
        case VK_HOME: Pick(rows::Next(rows_, -1, true)); return true;
        case VK_END: Pick(rows::Next(rows_, -1, false)); return true;
        case VK_RETURN:
        case VK_SPACE: Choose(picked_); return true;
    }
    return false;
}

void Menu::Letter(wchar_t letter) {
    const auto [row, only] = rows::Beginning(rows_, picked_, letter);
    if (row < 0) return;
    Pick(row);
    if (only) Choose(row);
}

LRESULT Menu::Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_MOUSEMOVE: {
            POINT cursor = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(window, &cursor);
            if (!tracking_) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
                tracking_ = TrackMouseEvent(&track) != FALSE;
            }
            if (cursor.x == moved_.x && cursor.y == moved_.y) return 0;
            moved_ = cursor;
            Pick(RowAt(cursor));
            return 0;
        }
        case WM_MOUSELEAVE:
            tracking_ = false;
            Pick(-1);
            return 0;
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: {
            POINT cursor = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(window, &cursor);
            Choose(RowAt(cursor));
            return 0;
        }
    }
    return Layer::Handle(window, message, wParam, lParam);
}

}  // namespace tbf
