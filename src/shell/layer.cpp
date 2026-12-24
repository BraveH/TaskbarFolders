#include "layer.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "draw.h"
#include "log.h"
#include "motion.h"

using Microsoft::WRL::ComPtr;

namespace tbf {
namespace {

constexpr UINT_PTR kFadeTimer = 1;

LRESULT CALLBACK LayerProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
    Layer* const layer = reinterpret_cast<Layer*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!layer) return DefWindowProcW(window, message, wParam, lParam);
    __try {
        return layer->Handle(window, message, wParam, lParam);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        layer->Fault();
        return 0;
    }
}

}  // namespace

bool Layer::Register(HINSTANCE instance) {
    bool registered = true;
    for (const wchar_t* name : {kPreviewClass, kMenuClass}) {
        WNDCLASSEXW windowClass = {sizeof(windowClass)};
        windowClass.lpfnWndProc = LayerProc;
        windowClass.hInstance = instance;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = name;
        registered = RegisterClassExW(&windowClass) != 0 && registered;
    }
    return registered;
}

void Layer::Unregister(HINSTANCE instance) {
    for (const wchar_t* name : {kPreviewClass, kMenuClass}) UnregisterClassW(name, instance);
}

bool Layer::Create(HINSTANCE instance, HWND owner, const Tools& tools) {
    tools_ = tools;
    if (window_) return true;
    window_ = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, className_,
                              L"Taskbar Folders windows", WS_POPUP, 0, 0, 1, 1, owner, nullptr, instance, this);
    if (!window_) return false;
    // Not mirrored on a right-to-left Windows, as the panel is not.
    SetWindowLongPtrW(window_, GWL_EXSTYLE, GetWindowLongPtrW(window_, GWL_EXSTYLE) & ~WS_EX_LAYOUTRTL);
    HRESULT hr = tools.composition->CreateTargetForHwnd(window_, TRUE, &target_);
    if (SUCCEEDED(hr)) hr = tools.composition->CreateVisual(&visual_);
    if (SUCCEEDED(hr)) hr = tools.composition->CreateEffectGroup(&effects_);
    if (SUCCEEDED(hr)) hr = visual_->SetEffect(effects_.Get());
    if (SUCCEEDED(hr)) hr = target_->SetRoot(visual_.Get());
    if (SUCCEEDED(hr)) hr = Prepare();
    if (FAILED(hr)) {
        Log(L"layer: setup failed (0x%08lX)", hr);
        Release();
    }
    return SUCCEEDED(hr);
}

LONG Layer::Pixels(float units) const {
    return static_cast<LONG>(std::lround(units * scale_));
}

bool Layer::Place(LONG left, LONG top, float width, float height, float corner) {
    width_ = width;
    height_ = height;
    corner_ = corner;
    size_ = {Pixels(2 * kShade + width), Pixels(2 * kShade + height)};
    const LONG shade = Pixels(kShade);
    SetWindowPos(window_, HWND_TOPMOST, left - shade, top - shade, size_.cx, size_.cy, SWP_NOACTIVATE);
    return Paint();
}

bool Layer::Paint() {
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
        Log(L"layer: could not draw (0x%08lX)", hr);
        return false;
    }
    const float left = static_cast<float>(offset.x), top = static_cast<float>(offset.y);
    context->SetDpi(96.0f, 96.0f);
    context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    context->PushAxisAlignedClip(D2D1::RectF(left, top, left + surfaceSize_.cx, top + surfaceSize_.cy),
                                 D2D1_ANTIALIAS_MODE_ALIASED);
    context->Clear(D2D1::ColorF(0, 0.0f));
    const float shade = static_cast<float>(Pixels(kShade));  // the bubble's corner is on a whole pixel
    context->SetTransform(D2D1::Matrix3x2F::Scale(scale_, scale_) * D2D1::Matrix3x2F::Translation(left + shade, top + shade));

    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<ID2D1Factory> factory;
    context->GetFactory(&factory);
    ComPtr<ID2D1RoundedRectangleGeometry> outline;
    hr = context->CreateSolidColorBrush(D2D1::ColorF(0), &brush);
    if (SUCCEEDED(hr))
        hr = factory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, width_ - 0.5f, height_ - 0.5f), corner_, corner_), &outline);
    if (SUCCEEDED(hr)) {
        DrawBubbleShadow(context.Get(), outline.Get(), brush.Get());
        brush->SetColor(BubbleFill());
        context->FillGeometry(outline.Get(), brush.Get());
        brush->SetColor(BubbleLine());
        context->DrawGeometry(outline.Get(), brush.Get(), 1.0f);
        Draw(context.Get(), brush.Get());
    }
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    context->PopAxisAlignedClip();
    const HRESULT ended = surface_->EndDraw();
    if (FAILED(hr) || FAILED(ended)) {
        Log(L"layer: drawing failed (0x%08lX, 0x%08lX)", hr, ended);
        return false;
    }
    visual_->SetContent(surface_.Get());
    tools_.composition->Commit();
    return true;
}

void Layer::Appear(DWORD fade, float rise) {
    fade_ = motion::Wanted() ? fade : 0;
    rise_ = fade_ ? rise : 0;
    fading_ = fade_ != 0;
    since_ = GetTickCount64();
    SetStrength(fading_ ? 0.0f : 1.0f);
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    if (fading_) SetTimer(window_, kFadeTimer, 15, nullptr);
}

void Layer::SetStrength(float strength) {
    if (!effects_) return;
    effects_->SetOpacity(strength);
    visual_->SetOffsetY(static_cast<float>(Pixels(rise_ * (1.0f - strength))));
    Strengthen(strength);
    tools_.composition->Commit();
}

void Layer::Hide() {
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

void Layer::Release() {
    Hide();
    Forget();
    surface_.Reset();
    effects_.Reset();
    visual_.Reset();
    target_.Reset();
    surfaceSize_ = {};
    if (window_) DestroyWindow(window_);
    window_ = nullptr;
}

void Layer::Fault() {
    Log(L"layer: contained a fault");
    Drop();
    shown_ = false;
    if (window_) ShowWindow(window_, SW_HIDE);
}

RECT Layer::Bubble() const {
    RECT area = {};
    GetWindowRect(window_, &area);
    const LONG shade = Pixels(kShade);
    InflateRect(&area, -shade, -shade);
    return area;
}

bool Layer::Covers(POINT screen) const {
    if (!shown_) return false;
    const RECT bubble = Bubble();
    return PtInRect(&bubble, screen) != FALSE;
}

LRESULT Layer::Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;  // the panel keeps the focus, and so stays
        case WM_NCHITTEST: {  // only the bubble takes the mouse, not the shadow around it
            const RECT bubble = Bubble();
            return PtInRect(&bubble, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}) ? HTCLIENT : HTTRANSPARENT;
        }
        case WM_TIMER:
            if (wParam == kFadeTimer) {
                const float part = static_cast<float>(GetTickCount64() - since_) / (std::max)(fade_, 1ul);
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
