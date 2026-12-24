#include "preview.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "../common/words.h"
#include "layout.h"
#include "log.h"
#include "motion.h"
#include "theme.h"

using Microsoft::WRL::ComPtr;

namespace tbf {
namespace {

constexpr wchar_t kClass[] = L"TaskbarFolders.Preview";
constexpr UINT_PTR kFadeTimer = 1;
constexpr DWORD kFadeMs = 130;

// In units.
constexpr float kShade = 14.0f;  // room around the bubble for its shadow
constexpr float kEdge = 8.0f;    // inside the bubble
constexpr float kBetween = 4.0f;
constexpr float kCard = 200.0f;  // a card's width, as wide as the taskbar's
constexpr float kLeast = 112.0f;
constexpr float kHead = 30.0f;   // icon, title, close button
constexpr float kPicture = 112.0f;
constexpr float kCardHeight = kHead + kPicture + 8.0f;

#ifdef TBF_TEST
long g_registered;
#endif

LRESULT CALLBACK PreviewProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
    Preview* const preview = reinterpret_cast<Preview*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!preview) return DefWindowProcW(window, message, wParam, lParam);
    __try {
        return preview->Handle(window, message, wParam, lParam);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        preview->Fault();
        return 0;
    }
}

}  // namespace

bool Preview::Register(HINSTANCE instance) {
    WNDCLASSEXW windowClass = {sizeof(windowClass)};
    windowClass.lpfnWndProc = PreviewProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kClass;
    return RegisterClassExW(&windowClass) != 0;
}

void Preview::Unregister(HINSTANCE instance) {
    UnregisterClassW(kClass, instance);
}

#ifdef TBF_TEST
long Preview::Registered() {
    return g_registered;
}
#endif

bool Preview::CreateWindowAndVisuals(HINSTANCE instance, HWND owner, const Tools& tools) {
    tools_ = tools;
    if (window_) return true;
    window_ = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, kClass,
                              L"Taskbar Folders windows", WS_POPUP, 0, 0, 1, 1, owner, nullptr, instance, this);
    if (!window_) return false;
    // Not mirrored on a right-to-left Windows, as the panel is not.
    SetWindowLongPtrW(window_, GWL_EXSTYLE, GetWindowLongPtrW(window_, GWL_EXSTYLE) & ~WS_EX_LAYOUTRTL);
    HRESULT hr = tools.composition->CreateTargetForHwnd(window_, TRUE, &target_);
    if (SUCCEEDED(hr)) hr = tools.composition->CreateVisual(&visual_);
    if (SUCCEEDED(hr)) hr = tools.composition->CreateEffectGroup(&fade_);
    if (SUCCEEDED(hr)) hr = visual_->SetEffect(fade_.Get());
    if (SUCCEEDED(hr)) hr = target_->SetRoot(visual_.Get());
    if (SUCCEEDED(hr))
        hr = tools.dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f, words::Language(),
                                            &title_);
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(hr)) hr = tools.dwrite->CreateEllipsisTrimmingSign(title_.Get(), &ellipsis);
    if (SUCCEEDED(hr)) {
        const DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        title_->SetTrimming(&trimming, ellipsis.Get());
        title_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        title_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (FAILED(hr)) {
        Log(L"preview: setup failed (0x%08lX)", hr);
        Release();
    }
    return SUCCEEDED(hr);
}

bool Preview::Show(HINSTANCE instance, HWND owner, const Tools& tools, const std::vector<HWND>& windows,
                   const std::wstring& icon, const RECT& cell, const RECT& monitor, float scale) {
    Hide();
    if (windows.empty() || !CreateWindowAndVisuals(instance, owner, tools)) return false;
    icon_ = icon;
    cell_ = cell;
    monitor_ = monitor;
    scale_ = scale;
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
    since_ = GetTickCount64();
    Arrange();
    if (cards_.empty()) return false;
    fading_ = motion::Wanted();
    SetStrength(fading_ ? 0.0f : 1.0f);
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    if (fading_) SetTimer(window_, kFadeTimer, 15, nullptr);
    return true;
}

// Places the cards in a row above the icon, narrower when there are many, and no more of them than
// the monitor is wide.
void Preview::Arrange() {
    const float room = (monitor_.right - monitor_.left) / scale_ - 2 * (kEdge + 8.0f);
    int count = static_cast<int>(cards_.size());
    const int most = static_cast<int>((room + kBetween) / (kLeast + kBetween));
    if (count > most && most > 0) {
        for (int i = most; i < count; ++i) Forget(cards_[i]);
        cards_.resize(most);
        count = most;
    }
    const float wide = (std::min)(kCard, (room - (count - 1) * kBetween) / count);
    const auto px = [this](float units) { return static_cast<LONG>(std::lround(units * scale_)); };
    size_ = {px(2 * (kShade + kEdge) + count * wide + (count - 1) * kBetween),
             px(2 * (kShade + kEdge) + kCardHeight)};

    for (int i = 0; i < count; ++i) {
        Card& card = cards_[i];
        const float left = kShade + kEdge + i * (wide + kBetween), top = kShade + kEdge;
        card.area = {px(left), px(top), px(left + wide), px(top + kCardHeight)};
        card.close = {px(left + wide - 27.0f), px(top + 4.0f), px(left + wide - 5.0f), px(top + 26.0f)};
        if (!card.thumbnail) continue;
        // As large as fits, in the program's own proportions, never larger than the window itself.
        SIZE source = {};
        const float boxWidth = (wide - 16.0f) * scale_, boxHeight = kPicture * scale_;
        DWM_THUMBNAIL_PROPERTIES properties = {};
        properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE;
        if (SUCCEEDED(DwmQueryThumbnailSourceSize(card.thumbnail, &source)) && source.cx > 0 && source.cy > 0) {
            const float fit = (std::min)({boxWidth / source.cx, boxHeight / source.cy, 1.0f});
            const LONG width = std::lround(source.cx * fit), height = std::lround(source.cy * fit);
            const LONG x = (card.area.left + card.area.right - width) / 2;
            const LONG y = px(top + kHead) + (std::lround(boxHeight) - height) / 2;
            properties.rcDestination = {x, y, x + width, y + height};
            properties.fVisible = TRUE;
        }
        DwmUpdateThumbnailProperties(card.thumbnail, &properties);
    }

    // Centred over the icon and kept on the monitor; below the icon when there is no room above.
    const LONG shade = px(kShade), margin = px(8.0f);
    LONG x = (cell_.left + cell_.right - size_.cx) / 2;
    x = (std::max)(x, monitor_.left + margin - shade);
    x = (std::min)(x, monitor_.right - margin + shade - size_.cx);
    LONG y = cell_.top - px(2.0f) - size_.cy + shade;
    if (y + shade < monitor_.top + margin) y = cell_.bottom + px(2.0f) - shade;
    SetWindowPos(window_, HWND_TOPMOST, x, y, size_.cx, size_.cy, SWP_NOACTIVATE);
    if (!Paint()) Hide();
}

bool Preview::Paint() {
    HRESULT hr = S_OK;
    if (!surface_ || surfaceSize_.cx < size_.cx || surfaceSize_.cy < size_.cy) {
        const SIZE wanted = {(std::max)(size_.cx, surfaceSize_.cx), (std::max)(size_.cy, surfaceSize_.cy)};
        surface_.Reset();
        surfaceSize_ = {};
        hr = tools_.composition->CreateSurface(wanted.cx, wanted.cy, DXGI_FORMAT_B8G8R8A8_UNORM,
                                               DXGI_ALPHA_MODE_PREMULTIPLIED, &surface_);
        if (SUCCEEDED(hr)) surfaceSize_ = wanted;
    }
    ComPtr<ID2D1DeviceContext> context;
    POINT offset = {};
    if (SUCCEEDED(hr)) hr = surface_->BeginDraw(nullptr, IID_PPV_ARGS(&context), &offset);
    if (FAILED(hr)) {
        Log(L"preview: could not draw (0x%08lX)", hr);
        return false;
    }
    const float left = static_cast<float>(offset.x), top = static_cast<float>(offset.y);
    context->SetDpi(96.0f, 96.0f);
    context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    context->PushAxisAlignedClip(D2D1::RectF(left, top, left + surfaceSize_.cx, top + surfaceSize_.cy),
                                 D2D1_ANTIALIAS_MODE_ALIASED);
    context->Clear(D2D1::ColorF(0, 0.0f));
    context->SetTransform(D2D1::Matrix3x2F::Scale(scale_, scale_) * D2D1::Matrix3x2F::Translation(left, top));

    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1Factory> factory;
    context->GetFactory(&factory);
    ComPtr<ID2D1RoundedRectangleGeometry> outline;
    hr = context->CreateSolidColorBrush(D2D1::ColorF(0), &brush);
    if (SUCCEEDED(hr))
        hr = factory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(kShade + 0.5f, kShade + 0.5f, size_.cx / scale_ - kShade - 0.5f,
                                          size_.cy / scale_ - kShade - 0.5f),
                              10.0f, 10.0f),
            &outline);
    if (SUCCEEDED(hr)) {
        DrawBubbleShadow(context.Get(), outline.Get(), brush.Get());
        brush->SetColor(BubbleFill());
        context->FillGeometry(outline.Get(), brush.Get());
        brush->SetColor(BubbleLine());
        context->DrawGeometry(outline.Get(), brush.Get(), 1.0f);
    }

    const UINT iconPixels = static_cast<UINT>(std::lround(16.0f * scale_));
    ID2D1Bitmap* const icon =
        icon_.empty() || FAILED(hr) ? nullptr : icons_.Get(context.Get(), tools_.wic, icon_, iconPixels);
    const auto units = [this](const RECT& area) {
        return D2D1::RectF(area.left / scale_, area.top / scale_, area.right / scale_, area.bottom / scale_);
    };
    for (size_t i = 0; SUCCEEDED(hr) && i < cards_.size(); ++i) {
        const Card& card = cards_[i];
        const D2D1_RECT_F area = units(card.area);
        const bool over = static_cast<int>(i) == hover_;
        if (over) {
            brush->SetColor(D2D1::ColorF(Colours().ink, 0.09f));
            context->FillRoundedRectangle(D2D1::RoundedRect(area, 6.0f, 6.0f), brush.Get());
        }
        float textLeft = area.left + 8.0f;
        if (icon) {
            context->DrawBitmap(icon, D2D1::RectF(textLeft, area.top + 7.0f, textLeft + 16.0f, area.top + 23.0f));
            textLeft += 22.0f;
        }
        brush->SetColor(D2D1::ColorF(Colours().ink, 0.94f));
        const float textRight = area.right - (over ? 30.0f : 8.0f);
        context->DrawText(card.title.c_str(), static_cast<UINT32>(card.title.size()), title_.Get(),
                          D2D1::RectF(textLeft, area.top + 2.0f, textRight, area.top + 28.0f), brush.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if (!over) continue;
        const D2D1_RECT_F close = units(card.close);
        if (overClose_) {
            brush->SetColor(D2D1::ColorF(0xC42B1C, 1.0f));
            context->FillRoundedRectangle(D2D1::RoundedRect(close, 4.0f, 4.0f), brush.Get());
        }
        const float x = (close.left + close.right) / 2, y = (close.top + close.bottom) / 2;
        brush->SetColor(D2D1::ColorF(overClose_ ? 0xFFFFFF : Colours().ink, 0.95f));  // white on the red
        context->DrawLine(D2D1::Point2F(x - 4.0f, y - 4.0f), D2D1::Point2F(x + 4.0f, y + 4.0f), brush.Get(), 1.2f);
        context->DrawLine(D2D1::Point2F(x - 4.0f, y + 4.0f), D2D1::Point2F(x + 4.0f, y - 4.0f), brush.Get(), 1.2f);
    }
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    context->PopAxisAlignedClip();
    const HRESULT ended = surface_->EndDraw();
    if (FAILED(hr) || FAILED(ended)) {
        Log(L"preview: drawing failed (0x%08lX, 0x%08lX)", hr, ended);
        return false;
    }
    visual_->SetContent(surface_.Get());
    tools_.composition->Commit();
    return true;
}

// The frame is the compositor's and the pictures are DWM's, so both are faded from here.
void Preview::SetStrength(float strength) {
    if (!fade_) return;
    fade_->SetOpacity(strength);
    DWM_THUMBNAIL_PROPERTIES properties = {};
    properties.dwFlags = DWM_TNP_OPACITY;
    properties.opacity = static_cast<BYTE>(std::lround(strength * 255));
    for (const Card& card : cards_)
        if (card.thumbnail) DwmUpdateThumbnailProperties(card.thumbnail, &properties);
    tools_.composition->Commit();
}

void Preview::Forget(Card& card) {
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
    for (Card& card : cards_) Forget(card);
    cards_.clear();
    cards_.shrink_to_fit();
    icons_.Clear();
    hover_ = -1;
}

void Preview::Hide() {
    Drop();
    if (!window_) {
        shown_ = false;
        return;
    }
    KillTimer(window_, kFadeTimer);
    fading_ = false;
    if (!shown_) return;
    shown_ = false;
    ShowWindow(window_, SW_HIDE);
    if (visual_) visual_->SetContent(nullptr);
    tools_.composition->Commit();
}

void Preview::Release() {
    Hide();
    title_.Reset();
    surface_.Reset();
    fade_.Reset();
    visual_.Reset();
    target_.Reset();
    surfaceSize_ = {};
    if (window_) DestroyWindow(window_);
    window_ = nullptr;
}

void Preview::Fault() {
    Log(L"preview: contained a fault");
    Drop();
    shown_ = false;
    if (window_) ShowWindow(window_, SW_HIDE);
}

RECT Preview::Bubble() const {
    RECT area = {};
    GetWindowRect(window_, &area);
    const LONG shade = std::lround(kShade * scale_);
    InflateRect(&area, -shade, -shade);
    return area;
}

bool Preview::Covers(POINT screen) const {
    if (!shown_) return false;
    const RECT bubble = Bubble();
    return PtInRect(&bubble, screen) != FALSE;
}

bool Preview::Keeps(POINT screen) const {
    if (!shown_) return false;
    RECT near_ = Bubble();
    InflateRect(&near_, 4, 6);
    return PtInRect(&near_, screen) || PtInRect(&cell_, screen);
}

int Preview::CardAt(POINT point) const {
    for (size_t i = 0; i < cards_.size(); ++i)
        if (PtInRect(&cards_[i].area, point)) return static_cast<int>(i);
    return -1;
}

LRESULT Preview::Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    const POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    switch (message) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;  // the panel keeps the focus, and so stays
        case WM_NCHITTEST: {  // only the bubble takes the mouse, not the shadow around it
            const RECT bubble = Bubble();
            return PtInRect(&bubble, point) ? HTCLIENT : HTTRANSPARENT;
        }
        case WM_MOUSEMOVE: {
            if (!tracking_) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
                tracking_ = TrackMouseEvent(&track) != FALSE;
            }
            const int card = CardAt(point);
            const bool close = card >= 0 && PtInRect(&cards_[card].close, point);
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
            const int card = CardAt(point);
            if (card < 0) return 0;
            const HWND chosen = cards_[card].window;
            if (message == WM_LBUTTONUP && !PtInRect(&cards_[card].close, point)) {
                PostMessageW(GetWindow(window, GW_OWNER), kPreviewChose, reinterpret_cast<WPARAM>(chosen), 0);
                return 0;
            }
            // As the title bar's close button would; the program may still ask about unsaved work.
            PostMessageW(chosen, WM_SYSCOMMAND, SC_CLOSE, 0);
            Forget(cards_[card]);
            cards_.erase(cards_.begin() + card);
            hover_ = -1;
            if (cards_.empty()) Hide();
            else Arrange();
            return 0;
        }
        case WM_TIMER:
            if (wParam == kFadeTimer) {
                const float part = static_cast<float>(GetTickCount64() - since_) / kFadeMs;
                SetStrength(part < 1.0f ? part : 1.0f);
                if (part >= 1.0f) {
                    KillTimer(window, kFadeTimer);
                    fading_ = false;
                }
            }
            return 0;
        case WM_CLOSE: Hide(); return 0;
        case WM_NCDESTROY:
            if (window_ == window) window_ = nullptr;  // destroyed with the panel that owns it
            break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}  // namespace tbf
