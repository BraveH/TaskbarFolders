#include "panel.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <imm.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwctype>
#include <memory>

#include "../common/util.h"
#include "../common/run.h"
#include "apps.h"
#include "chrome.h"
#include "config.h"
#include "draw.h"
#include "hold.h"
#include "theme.h"
#include "launch.h"
#include "layout.h"
#include "log.h"
#include "motion.h"
#include "pins.h"
#include "preview.h"

using Microsoft::WRL::ComPtr;

namespace tbf::panel {
namespace {

constexpr UINT kToggleMessage = WM_APP + 1;
constexpr UINT kQuitMessage = WM_APP + 2;
constexpr UINT kRefocusMessage = WM_APP + 4;  // WM_APP + 3 is kQueryMessage
constexpr UINT_PTR kOpenTimer = 1;    // the open waits until the taskbar has finished the click
constexpr UINT_PTR kWatchTimer = 4;   // clicks elsewhere while the panel does not have the focus
constexpr UINT_PTR kTypeTimer = 5;    // typed letters are forgotten
constexpr UINT_PTR kProbeTimer = 6;   // records whether an auto-hidden taskbar stayed up
constexpr UINT_PTR kHoverTimer = 7;   // the pointer has rested on a program: show its windows
constexpr UINT_PTR kLingerTimer = 8;  // while they are shown: has the pointer left them?
constexpr UINT_PTR kJumpTimer = 9;    // the right-click list was asked for: did it come?
constexpr UINT kJumpWaitMs = 2500;    // then the plain menu is shown instead
constexpr ULONGLONG kListGoneMs = 1000;  // a list that was up, and has not been in front for this long
constexpr UINT kPinMessage = WM_APP + 11;  // wParam 0: the pins asked for are waiting
constexpr float kOpenFrom = 0.6f;        // a folder opens from this much of its size
constexpr double kUnfoldSeconds = 0.18;
constexpr UINT kFollowAfterMs = 400;     // after the opening animation, and not for a passing look
constexpr double kFollowSeconds = 0.22;  // the callout's slide after the button
constexpr size_t kMostPinsWaiting = 64;
constexpr UINT kMenuMessage = WM_APP + 10;  // the list could not be had: the plain menu
// The list sits right on the icon it belongs to, as on the taskbar, so the pointer has no way to
// go. It draws itself this far above the point it is given; in units.
constexpr float kListMargin = 13.0f;
constexpr float kListGap = 4.0f;  // between the list and the icon's top
constexpr UINT kNextPreviewMs = 90;   // moving on to another program while some are shown
constexpr ULONGLONG kLingerMs = 300;
constexpr int kNothing = -1;
constexpr int kBack = -2;
constexpr int kMostFaults = 3;
constexpr double kOpenSeconds = 0.60;   // a folder's page growing out of its icon, the bubble with it
constexpr double kCloseSeconds = 0.50;  // and drawing back in
constexpr UINT kSettleMs = 700;         // after the longest of a step's animations
constexpr float kSeed = 20.0f;          // the disc's radius at the icon, in units
constexpr int kSlideFrames = 18;        // a page's slide: this many steps, 15 ms apart
constexpr UINT kSwipeQuietMs = 130;     // a sideways swipe is over after this long without more of it
constexpr ULONGLONG kFlickMs = 300;     // a drag this short turns the page however far it went

enum MenuCommand { kMenuOpen = 1, kMenuRunAsAdmin, kMenuShow, kMenuEdit };

SRWLOCK g_pendingLock = SRWLOCK_INIT;
OpenRequest g_pending;
std::atomic<HWND> g_window{nullptr};
std::atomic<int> g_faults{0};
HANDLE g_thread;
HINSTANCE g_instance;
Options g_options;
#ifdef TBF_TEST
ULONG g_deviceReferences;
long g_recolours;  // times the graphics were recoloured, or for TBF_TEST_REMAKE made again
bool g_remakeEveryTime;
std::atomic<long> g_lose{0}, g_unable{0};  // openings to lose the device in; times it cannot be made
// TBF_TEST_LEAK: 1 surface, 2 bytes, 3 icon bitmap, 4 handle, 5 pages (each per open), 8 animation (per step),
// 9 a window picture never given back, 11 a block for every pin asked for
int g_leakOnPurpose;
#endif

struct Page {
    const Item* folder = nullptr;
    int openedFrom = kNothing;  // the parent's item this page came from
    float scroll = 0;
    int hover = kNothing;
    int selected = kNothing;
    Layout layout;
    RECT place = {};     // of the page's picture, in the window
    float calloutX = 0;  // from the panel's left edge
    std::vector<std::wstring> labels;
    std::vector<char> running;  // per item: its program has a window open
};

struct Slot {  // one of the two page pictures; two, so that one can fade into the other
    ComPtr<IDCompositionVisual2> visual;  // at the page's place; fades and zooms as one
    ComPtr<IDCompositionEffectGroup> fade;
    ComPtr<IDCompositionScaleTransform> zoom;
    // Only ever replaced by a larger one. Folders differ in size, and making a surface for each
    // step left freed video memory piling up.
    ComPtr<IDCompositionSurface> surface;
    UINT width = 0, height = 0;
    POINT at = {};  // where the picture is, in the window
};

// Back to showing the picture plainly.
void Rest(Slot& slot) {
    slot.visual->SetEffect(nullptr);
    slot.visual->SetTransform(static_cast<IDCompositionTransform*>(nullptr));
}

void Empty(Slot& slot) {
    Rest(slot);
    slot.visual->SetContent(nullptr);
}

bool PrimaryButtonDown() {
    return (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) != 0;
}

bool AnyButtonDown() {
    return (GetAsyncKeyState(VK_LBUTTON) & 0x8000) || (GetAsyncKeyState(VK_RBUTTON) & 0x8000);
}

// Which buttons are down, or have gone down and up again since this was last asked: a tap on a touchpad
// can be over before anyone looks.
constexpr int kPrimaryPress = 1, kOtherPress = 2;
int Presses() {
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    return ((GetAsyncKeyState(swapped ? VK_RBUTTON : VK_LBUTTON) & 0x8001) ? kPrimaryPress : 0) |
           ((GetAsyncKeyState(swapped ? VK_LBUTTON : VK_RBUTTON) & 0x8001) ? kOtherPress : 0);
}

bool IsTaskbar(HWND window) {
    wchar_t name[32] = {};
    GetClassNameW(window, name, ARRAYSIZE(name));
    return wcscmp(name, L"Shell_TrayWnd") == 0 || wcscmp(name, L"Shell_SecondaryTrayWnd") == 0;
}

// The taskbar on this monitor: the primary one, or one of the secondary ones.
HWND TaskbarOn(HMONITOR monitor) {
    for (const wchar_t* name : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
        for (HWND bar = FindWindowExW(nullptr, nullptr, name, nullptr); bar;
             bar = FindWindowExW(nullptr, bar, name, nullptr)) {
            DWORD process = 0;
            GetWindowThreadProcessId(bar, &process);
            if (process == GetCurrentProcessId() && MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST) == monitor)
                return bar;
        }
    }
    return nullptr;
}

class Panel {
public:
    explicit Panel(const Options& options) : options_(options) {}

    bool CreateDevices(HWND window);
    void ReleaseDevices();
    LRESULT Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void Fault(DWORD code, UINT message);

private:
    static bool IsFile(const Item& item);
    bool CanRunAsAdmin(int index);
    std::wstring WhereAt(int index);
    Page& Current() { return pages_.back(); }
    void OnToggle();
    void Open(const OpenRequest& request);
    void Abandon();
    void StandDown(const wchar_t* why);
    bool Remake();
    bool Show(const OpenRequest& request);
    void Place(Page& page);
    bool Paint(Slot& slot, Page& page);
    void Repaint();
    void SetRegion(const RECT& area);
    bool Animate(IDCompositionVisual2* visual, float fromScale, float toScale, float fromOpacity, float toOpacity,
                 POINT centre, double seconds);
    ComPtr<IDCompositionAnimation> Ease(float from, float to, double seconds);
    void Close(const wchar_t* reason);
    void FinishClosing();
    void Step(int into, bool keyboard);  // into a folder
    void Back(bool keyboard);
    // The animation from the page that was on screen, with the bubble at `before`, to the
    // current one. `centre` is the folder's icon.
    void Transition(const Bubble& before, const POINT& centre, bool forward);
    void EndTransition();
    void Settle();
    void StartFollowing();
    LRESULT Follow(WPARAM token, LPARAM where);  // TbfOpen.exe saying where the pin's button is
    void ApplyFollow();
    HRESULT CreateSlot(Slot& slot);
    void Fade(Slot& slot, float from, float to, const motion::Timing& timing);
    void Zoom(Slot& slot, float from, float to, const POINT& centre, const motion::Timing& timing);
    Bubble BubbleOf(const Page& page) const;  // the body around a page that has been placed
    Bubble Shape() const;                     // the bubble as it is right now, mid-step or not
    void Activate(int item, bool keyboard, launch::Verb verb = launch::Verb::Open);
    void Menu(int item, POINT screen);
    // The taskbar's own right-click list, for a program. TbfOpen.exe shows it, and says how it went.
    bool OpenList(int item);
    LRESULT List(WPARAM token, run::Jump what);
    void DropList();
    void ScrollTo(float scroll);
    void EndDrag();
    // A paged folder. The page being slid to counts as the one shown.
    int PageWanted() const;
    void SlideTo(int page);
    void SlideOn();                    // one step of the slide
    void StopSlide();                  // straight to its end
    // The pages under the pointer or finger: a page either way of where the drag began, and a
    // little past the ends.
    void Drag(float from, float scroll);
    void LetGo(float from, bool flick);  // to the page a drag that began at `from` has earned
    void Select(int item);
    void Key(WPARAM key);
    void Character(wchar_t character);
    void SetOwner(HWND owner);
    void Deactivated();
    LRESULT Answer(Query question, LPARAM extra);
    LRESULT TakePin(const COPYDATASTRUCT& data);  // the editor asking for a folder to be pinned
    void PinWaiting();
    // The open windows of the folder's programs: found afresh, and marked under the icons.
    void LookForWindows();
    bool Mark(Page& page);  // true if the marks changed
    void Hover(int item);
    int ShowPreview(int item);  // how many windows it shows
    void HidePreview();
    void Switch(HWND chosen);

    // Positions: from a mouse message to panel units of the current page, and back.
    POINTF PagePoint(LPARAM lParam);
    POINT ClientPoint(const Page& page, float x, float y);
    int ItemCount() { return static_cast<int>(Current().folder->items.size()); }
    Box BackBox() { return painter_.BackButton(pages_[pages_.size() - 2].folder->name.c_str(), Current().layout); }

    const Options options_;
    HWND window_ = nullptr;

    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IWICImagingFactory> wic_;
    ComPtr<IDCompositionDesktopDevice> composition_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual2> root_;
    Chrome chrome_;
    Slot slots_[2];
    Slot* held_ = nullptr;  // the page that is on the disc, not yet back in the bubble
    struct {
        Bubble from, to;
        ULONGLONG started = 0;
        double seconds = 0;  // 0: at rest at `to`
    } morph_;
    RECT region_ = {};  // the part of the window that is there
    Painter painter_;
    IconCache icons_;

    ConfigStore store_;
    std::shared_ptr<const Config> config_;  // held while open, so the items pointed at stay put
    Item missing_;                          // shown for a pin whose folder no longer exists
    std::vector<Page> pages_;               // the root folder first
    std::wstring appId_;
    bool open_ = false;
    int presses_ = 0;  // Presses() since the click that opened the folder
    bool pressedMeanwhile_ = false;  // a button went down while an opening waited for the taskbar
    bool deviceLost_ = false;
    int unmade_ = 0;  // how many times in a row the graphics could not be set up
    bool menuOpen_ = false;
    bool listOpen_ = false;  // the taskbar's right-click list is up, or asked for
    unsigned listToken_ = 0;
    int listItem_ = kNothing;
    bool listShown_ = false;    // TbfOpen.exe has said the list is up
    ULONGLONG listGone_ = 0;    // since when something else has been in front of it; 0: nothing has
    bool deaf_ = false;         // open, but the focus could not be had back after a list
    bool escapeArmed_ = false;  // Esc has been seen up since
    ULONGLONG lookedAt_ = 0;    // when targets.tsv was last looked at
    POINT listClick_ = {};  // where the plain menu goes, should there be no list
    bool dragging_ = false;
    struct {
        float from = 0, to = 0;
        int frame = 0;
        bool running = false;
    } slide_;
    bool mayPage_ = false;  // a press that becomes a swipe if it moves sideways
    bool swiping_ = false;
    float swipeStart_ = 0, swipeFrom_ = 0;
    ULONGLONG swipeStarted_ = 0;
    int wheel_ = 0;         // wheel travel that has not yet made a notch
    bool sweeping_ = false;  // the sideways wheel is moving the pages
    float sweepFrom_ = 0;
    bool trackingMouse_ = false;
    bool overBack_ = false;
    bool probed_ = false;
    int active_ = 0;  // the slot showing the current page
    int pressed_ = kNothing;
    int refocused_ = 0;
    unsigned generation_ = 0;  // bumped by every open and step, to notice changes under a menu
    float dragOffset_ = 0;
    float scale_ = 1;
    Limits limits_ = {};
    RECT monitor_ = {};
    RECT anchor_ = {};  // the pin's button
    RECT pin_ = {};  // the button itself; the anchor is elsewhere when there is no room over it
    RECT bounds_ = {};  // the window, screen pixels
    ULONGLONG openedAt_ = 0;
    ULONGLONG closedAt_ = 0;
    WPARAM followToken_ = 0;      // which opening the answers about the button belong to
    bool followWaiting_ = false;  // heard of a move that is not yet shown
    LONG followedBy_ = 0;         // how far the button has gone since the panel opened
    bool following_ = false;      // TbfOpen.exe has been asked to watch for this opening
    long follows_ = 0;            // times it has been, since the panel started
    int followX_ = 0;             // the button's middle, then
    ULONGLONG waitingSince_ = 0;
    ULONGLONG ignoreUntil_ = 0;
    std::wstring ignoreAppId_;
    OpenRequest waiting_ = {};
    bool waitingToOpen_ = false;
    std::wstring typed_;
    std::vector<PinRequest> pinsWaiting_;  // asked for, not yet done
    WORD pinsMade_ = 0, pinsNot_ = 0;
    unsigned long paints_ = 0;
    apps::Targets targets_;
    std::vector<apps::Window> windows_;
    Preview preview_;
    int previewItem_ = kNothing;  // the item whose windows are wanted or shown
    ULONGLONG leftAt_ = 0;        // when the pointer left the preview and its icon; 0: it is there
    unsigned long long resolvedFor_ = 0;  // the config.json whose shortcuts TbfOpen.exe was asked to read
};

bool Panel::CreateDevices(HWND window) {
    window_ = window;
#ifdef TBF_TEST
    if (g_unable > 0) return --g_unable, false;
#endif
    ComPtr<IDXGIDevice> dxgi;
    // Windows' software rasterizer: the panel redraws only when something changes, and the
    // compositor does the animating, so the graphics card adds little. It also keeps its driver,
    // which held on to a mutex and a section for every device made, out of the matter.
    // The second flag keeps it on our thread: no pool of rasterizer threads inside explorer.
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT |
                                       D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,
                                   nullptr, 0, D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr,
                               0, D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (SUCCEEDED(hr)) hr = d3d_.As(&dxgi);
    if (SUCCEEDED(hr)) hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory_.ReleaseAndGetAddressOf());
    if (SUCCEEDED(hr)) hr = d2dFactory_->CreateDevice(dxgi.Get(), &d2dDevice_);
    // An isolated text factory frees its font caches when we release it.
    if (SUCCEEDED(hr))
        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(dwrite_.ReleaseAndGetAddressOf()));
    if (SUCCEEDED(hr) && !painter_.Create(dwrite_.Get())) hr = E_FAIL;
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice2(d2dDevice_.Get(), IID_PPV_ARGS(&composition_));
    if (SUCCEEDED(hr)) hr = composition_->CreateTargetForHwnd(window, TRUE, &target_);
    if (SUCCEEDED(hr)) hr = composition_->CreateVisual(&root_);
    // The panel fades as one picture, not piece by piece, and its cut edges are smoothed.
    if (SUCCEEDED(hr)) hr = root_->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_LAYER);
    if (SUCCEEDED(hr)) hr = root_->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT);
    if (SUCCEEDED(hr)) hr = chrome_.Create(composition_.Get(), root_.Get());
    for (Slot& slot : slots_)
        if (SUCCEEDED(hr)) hr = CreateSlot(slot);
    if (SUCCEEDED(hr)) hr = target_->SetRoot(root_.Get());
    if (FAILED(hr)) Log(L"panel: graphics setup failed (0x%08lX)", hr);
    deviceLost_ = false;
    return SUCCEEDED(hr);
}

// Releases in dependency order and makes Direct3D destroy what it had only queued.
void Panel::ReleaseDevices() {
    preview_.Release();
    icons_.Clear();
    held_ = nullptr;
    for (Slot& slot : slots_) slot = Slot();
    chrome_.Release();
    root_.Reset();
    target_.Reset();
    composition_.Reset();
    wic_.Reset();
    painter_.Release();
    dwrite_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    if (d3d_) {
        ComPtr<ID3D11DeviceContext> context;
        d3d_->GetImmediateContext(&context);
        context->ClearState();
        context->Flush();
    }
    const ULONG left = d3d_.Reset();
#ifdef TBF_TEST
    if (left > g_deviceReferences) g_deviceReferences = left;  // anything but 0: something still held a device
#else
    static_cast<void>(left);
#endif
}

HRESULT Panel::CreateSlot(Slot& slot) {
    HRESULT hr = composition_->CreateVisual(&slot.visual);
    if (SUCCEEDED(hr)) hr = slot.visual->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_LAYER);
    if (SUCCEEDED(hr)) hr = composition_->CreateEffectGroup(&slot.fade);
    if (SUCCEEDED(hr)) hr = composition_->CreateScaleTransform(&slot.zoom);
    if (SUCCEEDED(hr)) hr = chrome_.Inside()->AddVisual(slot.visual.Get(), FALSE, chrome_.Above());
    return hr;
}

// Sizes a page and puts it above the pin, inside the window.
void Panel::Place(Page& page) {
    using namespace metrics;
    const float anchorX = (anchor_.left + anchor_.right) / 2.0f;  // where the callout points
    const float centre = anchorX - followedBy_;  // where the button was when the panel opened
    const LONG width = static_cast<LONG>(std::ceil((page.layout.width + 2 * kShadow) * scale_));
    const LONG height = static_cast<LONG>(std::ceil((page.layout.height + kShadow + kShadowBelow) * scale_));
    const float reach = (kShadow - kScreenMargin) * scale_;  // only the shadow may hang off the screen
    float left = centre - width / 2.0f;
    left = Between(left, monitor_.left - reach, monitor_.right + reach - width);
    const LONG x = std::lround(left);
    const LONG y = std::lround(anchor_.top - (kGap + kShadow + page.layout.height) * scale_);
    page.place = {x - bounds_.left, y - bounds_.top, x - bounds_.left + width, y - bounds_.top + height};
    page.calloutX = (anchorX - x) / scale_ - kShadow;
}

bool Panel::Paint(Slot& slot, Page& page) {
    const UINT width = static_cast<UINT>(page.place.right - page.place.left);
    const UINT height = static_cast<UINT>(page.place.bottom - page.place.top);
    HRESULT hr = S_OK;
    if (!slot.surface || slot.width < width || slot.height < height) {
        const UINT wide = (std::max)(width, slot.width), tall = (std::max)(height, slot.height);
        slot.surface.Reset();
        slot.width = slot.height = 0;
        hr = composition_->CreateSurface(wide, tall, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED,
                                         &slot.surface);
        if (SUCCEEDED(hr)) slot.width = wide, slot.height = tall;
    }
    ComPtr<ID2D1DeviceContext> context;
    POINT offset = {};
    if (SUCCEEDED(hr)) hr = slot.surface->BeginDraw(nullptr, IID_PPV_ARGS(&context), &offset);
    if (FAILED(hr)) {
        deviceLost_ = true;
        Log(L"panel: could not draw (0x%08lX)", hr);
        return false;
    }
    context->SetDpi(96.0f, 96.0f);
    context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    const float left = static_cast<float>(offset.x), top = static_cast<float>(offset.y);
    // All of the surface is cleared: what a smaller page does not cover stays see-through.
    context->PushAxisAlignedClip(D2D1::RectF(left, top, left + slot.width, top + slot.height),
                                 D2D1_ANTIALIAS_MODE_ALIASED);
    context->Clear(D2D1::ColorF(0, 0.0f));
    context->SetTransform(D2D1::Matrix3x2F::Scale(scale_, scale_) *
                          D2D1::Matrix3x2F::Translation(left + metrics::kShadow * scale_,
                                                        top + metrics::kShadow * scale_));
    PageView view;
    view.items = &page.folder->items;
    view.layout = &page.layout;
    view.title = page.folder->name.c_str();
    const bool current = !pages_.empty() && &page == &pages_.back();
    view.back = current && pages_.size() > 1 ? pages_[pages_.size() - 2].folder->name.c_str() : nullptr;
    view.scroll = page.scroll;
    view.hover = page.hover;
    view.selected = page.selected;
    view.overBack = overBack_;
    view.calloutX = page.calloutX;
    view.scale = scale_;
    view.running = &page.running;
    hr = painter_.DrawPage(context.Get(), view, icons_, wic_.Get(), options_.dataDirectory + L"\\icons",
                           page.labels);
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    context->PopAxisAlignedClip();
    const HRESULT ended = slot.surface->EndDraw();
    ++paints_;
    if (FAILED(hr) || FAILED(ended)) {
        deviceLost_ = true;
        Log(L"panel: drawing failed (0x%08lX, 0x%08lX)", hr, ended);
        return false;
    }
    slot.at = {page.place.left, page.place.top};
    slot.visual->SetOffsetX(static_cast<float>(page.place.left));
    slot.visual->SetOffsetY(static_cast<float>(page.place.top));
    slot.visual->SetContent(slot.surface.Get());
    return true;
}

void Panel::Repaint() {
    if (open_ && Paint(slots_[active_], Current())) composition_->Commit();
}

// Limits clicks (and drawing) to the panel itself; the rest of the window is not there.
void Panel::SetRegion(const RECT& area) {
    region_ = area;
    const HRGN region = CreateRectRgnIndirect(&area);
    if (region && !SetWindowRgn(window_, region, TRUE)) DeleteObject(region);  // else Windows owns it
}

// Ease-out cubic from `from` to `to`, evaluated by the compositor.
ComPtr<IDCompositionAnimation> Panel::Ease(float from, float to, double seconds) {
    ComPtr<IDCompositionAnimation> animation;
    if (FAILED(composition_->CreateAnimation(&animation))) return nullptr;
    const double delta = static_cast<double>(to) - from;
    animation->AddCubic(0.0, from, static_cast<float>(3 * delta / seconds),
                        static_cast<float>(-3 * delta / (seconds * seconds)),
                        static_cast<float>(delta / (seconds * seconds * seconds)));
    animation->End(seconds, to);
    return animation;
}

bool Panel::Animate(IDCompositionVisual2* visual, float fromScale, float toScale, float fromOpacity, float toOpacity,
                    POINT centre, double seconds) {
    ComPtr<IDCompositionScaleTransform> transform;
    ComPtr<IDCompositionEffectGroup> effects;
    if (!motion::Wanted()) seconds = 0.001;
    const auto scale = Ease(fromScale, toScale, seconds);
    const auto opacity = Ease(fromOpacity, toOpacity, seconds);
    if (!scale || !opacity || FAILED(composition_->CreateScaleTransform(&transform)) ||
        FAILED(composition_->CreateEffectGroup(&effects)))
        return false;
    transform->SetCenterX(static_cast<float>(centre.x));
    transform->SetCenterY(static_cast<float>(centre.y));
    transform->SetScaleX(scale.Get());
    transform->SetScaleY(scale.Get());
    effects->SetOpacity(opacity.Get());
    // The visual releases the previous transform and effect when these replace them.
    visual->SetTransform(transform.Get());
    visual->SetEffect(effects.Get());
    return true;
}

// Makes the panel part of a taskbar, or of nothing. An auto-hidden taskbar stays up while the
// foreground window is the taskbar itself or a window it owns. The owner is on another thread,
// which joins the two input queues, so it is set only while the panel is on screen, and only while
// no mouse button is down (the taskbar must see the release of a press it saw).
void Panel::SetOwner(HWND owner) {
    SetWindowLongPtrW(window_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
}

// The sender waits for this answer, and COM cannot call out while it does: noted now, done after.
LRESULT Panel::TakePin(const COPYDATASTRUCT& data) {
    if (data.cbData != sizeof(PinRequest) || !data.lpData || pinsWaiting_.size() >= kMostPinsWaiting ||
        g_faults >= kMostFaults)
        return FALSE;
    PinRequest request = *static_cast<const PinRequest*>(data.lpData);
    request.appId[ARRAYSIZE(request.appId) - 1] = L'\0';
    request.shortcut[ARRAYSIZE(request.shortcut) - 1] = L'\0';
    request.replaces[ARRAYSIZE(request.replaces) - 1] = L'\0';
    pinsWaiting_.push_back(request);
    PostMessageW(window_, kPinMessage, 0, 0);
    return TRUE;
}

void Panel::PinWaiting() {
    std::vector<PinRequest> waiting;
    waiting.swap(pinsWaiting_);
    for (const PinRequest& request : waiting) {
        if (pins::Put(request.appId, request.shortcut, request.replaces, options_.moduleDirectory,
                      options_.dataDirectory) == pins::Result::Done)
            ++pinsMade_;
        else
            ++pinsNot_;
#ifdef TBF_TEST
        if (g_leakOnPurpose == 11) CoTaskMemAlloc(64);
#endif
    }
}

void Panel::OnToggle() {
    OpenRequest request;
    {
        Lock lock(g_pendingLock);
        request = g_pending;
    }
    request.appId[ARRAYSIZE(request.appId) - 1] = L'\0';
    if (g_faults >= kMostFaults) return;
    const bool same = appId_ == request.appId;
    if (waitingToOpen_ && wcscmp(waiting_.appId, request.appId) == 0) {  // pressed twice before it opened
        waitingToOpen_ = false;
        KillTimer(window_, kOpenTimer);
        return;
    }
    if (open_ && same) return Close(L"pin activated again");
    if (GetTickCount64() < ignoreUntil_ && ignoreAppId_ == request.appId) {
        ignoreUntil_ = 0;
        if (!Presses()) return;  // this click is the one that just closed the panel, not a new one
    }
    if (!options_.takeFocus) return Open(request);  // no taskbar click to wait for
    waiting_ = request;
    waitingToOpen_ = true;
    pressedMeanwhile_ = false;
    waitingSince_ = GetTickCount64();
    SetTimer(window_, kOpenTimer, 40, nullptr);
}

void Panel::Open(const OpenRequest& request) {
    // Windows' colours may have changed since the last time. The few pictures the compositor keeps in
    // them are drawn again where they are, and the pages are drawn at every opening anyway. The device
    // is not made again for this: a graphics driver in the process, as in explorer, can keep a heap
    // block for every device made (NVIDIA's does), and colours change as often as anyone likes.
    if (!open_) {
        if (const Theme now = SystemTheme(); !(now == Colours())) {
            SetColours(now);
#ifdef TBF_TEST
            ++g_recolours;
#endif
            // The device went: everything, then.
            if (composition_ && FAILED(chrome_.Recolour()) && !Remake()) return Abandon();
        }
    }
#ifdef TBF_TEST
    // For the leak test: everything made again at every opening, as after a lost device.
    if (!open_ && g_remakeEveryTime) {
        ++g_recolours;
        if (!Remake()) return Abandon();
    }
#endif
    if (!composition_ && !Remake()) return Abandon();  // an earlier try did not work out: once more
    if (Show(request)) return;
    if (deviceLost_) {
        // The only reason to make a second graphics device: the first was lost (a driver reset).
        Log(L"panel: graphics device lost, making a new one");
        if (Remake() && Show(request)) return;
    }
    Abandon();
}

// Everything drawn with, made again. After a failure nothing half-made is left, so that the next
// opening starts from the beginning; after three in a row the panel stands down.
bool Panel::Remake() {
    ReleaseDevices();
    if (CreateDevices(window_)) {
        unmade_ = 0;
        return true;
    }
    ReleaseDevices();
    if (++unmade_ >= 3) StandDown(L"the graphics cannot be set up");
    return false;
}

// An opening that came to nothing: the taskbar is not held up for it, and no unseen window is left
// on top to swallow clicks.
void Panel::Abandon() {
    open_ = false;
    KillTimer(window_, kFollowTimer);
    KillTimer(window_, kWatchTimer);
    KillTimer(window_, kProbeTimer);
    HoldTaskbar(nullptr);
    SetOwner(nullptr);
    ShowWindow(window_, SW_HIDE);
}

// No more openings. Clicks go to the stub, which offers "Try again"; without its title nothing outside
// takes this window for a working panel, so that --status and Settings say so too, and a repair loads
// the DLL afresh.
void Panel::StandDown(const wchar_t* why) {
    g_faults = kMostFaults;
    SetWindowTextW(window_, L"");
    Log(L"panel: stopped, %s", why);
}

bool Panel::Show(const OpenRequest& request) {
    using namespace metrics;
    KillTimer(window_, kHideTimer);
    KillTimer(window_, kSettleTimer);
    HidePreview();
    DropList();
    StopSlide();
    EndDrag();
    wheel_ = 0;
    open_ = false;

    config_ = store_.Load(options_.dataDirectory);
    const Folder* folder = config_ ? config_->Find(request.appId) : nullptr;
    appId_ = request.appId;
    missing_.isFolder = true;
    missing_.name = L"Folder not found";

    const POINT inside = {request.anchorX + 2, request.anchorY + 2};
    const HMONITOR monitor = MonitorFromPoint(inside, MONITOR_DEFAULTTONEAREST);
    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    scale_ = dpiX / 96.0f;
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    monitor_ = info.rcMonitor;
    POINT button = {request.anchorX, request.anchorY};
    RECT bar = {};
    if (const HWND tray = options_.takeFocus ? TaskbarOn(monitor) : nullptr; tray && GetWindowRect(tray, &bar))
        button = OnBar(button, bar, monitor_, std::lround(kButtonWidth * scale_));
    followedBy_ = 0;  // before anything is placed by it
    following_ = false;
    anchor_ = {button.x, button.y, button.x + std::lround(kButtonWidth * scale_),
               button.y + std::lround(kButtonHeight * scale_)};
    pin_ = anchor_;

    const Settings settings = config_ ? config_->settings : Settings();
    limits_.monitorWidth = (monitor_.right - monitor_.left) / scale_;
    limits_.monitorHeight = (monitor_.bottom - monitor_.top) / scale_;
    limits_.roomAbove = (anchor_.top - monitor_.top) / scale_ - kGap - kScreenMargin;
    limits_.widthShare = settings.maxWidthShare;
    limits_.heightShare = settings.maxHeightShare;
    limits_.paged = folder && folder->paged;
    limits_.maxColumns = folder ? folder->maxColumns : 0;
    limits_.maxRows = folder ? folder->maxRows : 0;
    // A taskbar along the top, or a button near the top of one at the side, has no room over it: the
    // panel then hangs below, at the height it may have, rather than off the screen.
    if (const float least = HeightLimit({limits_.monitorWidth, limits_.monitorHeight, 0, limits_.widthShare, 0});
        limits_.roomAbove < least) {
        limits_.roomAbove = limits_.monitorHeight;
        const float tall = HeightLimit(limits_) + kGap + kScreenMargin;
        anchor_.top = (std::min)(anchor_.bottom + std::lround(tall * scale_), monitor_.bottom);
        anchor_.bottom = anchor_.top + std::lround(kButtonHeight * scale_);
        limits_.roomAbove = (anchor_.top - monitor_.top) / scale_ - kGap - kScreenMargin;
    }

    // The window is as large as the largest page may be, so that stepping between folders never
    // has to move or resize it; its region keeps it to the page on screen.
    const LONG width = static_cast<LONG>(std::ceil((WidthLimit(limits_) + 2 * kShadow) * scale_)) + 2;
    const LONG height = static_cast<LONG>(std::ceil((HeightLimit(limits_) + kShadow + kShadowBelow) * scale_)) + 2;
    const float anchorX = (anchor_.left + anchor_.right) / 2.0f;
    const float reach = kShadow * scale_;
    const LONG left = std::lround(Between(anchorX - width / 2.0f, monitor_.left - reach,
                                          monitor_.right + reach - width));
    const LONG bottom = std::lround(anchor_.top - (kGap - kShadowBelow) * scale_) + 1;
    bounds_ = {left, bottom - height, left + width, bottom};

    pages_.clear();
    pages_.reserve(8);
    Page page;
    page.folder = folder ? static_cast<const Item*>(folder) : &missing_;
    page.layout = LayoutFor(static_cast<int>(page.folder->items.size()), page.folder->columns, limits_);
    pages_.push_back(std::move(page));
    ++generation_;
    overBack_ = false;
    pressed_ = kNothing;
    typed_.clear();
    refocused_ = 0;
    probed_ = false;
    Place(Current());

    const bool owned = options_.takeFocus && settings.keepTaskbarShown;
    SetOwner(owned ? TaskbarOn(monitor) : nullptr);
    HoldTaskbar(settings.keepTaskbarShown ? TaskbarOn(monitor) : nullptr);
    SetWindowPos(window_, HWND_TOPMOST, bounds_.left, bounds_.top, width, height, SWP_NOACTIVATE);
    SetRegion(Current().place);
#ifdef TBF_TEST
    if (g_lose > 0) return --g_lose, deviceLost_ = true, false;
#endif

    Slot& slot = slots_[active_];
    EndTransition();  // of a step the last close cut short
    if (!Paint(slot, Current())) return false;
    if (FAILED(chrome_.Prepare(scale_, {width, height}))) {
        deviceLost_ = true;
        Log(L"panel: could not draw the bubble");
        return false;
    }
    morph_ = {BubbleOf(Current()), BubbleOf(Current()), 0, 0};
    chrome_.Set(morph_.to);
#ifdef TBF_TEST
    // The canaries: each open loses a new object of one kind, which the leak test must notice.
    if (g_leakOnPurpose) {
        if (g_leakOnPurpose == 1) {  // the next open has to make another surface
            slot.surface.Detach();
            slot.width = slot.height = 0;
        }
        static char* volatile lost;
        if (g_leakOnPurpose == 2) lost = new char[32];
        if (g_leakOnPurpose == 3 && icons_.Any()) {  // the next open has to decode again
            icons_.Any()->AddRef();
            icons_.Clear();
        }
        static volatile HANDLE dropped;
        if (g_leakOnPurpose == 4) dropped = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        // Private memory outside every heap, which only the private MB line can see.
        static void* volatile pages;
        if (g_leakOnPurpose == 5) pages = VirtualAlloc(nullptr, 16 << 10, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    }
#endif

    // Whoever watched the button for an earlier opening is told to stop by the new token.
    ++followToken_;
    followWaiting_ = false;
    SetTimer(window_, kFollowTimer, kFollowAfterMs, nullptr);

    // Grow out of the point of the callout, which touches the pin.
    const POINT tip = {std::lround(anchorX) - bounds_.left,
                       std::lround(anchor_.top - kGap * scale_) - bounds_.top};
    if (!Animate(root_.Get(), kOpenFrom, 1.0f, 0.0f, 1.0f, tip, kUnfoldSeconds) || FAILED(composition_->Commit())) {
        deviceLost_ = true;  // as far as can be told: a new one is tried once
        Log(L"panel: animation failed");
        return false;
    }
    open_ = true;
    openedAt_ = GetTickCount64();
    BOOL foreground = FALSE;
    if (options_.takeFocus) SetTimer(window_, kWatchTimer, 40, nullptr);
    ShowWindow(window_, SW_SHOWNA);
    if (options_.takeFocus) {
        // Someone quick is on the next click already: the taskbar is not to lose the focus in the middle
        // of it. Asked here and not sooner, since showing the window takes a while and lets messages in.
        presses_ |= Presses();
        if (open_ && presses_) Deactivated();
        if (!open_) return true;
        foreground = SetForegroundWindow(window_);
        // And once more: a press in the very moment the focus changed hands reaches neither of us.
        presses_ |= Presses();
        if (open_ && presses_) Deactivated();
        if (!open_) return true;
    }
    SetTimer(window_, kProbeTimer, 1200, nullptr);
    // After the opening has been handed to the compositor, so that it never waits for this.
    if (store_.Written() != resolvedFor_) {
        resolvedFor_ = store_.Written();
        launch::Post({options_.dataDirectory, L"", L"", launch::Verb::Resolve});
    }
    LookForWindows();
    if (Mark(Current())) Repaint();
    Log(L"panel: opened \"%s\" (%d items), %ldx%ld, dpi %u, focus %s", Current().folder->name.c_str(), ItemCount(),
        Current().place.right - Current().place.left, Current().place.bottom - Current().place.top, dpiX,
        foreground && GetForegroundWindow() == window_ ? L"yes" : L"no");
    return true;
}

void Panel::Close(const wchar_t* reason) {
    if (waitingToOpen_) {
        waitingToOpen_ = false;
        KillTimer(window_, kOpenTimer);
    }
    if (!open_) return;
    open_ = false;
    HoldTaskbar(nullptr);
    if (menuOpen_) EndMenu();
    DropList();
    HidePreview();
    StopSlide();
    EndDrag();
    KillTimer(window_, kWatchTimer);
    KillTimer(window_, kProbeTimer);
    KillTimer(window_, kTypeTimer);
    KillTimer(window_, kFollowTimer);
    followWaiting_ = false;
    float anchorX = (anchor_.left + anchor_.right) / 2.0f;
    if (!pages_.empty())  // the button may have left the panel behind, which the window is cut to
        anchorX = Between(anchorX, static_cast<float>(bounds_.left + Current().place.left),
                          static_cast<float>(bounds_.left + Current().place.right));
    const POINT tip = {std::lround(anchorX) - bounds_.left,
                       std::lround(anchor_.top - metrics::kGap * scale_) - bounds_.top};
    // From wherever the opening has got to, not from its end: closed at once, it turns back.
    const double opening = (GetTickCount64() - openedAt_) / 1000.0 / kUnfoldSeconds;
    const double left = opening < 1.0 && motion::Wanted() ? 1.0 - opening : 0.0;
    const float shown = static_cast<float>(1.0 - left * left * left);  // ease-out cubic, as Ease
    const float size = kOpenFrom + (1.0f - kOpenFrom) * shown;
    Animate(root_.Get(), size, size * 0.82f, shown, 0.0f, tip, 0.11);
    composition_->Commit();
    closedAt_ = GetTickCount64();
    SetTimer(window_, kHideTimer, motion::Wanted() ? 120 : USER_TIMER_MINIMUM, nullptr);
    Log(L"panel: closing (%s)", reason);
}

// Once the closing animation has finished: hide, and give the pictures back.
void Panel::FinishClosing() {
    // Any program can post a timer message: not while a folder is shown, nor before there is anything.
    if (open_ || !composition_) return;
    if (AnyButtonDown() && GetTickCount64() - closedAt_ < 2000) {
        SetTimer(window_, kHideTimer, 30, nullptr);
        return;
    }
    KillTimer(window_, kSettleTimer);
    SetOwner(nullptr);  // first, or hiding would hand the focus to the taskbar
    ShowWindow(window_, SW_HIDE);
    EndTransition();
    Empty(slots_[active_]);
    morph_.seconds = 0;
    composition_->Commit();
    pages_.clear();
    pages_.shrink_to_fit();
    icons_.Clear();
    windows_.clear();
    windows_.shrink_to_fit();
    config_.reset();
}

Bubble Panel::BubbleOf(const Page& page) const {
    const float left = page.place.left + metrics::kShadow * scale_;
    const float top = page.place.top + metrics::kShadow * scale_;
    return {left, top, left + page.layout.width * scale_, top + page.layout.bodyHeight * scale_,
            left + page.calloutX * scale_};
}

Bubble Panel::Shape() const {
    if (morph_.seconds <= 0) return morph_.to;
    const double progress = (GetTickCount64() - morph_.started) / 1000.0 / morph_.seconds;
    return Blend(morph_.from, morph_.to, motion::kHeavy.At(static_cast<float>(progress)));
}

void Panel::Fade(Slot& slot, float from, float to, const motion::Timing& timing) {
    motion::Drive(composition_.Get(), from, to, &timing, [&](auto v) { slot.fade->SetOpacity(v); });
    slot.visual->SetEffect(slot.fade.Get());
}

// Scales a page about a point of the window.
void Panel::Zoom(Slot& slot, float from, float to, const POINT& centre, const motion::Timing& timing) {
    slot.zoom->SetCenterX(static_cast<float>(centre.x - slot.at.x));
    slot.zoom->SetCenterY(static_cast<float>(centre.y - slot.at.y));
    motion::Drive(composition_.Get(), from, to, &timing, [&](auto v) {
        slot.zoom->SetScaleX(v);
        slot.zoom->SetScaleY(v);
    });
    slot.visual->SetTransform(slot.zoom.Get());
}

// Going into a folder, its page comes out of its icon on a disc that grows until it is the whole
// bubble, pushing the bubble to its new size. Going back, the disc draws in to the icon again.
void Panel::Transition(const Bubble& before, const POINT& centre, bool forward) {
    EndTransition();  // of any step still animating: the other slot is then free for the page coming in
    Slot& leaving = slots_[active_];
    active_ = 1 - active_;
    Slot& coming = slots_[active_];
    if (!Paint(coming, Current())) return Close(L"could not draw");
    const Bubble after = BubbleOf(Current());

    if (!motion::Wanted()) {
        Empty(leaving);
        chrome_.Set(after);
        morph_ = {after, after, 0, 0};
        SetRegion(Current().place);
        composition_->Commit();
        return;
    }
    RECT both;  // room for the bubble all the way from one size to the other
    UnionRect(&both, &region_, &Current().place);
    SetRegion(both);

    Slot& above = forward ? coming : leaving;
    chrome_.Inside()->RemoveVisual(above.visual.Get());
    chrome_.Hold(above.visual.Get());
    held_ = &above;

    const double seconds = forward ? kOpenSeconds : kCloseSeconds;
    chrome_.Morph(before, after, {seconds, motion::kHeavy});
    morph_ = {before, after, GetTickCount64(), seconds};

    // The disc has to pass the farthest corner the bubble has on the way.
    float reach = 0;
    for (const float x : {(std::min)(before.left, after.left), (std::max)(before.right, after.right)})
        for (const float y : {(std::min)(before.top, after.top), after.bottom})
            reach = (std::max)(reach, std::hypot(x - centre.x, y - centre.y));
    // And the callout's point, which hangs below the body.
    reach = (std::max)(reach, std::hypot(after.tip - centre.x,
                                         after.bottom + metrics::kCalloutHeight * scale_ - centre.y));
    const float seed = kSeed * scale_;
    const float x = static_cast<float>(centre.x), y = static_cast<float>(centre.y);
    const motion::Timing bloom = {seconds, motion::kBloom};

    // The page underneath recedes while the disc covers it, and comes back as the disc leaves.
    if (forward) {
        chrome_.Grow(x, y, seed, reach, bloom, true);
        Zoom(coming, 0.86f, 1.0f, centre, bloom);
        Fade(leaving, 1.0f, 0.25f, {seconds * 0.6, motion::kFade});
        Zoom(leaving, 1.0f, 0.95f, centre, bloom);
    } else {
        chrome_.Grow(x, y, reach, seed, bloom, false);
        Zoom(leaving, 1.0f, 0.86f, centre, bloom);
        Fade(coming, 0.25f, 1.0f, {seconds * 0.6, motion::kFade, seconds * 0.15});
        Zoom(coming, 0.95f, 1.0f, centre, bloom);
    }
#ifdef TBF_TEST
    // The canary for a step: one animation that is never released.
    if (g_leakOnPurpose == 8) motion::Animation(composition_.Get(), 0.0f, 1.0f, {0.1, motion::kFade}).Detach();
#endif
    composition_->Commit();
    SetTimer(window_, kSettleTimer, kSettleMs, nullptr);
}

// Leaves only the current page, shown plainly. The bubble is not touched.
void Panel::EndTransition() {
    KillTimer(window_, kSettleTimer);
    chrome_.Rest();
    if (held_) {
        chrome_.Inside()->AddVisual(held_->visual.Get(), FALSE, chrome_.Above());
        held_ = nullptr;
    }
    Empty(slots_[1 - active_]);
    Rest(slots_[active_]);
}

void Panel::Settle() {
    EndTransition();
    if (open_ && !pages_.empty()) {
        morph_ = {BubbleOf(Current()), BubbleOf(Current()), 0, 0};
        chrome_.Set(morph_.to);
        SetRegion(Current().place);
    }
    composition_->Commit();
    ApplyFollow();  // what was heard during the step
}

// Has TbfOpen.exe watch the pin's button: asking the taskbar where it is takes work, and whatever
// that leaves behind must not be left in the asking end of explorer.
void Panel::StartFollowing() {
    const auto number = [](long long value) { return std::to_wstring(value); };
    following_ = true;
    ++follows_;
    launch::Request request;
    request.verb = launch::Verb::Follow;
    request.command = {run::kFollow,
                       number(reinterpret_cast<INT_PTR>(window_)),
                       number(static_cast<long long>(followToken_)),
                       appId_,
                       number(anchor_.left),
                       number(anchor_.top)};
    launch::Post(std::move(request));
}

// Where the button is now. Only sideways is followed: a button that has gone to another monitor, or
// well off the bar's line, leaves the panel as it is.
LRESULT Panel::Follow(WPARAM token, LPARAM where) {
    if (!open_ || token != followToken_) return 0;
    const int x = GET_X_LPARAM(where), y = GET_Y_LPARAM(where);
    if (x == run::kNowhere || x < monitor_.left || x >= monitor_.right ||
        std::abs(y - anchor_.top) > std::lround(metrics::kButtonHeight / 2 * scale_))
        return 1;
    followX_ = x;
    followWaiting_ = true;
    ApplyFollow();
    return 1;
}

// The panel stays where it is and its callout goes after the button, as far as the panel's edge.
void Panel::ApplyFollow() {
    if (!followWaiting_ || !open_ || held_ || pages_.empty()) return;  // after a step, in Settle
    followWaiting_ = false;
    const LONG by = followX_ - (anchor_.left + anchor_.right) / 2;
    if (std::abs(by) < 2 * scale_) return;  // the two ways of placing the button may differ by a pixel
    const Bubble before = Shape();
    OffsetRect(&anchor_, by, 0);
    followedBy_ += by;
    for (Page& page : pages_) page.calloutX += by / scale_;
    const Bubble after = BubbleOf(Current());
    if (motion::Wanted()) {
        chrome_.Morph(before, after, {kFollowSeconds, motion::kHeavy});
        morph_ = {before, after, GetTickCount64(), kFollowSeconds};
    } else {
        chrome_.Set(after);
        morph_ = {after, after, 0, 0};
    }
#ifdef TBF_TEST
    if (g_leakOnPurpose == 12) CoTaskMemAlloc(64);
#endif
    composition_->Commit();
    Log(L"panel: the pin's button moved %ld px", by);
}

POINT Panel::ClientPoint(const Page& page, float x, float y) {
    return {page.place.left + std::lround((x + metrics::kShadow) * scale_),
            page.place.top + std::lround((y + metrics::kShadow) * scale_)};
}

POINTF Panel::PagePoint(LPARAM lParam) {
    const RECT& place = Current().place;
    return {(GET_X_LPARAM(lParam) - place.left) / scale_ - metrics::kShadow,
            (GET_Y_LPARAM(lParam) - place.top) / scale_ - metrics::kShadow};
}

void Panel::Step(int into, bool keyboard) {
    StopSlide();
    EndDrag();
    wheel_ = 0;
    const Item& item = Current().folder->items[into];
    const Box cell = Current().layout.Cell(into, Current().scroll);
    const POINT centre = ClientPoint(Current(), (cell.left + cell.right) / 2,
                                     cell.top + metrics::kIconTop + metrics::kIcon / 2);
    const Bubble before = Shape();
    Current().hover = kNothing;
    Page page;
    page.folder = &item;
    page.openedFrom = into;
    page.layout = LayoutFor(static_cast<int>(item.items.size()), item.columns, limits_);
    page.selected = keyboard && !item.items.empty() ? 0 : kNothing;
    pages_.push_back(std::move(page));
    ++generation_;
    overBack_ = false;
    typed_.clear();
    DropList();
    HidePreview();
    Place(Current());
    Mark(Current());
    Log(L"panel: into \"%s\"", item.name.c_str());
    Transition(before, centre, true);
}

void Panel::Back(bool keyboard) {
    if (!open_ || pages_.size() < 2) return;
    StopSlide();
    EndDrag();
    wheel_ = 0;
    const int from = Current().openedFrom;
    const Bubble before = Shape();
    pages_.pop_back();
    ++generation_;
    overBack_ = false;
    typed_.clear();
    Page& parent = Current();
    DropList();
    HidePreview();
    Mark(parent);
    parent.hover = kNothing;
    parent.selected = keyboard ? from : kNothing;
    const Box cell = parent.layout.Cell(from, parent.scroll);
    const POINT centre = ClientPoint(parent, (cell.left + cell.right) / 2,
                                     cell.top + metrics::kIconTop + metrics::kIcon / 2);
    Log(L"panel: back to \"%s\"", parent.folder->name.c_str());
    Transition(before, centre, false);
}

void Panel::Activate(int index, bool keyboard, launch::Verb verb) {
    if (!open_ || index < 0 || index >= ItemCount()) return;
    const Item& item = Current().folder->items[index];
    if (item.isFolder) return Step(index, keyboard);
    if (item.target.empty()) return;
    if (verb == launch::Verb::Open && item.runAsAdmin) verb = launch::Verb::RunAsAdmin;
    Log(L"panel: chose \"%s\"", item.name.c_str());
    AllowSetForegroundWindow(ASFW_ANY);  // while we still have the foreground to give
    launch::Post({item.target, item.args, item.workingDir, verb});
    Close(L"item chosen");
}

// Shift with the click asks for the plain menu, which has what the list leaves out.
bool Panel::OpenList(int index) {
    if (index < 0 || index >= ItemCount() || GetKeyState(VK_SHIFT) < 0) return false;
    const Page& page = Current();
    const Item& item = page.folder->items[index];
    const auto ends = [&](const wchar_t* end) {
        const size_t length = wcslen(end);
        return item.target.size() > length && _wcsicmp(item.target.c_str() + item.target.size() - length, end) == 0;
    };
    if (item.isFolder || (!ends(L".exe") && !ends(L".lnk") && _wcsnicmp(item.target.c_str(), L"shell:AppsFolder\\", 17)))
        return false;
    HidePreview();
    const Box cell = page.layout.Cell(index, page.scroll);
    POINT at = ClientPoint(page, (cell.left + cell.right) / 2, cell.top + metrics::kIconTop - kListGap + kListMargin);
    ClientToScreen(window_, &at);
    listOpen_ = true;
    listShown_ = false;
    listItem_ = index;
    ++listToken_;
    launch::Request request;
    request.verb = launch::Verb::Jump;
    request.command = {run::kJump,
                       options_.dataDirectory,
                       std::to_wstring(reinterpret_cast<INT_PTR>(window_)),
                       std::to_wstring(listToken_),
                       std::to_wstring(at.x),
                       std::to_wstring(at.y),
                       item.name,
                       item.target,
                       item.args,
                       item.workingDir};
    AllowSetForegroundWindow(ASFW_ANY);
    launch::Post(std::move(request));
    if (!options_.dryLaunch) SetTimer(window_, kJumpTimer, kJumpWaitMs, nullptr);
    return true;
}

LRESULT Panel::List(WPARAM token, run::Jump what) {
    if (!open_ || !listOpen_ || token != listToken_) return 0;
    KillTimer(window_, kJumpTimer);
    if (what == run::Jump::Shown) {
        listShown_ = true;
        listGone_ = 0;
        return 1;
    }
    listOpen_ = false;
    POINT cursor = {};
    GetCursorPos(&cursor);
    RECT page = Current().place;
    OffsetRect(&page, bounds_.left, bounds_.top);
    switch (what) {
        case run::Jump::Failed: PostMessageW(window_, kMenuMessage, generation_, 0); return 1;
        case run::Jump::Chosen: Close(L"chosen from the list"); return 1;
        case run::Jump::Away:  // a press on the pin closes the panel by itself
            if (!PtInRect(&page, cursor) && !PtInRect(&pin_, cursor)) {
                Close(L"clicked elsewhere");
                return 1;
            }
            [[fallthrough]];
        default:
            // The list's window can keep the foreground after it has gone. Without it no keys come
            // here, so Esc is then looked for by the watch timer.
            if (options_.takeFocus) {
                SetForegroundWindow(window_);
                deaf_ = GetForegroundWindow() != window_;
                escapeArmed_ = false;
                Log(L"panel: the list closed, focus %s", deaf_ ? L"not back" : L"back");
            }
            return 1;
    }
}

// Forgets a list that was asked for: its answers are ignored, and it goes when the panel does.
void Panel::DropList() {
    if (window_) KillTimer(window_, kJumpTimer);
    listOpen_ = false;
    deaf_ = false;
    ++listToken_;
}

// Something with a place on disk: what can be run as administrator, and shown in its folder.
bool Panel::IsFile(const Item& item) {
    return !item.isFolder && !item.target.empty() && item.target.find(L"shell:") != 0 &&
           item.target.find(L"://") == std::wstring::npos;
}

bool Panel::CanRunAsAdmin(int index) {
    return index >= 0 && index < ItemCount() && IsFile(Current().folder->items[index]);
}

// What Settings is started with to open at the folder shown, or at the one under the pointer, with the
// item under the pointer picked.
std::wstring Panel::WhereAt(int index) {
    std::wstring line;
    run::Append(line, run::kAtFolder);
    run::Append(line, appId_);
    const auto step = [&line](const wchar_t* what, const Item& owner, const Item& item) {
        run::Append(line, what);
        run::Append(line, std::to_wstring(&item - owner.items.data()) + L"|" + item.name);
    };
    for (size_t i = 1; i < pages_.size(); ++i) step(run::kAtStep, *pages_[i - 1].folder, *pages_[i].folder);
    if (index >= 0 && index < ItemCount()) {
        const Item& item = Current().folder->items[index];
        step(item.isFolder ? run::kAtStep : run::kAtItem, *Current().folder, item);
    }
    return line.size() < 16000 ? line : std::wstring();  // a command line has an end
}

void Panel::Menu(int index, POINT screen) {
    if (!open_) return;
    DropList();
    HidePreview();
    Item item;  // a copy: the pages can change while the menu is up
    if (index >= 0 && index < ItemCount()) {
        const Item& source = Current().folder->items[index];
        item.isFolder = source.isFolder;
        item.name = source.name;
        item.target = source.target;
        Select(index);
    }
    struct MenuOwner {
        HMENU menu = CreatePopupMenu();
        ~MenuOwner() {
            if (menu) DestroyMenu(menu);
        }
    } owner;
    if (!owner.menu) return;
    if (!item.name.empty()) {
        AppendMenuW(owner.menu, MF_STRING, kMenuOpen, L"Open");
        if (IsFile(item)) {
            AppendMenuW(owner.menu, MF_STRING, kMenuRunAsAdmin, L"Run as administrator");
            AppendMenuW(owner.menu, MF_STRING, kMenuShow, L"Open file location");
        }
        AppendMenuW(owner.menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(owner.menu, MF_STRING, kMenuEdit, L"Edit folder\x2026");
    launch::Request edit = {options_.moduleDirectory + L"\\TbfSettings.exe", WhereAt(index), L"", launch::Verb::Open};
    if (options_.dryLaunch) return launch::Post(std::move(edit));  // the tests stop short of showing it, and pick the last

    const unsigned generation = generation_;
    menuOpen_ = true;
    const int command = TrackPopupMenuEx(owner.menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, screen.x,
                                         screen.y, window_, nullptr);
    menuOpen_ = false;
    if (!open_ || generation != generation_) return;
    switch (command) {
        case kMenuOpen: Activate(index, false); break;
        case kMenuRunAsAdmin: Activate(index, false, launch::Verb::RunAsAdmin); break;
        case kMenuShow:
            AllowSetForegroundWindow(ASFW_ANY);
            launch::Post({item.target, L"", L"", launch::Verb::ShowInExplorer});
            Close(L"location shown");
            break;
        case kMenuEdit:
            AllowSetForegroundWindow(ASFW_ANY);
            launch::Post(std::move(edit));
            Close(L"editing");
            break;
    }
}

void Panel::ScrollTo(float scroll) {
    if (!open_) return;
    Page& page = Current();
    scroll = Between(scroll, 0.0f, page.layout.MaxScroll());
    if (scroll == page.scroll) return;
    page.scroll = scroll;
    HidePreview();
    Repaint();
}

// The capture a drag holds must not outlive it, however the panel closes.
void Panel::EndDrag() {
    mayPage_ = false;
    if (!dragging_ && !swiping_) return;
    dragging_ = swiping_ = false;
    ReleaseCapture();
}

int Panel::PageWanted() const {
    const Page& page = pages_.back();
    return page.layout.PageAt(slide_.running ? slide_.to : page.scroll);
}

void Panel::SlideTo(int wanted) {
    if (!open_) return;
    Page& page = Current();
    const float to = page.layout.ScrollOf(wanted);
    HidePreview();
    page.hover = kNothing;
    if (!motion::Wanted() || to == page.scroll) {
        StopSlide();
        page.scroll = to;
        Repaint();
        return;
    }
    slide_ = {page.scroll, to, 0, true};
    SetTimer(window_, kSlideTimer, 15, nullptr);
}

// Fast away from where it was, gently into place.
void Panel::SlideOn() {
    if (!open_ || !slide_.running) {
        KillTimer(window_, kSlideTimer);
        return;
    }
    const float left = 1.0f - static_cast<float>(++slide_.frame) / kSlideFrames;
    Current().scroll = slide_.to + (slide_.from - slide_.to) * left * left * left;
    if (slide_.frame >= kSlideFrames) {
        Current().scroll = slide_.to;
        slide_.running = false;
        KillTimer(window_, kSlideTimer);
    }
    Repaint();
}

// Whatever was moving the pages is over, and they are where it was taking them.
void Panel::StopSlide() {
    if (window_) {
        KillTimer(window_, kSlideTimer);
        KillTimer(window_, kSnapTimer);
    }
    if (!pages_.empty()) {
        Page& page = Current();
        if (slide_.running)
            page.scroll = slide_.to;
        else if (sweeping_ || swiping_)
            page.scroll = page.layout.ScrollOf(page.layout.PageAt(page.scroll));
    }
    slide_.running = false;
    sweeping_ = false;
}

void Panel::Drag(float from, float scroll) {
    Page& page = Current();
    const float most = page.layout.MaxScroll(), width = page.layout.width;
    // A swipe is worth one page, however much a touchpad goes on sending after the fingers have left.
    scroll = std::clamp(scroll, from - width, from + width);
    if (scroll < 0) scroll /= 3;
    else if (scroll > most) scroll = most + (scroll - most) / 3;
    if (scroll == page.scroll) return;
    page.scroll = scroll;
    Repaint();
}

void Panel::LetGo(float from, bool flick) {
    const Page& page = Current();
    const float moved = page.scroll - from, width = page.layout.width;
    int by = static_cast<int>(std::lround(moved / width));
    // One notch of a tilting wheel moves by a cell, which has to be enough on the widest page.
    const float enough = std::fmin(width * 0.18f, metrics::kCellWidth * 0.75f);
    if (!by && (std::fabs(moved) > enough || (flick && std::fabs(moved) > 12.0f))) by = moved > 0 ? 1 : -1;
    SlideTo(page.layout.PageAt(from) + by);
}

void Panel::Select(int item) {
    Page& page = Current();
    if (ItemCount() == 0) return;
    item = item < 0 ? 0 : (item >= ItemCount() ? ItemCount() - 1 : item);
    page.selected = item;
    page.hover = kNothing;
    if (page.layout.paged) {
        const int at = item / page.layout.PerPage();
        if (at != PageWanted()) SlideTo(at);
        Repaint();
        return;
    }
    page.scroll = Between(page.layout.Reveal(item, page.scroll), 0.0f, page.layout.MaxScroll());
    Repaint();
}

void Panel::Key(WPARAM key) {
    if (!open_) return;
    Page& page = Current();
    const int selected = page.selected, columns = page.layout.columns, count = ItemCount();
    // With nothing chosen, the arrows start on the page in view.
    const int top = page.layout.paged ? PageWanted() * page.layout.PerPage() : 0;
    const int from = selected >= 0 ? selected : (page.hover >= 0 ? page.hover : top);
    const bool fresh = selected < 0;  // the first arrow only shows where we are
    switch (key) {
        case VK_ESCAPE: return pages_.size() > 1 ? Back(true) : Close(L"Esc");
        case VK_BACK:
        case VK_BROWSER_BACK: return Back(true);
        case VK_LEFT: return Select(fresh ? from : from - 1);
        case VK_RIGHT: return Select(fresh ? from : from + 1);
        case VK_UP: return Select(fresh ? from : (from - columns >= 0 ? from - columns : from));
        case VK_DOWN: return Select(fresh ? from : (from + columns < count ? from + columns : from));
        case VK_HOME: return Select(0);
        case VK_END: return Select(count - 1);
        case VK_PRIOR: return Select(from - columns * page.layout.visibleRows);
        case VK_NEXT: return Select(from + columns * page.layout.visibleRows);
        case VK_TAB:
            if (count) Select(fresh ? 0 : (from + (GetKeyState(VK_SHIFT) < 0 ? count - 1 : 1)) % count);
            return;
        case VK_RETURN:
            if (GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_SHIFT) < 0 && CanRunAsAdmin(selected))
                return Activate(selected, true, launch::Verb::RunAsAdmin);
            return Activate(selected, true);
        case VK_SPACE: return Activate(selected, true);
        case VK_APPS: {
            if (selected < 0) return;
            const Box cell = page.layout.Cell(selected, page.scroll);
            POINT at = ClientPoint(page, (cell.left + cell.right) / 2, cell.top + metrics::kIconTop);
            ClientToScreen(window_, &at);
            listClick_ = at;
            if (!OpenList(selected)) Menu(selected, at);
            return;
        }
    }
}

// Typing the start of a name selects it.
void Panel::Character(wchar_t character) {
    if (!open_ || character <= L' ' || ItemCount() == 0) return;
    if (typed_.size() < 40) typed_.push_back(character);
    SetTimer(window_, kTypeTimer, 900, nullptr);
    const int length = static_cast<int>(typed_.size());
    for (int i = 0; i < ItemCount(); ++i) {
        const std::wstring& name = Current().folder->items[i].name;
        if (static_cast<int>(name.size()) >= length &&
            CompareStringOrdinal(name.c_str(), length, typed_.c_str(), length, TRUE) == CSTR_EQUAL)
            return Select(i);
    }
}

void Panel::Deactivated() {
    if (!open_ || menuOpen_ || listOpen_) return;
    presses_ |= Presses();
    // Pressing our own pin takes the focus first; its Launch must not reopen us.
    POINT cursor = {};
    GetCursorPos(&cursor);
    if (PtInRect(&pin_, cursor) && (presses_ & kPrimaryPress)) {
        ignoreUntil_ = GetTickCount64() + 5000;
        ignoreAppId_ = appId_;
        return Close(L"pin pressed");
    }
    // Right after opening, the taskbar can take the focus back as it finishes the click. Not once a
    // button has gone down again: that is the next click, often on another folder's pin, and taking the
    // focus from the taskbar in the middle of it would make it drop the click.
    if (options_.takeFocus && !presses_ && GetTickCount64() - openedAt_ < 700 && refocused_ < 3) {
        PostMessageW(window_, kRefocusMessage, 0, 0);
        return;
    }
    Close(L"focus lost");
}

void Panel::LookForWindows() {
    targets_.Load(options_.dataDirectory);
    windows_ = apps::OpenWindows();
}

bool Panel::Mark(Page& page) {
    std::vector<char> running;
    running.reserve(page.folder->items.size());
    for (const Item& item : page.folder->items) {
        const apps::Identity identity = targets_.Of(item);
        running.push_back(identity.Any() && !apps::WindowsOf(identity, windows_).empty());
    }
    if (running == page.running) return false;
    page.running = std::move(running);
    return true;
}

// Like the taskbar: a moment's rest on a program's icon shows its windows. Moving away does not
// hide them at once (the linger timer does), or the pointer could never reach them.
void Panel::Hover(int item) {
    KillTimer(window_, kHoverTimer);
    previewItem_ = item;
    if (item < 0 || listOpen_ || Current().folder->items[item].isFolder) return;
    UINT wait = 0;
    if (!SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &wait, 0) || !wait) wait = 400;
    SetTimer(window_, kHoverTimer, preview_.Shown() ? kNextPreviewMs : wait, nullptr);
}

int Panel::ShowPreview(int index) {
    if (!open_ || menuOpen_ || listOpen_ || dragging_ || index < 0 || index >= ItemCount()) return 0;
    Page& page = Current();
    const Item& item = page.folder->items[index];
    LookForWindows();  // what is open may have changed since the folder was
    if (Mark(page)) Repaint();
    const apps::Identity identity = targets_.Of(item);
    const std::vector<HWND> windows = identity.Any() ? apps::WindowsOf(identity, windows_) : std::vector<HWND>();

    const Box box = page.layout.Cell(index, page.scroll);
    const POINT topLeft = ClientPoint(page, box.left, box.top);
    const POINT bottomRight = ClientPoint(page, box.right, box.bottom);
    const RECT cell = {topLeft.x + bounds_.left, topLeft.y + bounds_.top, bottomRight.x + bounds_.left,
                       bottomRight.y + bounds_.top};
    const std::wstring icon = item.icon.empty() ? std::wstring() : options_.dataDirectory + L"\\icons\\" + item.icon;
    previewItem_ = index;
    leftAt_ = 0;
    if (!preview_.Show(g_instance, window_, {composition_.Get(), dwrite_.Get(), wic_.Get()}, windows, icon, cell,
                       monitor_, scale_)) {
        KillTimer(window_, kLingerTimer);
        return 0;
    }
#ifdef TBF_TEST
    if (g_leakOnPurpose == 9) preview_.LoseOne();
#endif
    SetTimer(window_, kLingerTimer, 60, nullptr);
    return static_cast<int>(windows.size());
}

void Panel::HidePreview() {
    KillTimer(window_, kHoverTimer);
    KillTimer(window_, kLingerTimer);
    previewItem_ = kNothing;
    preview_.Hide();
}

// Brings a window to the front, as choosing its picture on the taskbar does. Nothing here waits
// for the window's program.
void Panel::Switch(HWND chosen) {
    if (!open_ || !IsWindow(chosen)) return;
    Log(L"panel: switched to a window");
    if (IsIconic(chosen)) ShowWindowAsync(chosen, SW_RESTORE);
    const HWND popup = GetLastActivePopup(chosen);  // a dialog it is waiting on comes with it
    SetForegroundWindow(popup && IsWindowVisible(popup) ? popup : chosen);
    Close(L"window chosen");
}

LRESULT Panel::Answer(Query question, LPARAM extra) {
    if (question == Query::Paints) return static_cast<LRESULT>(paints_);
    if (question == Query::Open) return open_ ? 1 : 0;
    // Answered when closed too: a slide left running would then be a timer drawing unseen.
    if (question == Query::Sliding) return slide_.running || sweeping_ ? 1 : 0;
    if (question == Query::Pins) return MAKELONG(pinsMade_, pinsNot_);
    if (question == Query::Follows) return follows_;
    if (question == Query::Moving) return held_ || slide_.running || preview_.Fading() ? 1 : 0;
    if (!open_) return -1;
    Page& page = Current();
    switch (question) {
        case Query::Follow: return static_cast<LRESULT>(followToken_);
        case Query::Callout: {
            const Bubble bubble = BubbleOf(page);
            return MAKELONG(std::lround(chrome_.TipX(bubble) - bubble.left), std::lround(bubble.right - bubble.left));
        }
        case Query::Depth: return static_cast<LRESULT>(pages_.size()) - 1;
        case Query::Scroll: return static_cast<LRESULT>(std::lround(page.scroll * scale_));
        case Query::MaxScroll: return static_cast<LRESULT>(std::lround(page.layout.MaxScroll() * scale_));
        case Query::Items: return ItemCount();
        case Query::Preview: return ShowPreview(static_cast<int>(extra));
        case Query::Selected: return page.selected;
        case Query::List: return listOpen_ ? static_cast<LRESULT>(listToken_) : 0;
        case Query::Thumb: {
            if (!page.layout.Scrolls()) return -1;
            const POINT at = ClientPoint(page, page.layout.width - 6.0f,
                                         page.layout.ThumbTop(page.scroll) + page.layout.ThumbHeight() / 2);
            return MAKELONG(at.x, at.y);
        }
        case Query::Cell: {
            const int item = static_cast<int>(extra);
            if (item < 0 || item >= ItemCount()) return -1;
            const Box cell = page.layout.Cell(item, page.scroll);
            const float x = (cell.left + cell.right) / 2, y = cell.top + metrics::kIconTop + metrics::kIcon / 2;
            if (y < page.layout.gridTop || y >= page.layout.gridTop + page.layout.GridHeight() || x < 0 ||
                x >= page.layout.width)
                return -1;
            const POINT at = ClientPoint(page, x, y);
            return MAKELONG(at.x, at.y);
        }
        case Query::Pages: return page.layout.pages;
        case Query::Page: return PageWanted();
        case Query::Dot: {
            const int dot = static_cast<int>(extra);
            if (!page.layout.Pages() || dot < 0 || dot >= page.layout.pages) return -1;
            const POINT at = ClientPoint(page, page.layout.DotX(dot), page.layout.DotY());
            return MAKELONG(at.x, at.y);
        }
        case Query::Back: {
            if (pages_.size() < 2) return -1;
            const Box button = BackBox();
            const POINT at = ClientPoint(page, (button.left + button.right) / 2, (button.top + button.bottom) / 2);
            return MAKELONG(at.x, at.y);
        }
        default: return -1;
    }
}

LRESULT Panel::Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case kToggleMessage: OnToggle(); return 0;
        case kQueryMessage: return Answer(static_cast<Query>(wParam), lParam);
        case kPreviewChose: Switch(reinterpret_cast<HWND>(wParam)); return 0;
        case run::kJumpMessage: return List(wParam, static_cast<run::Jump>(lParam));
        case run::kFollowMessage: return Follow(wParam, lParam);
        case kMenuMessage:  // not for another page than the one that asked
            if (open_ && wParam == generation_) Menu(listItem_ < ItemCount() ? listItem_ : kNothing, listClick_);
            return 0;
        case kPinMessage: PinWaiting(); return 0;
        case WM_COPYDATA: {  // another program asking us to open a folder, or to pin one
            const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            if (data && data->dwData == kPinRequest) return TakePin(*data);
            if (!data || data->dwData != kOpenRequest || data->cbData != sizeof(OpenRequest) || !data->lpData ||
                g_faults >= kMostFaults)  // refused: the stub then shows its menu instead
                return FALSE;
            {
                Lock lock(g_pendingLock);
                g_pending = *static_cast<const OpenRequest*>(data->lpData);
            }
            PostMessageW(window, kToggleMessage, 0, 0);  // reply first: the sender may hold the focus
            return TRUE;
        }
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) Deactivated();
            return 0;
        case kRefocusMessage: {
            if (!open_) return 0;
            const HWND front = GetForegroundWindow();
            if (front == window) return 0;
            presses_ |= Presses();
            if (presses_ || (front && !IsTaskbar(front))) {
                Close(L"focus lost");
                return 0;
            }
            ++refocused_;
            SetForegroundWindow(window);
            return 0;
        }
        case WM_KEYDOWN: Key(wParam); return 0;
        case WM_SYSKEYDOWN:
            if (wParam == VK_LEFT) return Back(true), 0;
            if (wParam == VK_F10 && GetKeyState(VK_SHIFT) < 0) return Key(VK_APPS), 0;  // as the menu key
            break;  // Alt+F4 and the like
        case WM_CHAR: Character(static_cast<wchar_t>(wParam)); return 0;
        case WM_MOUSEWHEEL:  // a row or a page a notch; touchpads send fractions of one
            if (!open_) return 0;
            if (!Current().layout.paged) {
                ScrollTo(Current().scroll - GET_WHEEL_DELTA_WPARAM(wParam) * metrics::kCellHeight / WHEEL_DELTA);
                return 0;
            }
            for (wheel_ += GET_WHEEL_DELTA_WPARAM(wParam); wheel_ <= -WHEEL_DELTA; wheel_ += WHEEL_DELTA)
                SlideTo(PageWanted() + 1);
            for (; wheel_ >= WHEEL_DELTA; wheel_ -= WHEEL_DELTA) SlideTo(PageWanted() - 1);
            return 0;
        case WM_MOUSEHWHEEL:  // sideways: the pages follow, and settle when it stops
            if (!open_ || !Current().layout.Pages()) return 0;
            if (!sweeping_) {
                StopSlide();
                sweeping_ = true;
                sweepFrom_ = Current().scroll;
                HidePreview();
                Current().hover = kNothing;
            }
            Drag(sweepFrom_, Current().scroll + GET_WHEEL_DELTA_WPARAM(wParam) * metrics::kCellWidth / WHEEL_DELTA);
            SetTimer(window, kSnapTimer, kSwipeQuietMs, nullptr);
            return 0;
        case WM_MOUSEMOVE: {
            if (!open_) return 0;
            Page& page = Current();
            if (!trackingMouse_) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
                trackingMouse_ = TrackMouseEvent(&track) != FALSE;
            }
            const POINTF point = PagePoint(lParam);
            if (dragging_) {
                const float travel = page.layout.GridHeight() - page.layout.ThumbHeight();
                if (travel > 0) ScrollTo((point.y - dragOffset_ - page.layout.gridTop) / travel * page.layout.MaxScroll());
                return 0;
            }
            if (mayPage_ && (wParam & MK_LBUTTON)) {
                const float moved = point.x - swipeStart_;
                if (!swiping_ && std::fabs(moved) * scale_ >= (std::max)(GetSystemMetrics(SM_CXDRAG), 6)) {
                    swiping_ = true;  // no longer a click on anything
                    pressed_ = kNothing;
                    SetCapture(window);
                    HidePreview();
                    page.hover = kNothing;
                }
                if (swiping_) {
                    Drag(swipeFrom_, swipeFrom_ - moved);
                    return 0;
                }
            }
            if (slide_.running) return 0;  // nothing under the pointer is staying there
            const int hover = page.layout.ItemAt(point.x, point.y, page.scroll);
            const bool over = pages_.size() > 1 && BackBox().Has(point.x, point.y);
            if (hover != page.hover || over != overBack_) {
                page.hover = hover;
                if (hover >= 0) page.selected = kNothing;
                if (hover != previewItem_) Hover(hover);
                overBack_ = over;
                Repaint();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            KillTimer(window_, kHoverTimer);
            if (open_ && (Current().hover != kNothing || overBack_)) {
                Current().hover = kNothing;
                overBack_ = false;
                Repaint();
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            if (!open_) return 0;
            Page& page = Current();
            const POINTF point = PagePoint(lParam);
            const Box body = {0, 0, page.layout.width, page.layout.height};
            if (!body.Has(point.x, point.y)) {  // in the shadow: as good as outside
                Close(L"clicked outside");
                return 0;
            }
            pressed_ = kNothing;
            mayPage_ = false;
            KillTimer(window_, kHoverTimer);  // a press is a choice, not a wish to look
            if (const int dot = page.layout.DotAt(point.x, point.y); dot >= 0) {
                SlideTo(dot);
                return 0;
            }
            if (page.layout.Pages() && point.y >= page.layout.gridTop &&
                point.y < page.layout.gridTop + page.layout.GridHeight()) {
                StopSlide();
                Repaint();  // squarely, if a slide was still under way
                mayPage_ = true;
                swipeStart_ = point.x;
                swipeFrom_ = page.scroll;
                swipeStarted_ = GetTickCount64();
            }
            if (page.layout.OnScrollbar(point.x, point.y)) {
                const float top = page.layout.ThumbTop(page.scroll);
                if (point.y >= top && point.y < top + page.layout.ThumbHeight()) {
                    dragging_ = true;
                    dragOffset_ = point.y - top;
                    SetCapture(window);
                } else {  // on the track: a page towards the press
                    ScrollTo(page.scroll + (point.y < top ? -page.layout.GridHeight() : page.layout.GridHeight()));
                }
                return 0;
            }
            pressed_ = pages_.size() > 1 && BackBox().Has(point.x, point.y)
                           ? kBack
                           : page.layout.ItemAt(point.x, point.y, page.scroll);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (dragging_) {  // letting go of the thumb chooses nothing
                EndDrag();
                return 0;
            }
            mayPage_ = false;
            if (swiping_) {  // nor does letting go of the pages
                swiping_ = false;
                ReleaseCapture();
                if (open_) LetGo(swipeFrom_, GetTickCount64() - swipeStarted_ < kFlickMs);
                return 0;
            }
            const int pressed = pressed_;
            pressed_ = kNothing;
            if (!open_) return 0;
            const POINTF point = PagePoint(lParam);
            if (pressed == kBack) {
                if (pages_.size() > 1 && BackBox().Has(point.x, point.y)) Back(false);
                return 0;
            }
            if (pressed >= 0 && pressed == Current().layout.ItemAt(point.x, point.y, Current().scroll))
                Activate(pressed, false);
            return 0;
        }
        case WM_RBUTTONUP: {
            if (!open_) return 0;
            const POINTF point = PagePoint(lParam);
            POINT screen = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(window, &screen);
            const int item = Current().layout.ItemAt(point.x, point.y, Current().scroll);
            listClick_ = screen;
            if (!OpenList(item)) Menu(item, screen);
            return 0;
        }
        case WM_XBUTTONUP:
            if (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) Back(false);
            return TRUE;
        case WM_CAPTURECHANGED:
            dragging_ = false;
            if (swiping_) {  // taken from us: the pages settle where they are
                swiping_ = false;
                if (open_) SlideTo(Current().layout.PageAt(Current().scroll));
            }
            mayPage_ = false;
            return 0;
        case WM_DISPLAYCHANGE:
            Close(L"the display changed");
            return 0;
        case WM_CLOSE:  // Alt+F4. The default destroys the window, which would end the panel thread.
            Close(L"asked to close");
            return 0;
        case WM_TIMER:
            if (wParam == kWatchTimer) {
                // TbfOpen.exe may still be finding out what the items stand for.
                if (open_ && GetTickCount64() - lookedAt_ >= 500) {
                    lookedAt_ = GetTickCount64();
                    if (targets_.Load(options_.dataDirectory) && Mark(Current())) Repaint();
                }
                // Should TbfOpen.exe end without a word, the list's absence says it is over.
                if (open_ && listOpen_ && listShown_) {
                    const HWND front = GetForegroundWindow();
                    wchar_t type[64] = L"";
                    GetClassNameW(front, type, ARRAYSIZE(type));
                    if (wcscmp(type, run::kListClass) == 0) {
                        listGone_ = 0;
                    } else if (!listGone_) {
                        listGone_ = GetTickCount64();
                    } else if (GetTickCount64() - listGone_ >= kListGoneMs) {
                        if (front == window)
                            DropList();
                        else
                            List(listToken_, run::Jump::Away);
                    }
                }
                if (open_ && deaf_) {
                    if (GetForegroundWindow() == window) {
                        deaf_ = false;
                    } else if (!(GetAsyncKeyState(VK_ESCAPE) & 0x8000)) {
                        escapeArmed_ = true;
                    } else if (escapeArmed_) {
                        Close(L"Esc");
                    }
                }
                if (open_) presses_ |= Presses();
                if (open_ && !menuOpen_ && !listOpen_ && GetForegroundWindow() != window && AnyButtonDown()) {
                    POINT cursor = {};
                    GetCursorPos(&cursor);
                    RECT page = Current().place;
                    OffsetRect(&page, bounds_.left, bounds_.top);
                    if (!PtInRect(&page, cursor) && !PtInRect(&pin_, cursor) && !preview_.Covers(cursor))
                        Close(L"clicked elsewhere");
                }
                return 0;
            }
            if (wParam == kLingerTimer) {
                POINT cursor = {};
                GetCursorPos(&cursor);
                if (preview_.Covers(cursor)) KillTimer(window, kHoverTimer);  // on the way, not on to another
                if (preview_.Keeps(cursor))
                    leftAt_ = 0;
                else if (!leftAt_)
                    leftAt_ = GetTickCount64();
                if (!preview_.Shown() || (leftAt_ && GetTickCount64() - leftAt_ >= kLingerMs)) HidePreview();
                return 0;
            }
            if (wParam == kSlideTimer) {  // runs until the slide is over
                SlideOn();
                return 0;
            }
            KillTimer(window, wParam);
            if (wParam == kSnapTimer && sweeping_) {
                sweeping_ = false;
                if (open_) LetGo(sweepFrom_, false);
            }
            if (wParam == kFollowTimer) {
                KillTimer(window_, kFollowTimer);
                if (open_ && !following_) StartFollowing();  // one watcher to an opening
            }
            if (wParam == kOpenTimer && waitingToOpen_) {
                if (PrimaryButtonDown() && GetTickCount64() - waitingSince_ < 800) {
                    pressedMeanwhile_ = true;
                    SetTimer(window, kOpenTimer, 15, nullptr);
                } else if (pressedMeanwhile_) {
                    // Perhaps the next click already, on another folder's pin: the taskbar says so in a
                    // moment, and then that is the one to open.
                    pressedMeanwhile_ = false;
                    SetTimer(window, kOpenTimer, 40, nullptr);
                } else {
                    waitingToOpen_ = false;
                    // That click is over: a press from here on, even while the folder is being drawn, is
                    // the next one.
                    static_cast<void>(Presses());
                    presses_ = 0;
                    Open(waiting_);
                }
            }
            if (wParam == kHoverTimer && open_) ShowPreview(previewItem_);
            if (wParam == kJumpTimer && open_ && listOpen_) Menu(listItem_ < ItemCount() ? listItem_ : kNothing, listClick_);
            if (wParam == kHideTimer) FinishClosing();
            if (wParam == kSettleTimer) Settle();
            if (wParam == kTypeTimer) typed_.clear();
            if (wParam == kProbeTimer && open_ && !probed_) {
                probed_ = true;
                if (const HWND tray = TaskbarOn(MonitorFromRect(&anchor_, MONITOR_DEFAULTTONEAREST))) {
                    RECT bar = {}, visible = {};
                    GetWindowRect(tray, &bar);
                    IntersectRect(&visible, &bar, &monitor_);
                    Log(L"panel: 1.2 s after opening, taskbar shows %ld of %ld px", visible.bottom - visible.top,
                        bar.bottom - bar.top);
                }
            }
            return 0;
        case kQuitMessage:
            if (menuOpen_) {  // leave the menu's loop first
                EndMenu();
                PostMessageW(window, kQuitMessage, 0, 0);
                return 0;
            }
            open_ = false;
            HoldTaskbar(nullptr);
            preview_.Release();  // while its window, which ours owns, is still there
            StopSlide();
            EndDrag();
            SetOwner(nullptr);
            DestroyWindow(window);  // also destroys the window's timers
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

// A fault in the panel's own code hides the panel instead of taking explorer down. With /EHa the
// objects owned by the unwound frames are still released.
void Panel::Fault(DWORD code, UINT message) {
    const int faults = ++g_faults;
    Log(L"panel: contained fault 0x%08lX in message 0x%X (%d of %d)", code, message, faults, kMostFaults);
    open_ = false;
    HoldTaskbar(nullptr);
    menuOpen_ = false;
    listOpen_ = false;
    waitingToOpen_ = false;
    HidePreview();
    EndDrag();
    slide_.running = sweeping_ = false;  // without touching the pages: this may be why we are here
    for (const UINT_PTR timer : {kSlideTimer, kSnapTimer, kWatchTimer, kProbeTimer, kFollowTimer, kTypeTimer, kOpenTimer,
                                 kHoverTimer, kLingerTimer, kJumpTimer})
        KillTimer(window_, timer);
    SetOwner(nullptr);
    ShowWindow(window_, SW_HIDE);
    if (faults >= kMostFaults) StandDown(L"too many faults");
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
    Panel* const panel = reinterpret_cast<Panel*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!panel) return DefWindowProcW(window, message, wParam, lParam);
    __try {
        return panel->Handle(window, message, wParam, lParam);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        panel->Fault(GetExceptionCode(), message);
        return 0;
    }
}

void RunPanel() {
    Panel panel(g_options);  // released before this function returns, and so before COM is shut down
    SetColours(SystemTheme());
    const HWND window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kPanelClass,
                                        kPanelTitle, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_instance, &panel);
    // On a right-to-left Windows a window can start out mirrored, and so would clicks and the window's
    // shape, but not what the compositor draws.
    if (window) SetWindowLongPtrW(window, GWL_EXSTYLE, GetWindowLongPtrW(window, GWL_EXSTYLE) & ~WS_EX_LAYOUTRTL);
    // The pin stub runs at our integrity level; nothing lower may ask for a folder.
    if (window && panel.CreateDevices(window)) {
        g_window = window;
        Log(L"panel: ready");
        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        g_window = nullptr;
    } else {
        Log(L"panel: could not be created (%lu)", GetLastError());
    }
    if (window && IsWindow(window)) DestroyWindow(window);
    panel.ReleaseDevices();
    EndTaskbarHold();
}

DWORD WINAPI ThreadMain(void*) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // The panel takes plain keys only. Without this, Windows attaches input-method state to the
    // thread when it makes a window, and keeps part of it after the thread has gone.
    ImmDisableIME(GetCurrentThreadId());
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    WNDCLASSEXW windowClass = {sizeof(windowClass)};
    windowClass.style = CS_DBLCLKS;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = g_instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);  // shared, never destroyed
    windowClass.lpszClassName = kPanelClass;
    if (RegisterClassExW(&windowClass)) {
        Preview::Register(g_instance);
        RunPanel();
        Preview::Unregister(g_instance);
        UnregisterClassW(kPanelClass, g_instance);  // Windows does not do this on DLL unload
    } else {
        Log(L"panel: could not register its window class (%lu)", GetLastError());
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

}  // namespace

bool Start(HINSTANCE instance, const Options& options) {
    if (g_thread) return true;
    g_instance = instance;
    g_options = options;
    g_faults = 0;
#ifdef TBF_TEST
    wchar_t value[4] = {};
    const DWORD length = GetEnvironmentVariableW(L"TBF_TEST_LEAK", value, ARRAYSIZE(value));
    g_leakOnPurpose = length && length < ARRAYSIZE(value) ? _wtoi(value) : 0;
    g_deviceReferences = 0;
    g_recolours = 0;
    g_remakeEveryTime = GetEnvironmentVariableW(L"TBF_TEST_REMAKE", nullptr, 0) != 0;
    apps::g_keepResolverAnswers = g_leakOnPurpose == 10;
#endif
    launch::Start(options.dryLaunch, options.moduleDirectory);
    g_thread = CreateThread(nullptr, 0, ThreadMain, nullptr, 0, nullptr);
    if (!g_thread) launch::Stop();
    return g_thread != nullptr;
}

bool Ready() {
    return g_window.load() != nullptr;
}

bool Healthy() {
    return g_window.load() != nullptr && g_faults < kMostFaults;
}

void Toggle(const OpenRequest& request) {
    const HWND window = g_window.load();
    if (!window) return;
    {
        Lock lock(g_pendingLock);
        g_pending = request;
    }
    PostMessageW(window, kToggleMessage, 0, 0);
}

void Stop() {
    if (!g_thread) return;
    // The thread may still be starting, so ask as soon as its window appears. There is no
    // timeout: unloading while it runs would crash, and abandoning it would leak.
    bool asked = false;
    do {
        const HWND window = g_window.load();
        if (!asked && window) asked = PostMessageW(window, kQuitMessage, 0, 0) != FALSE;
    } while (WaitForSingleObject(g_thread, 50) == WAIT_TIMEOUT);
    CloseHandle(g_thread);
    g_thread = nullptr;
    launch::Stop();
    apps::Settle();
    g_options = Options();
}

#ifdef TBF_TEST
unsigned long DeviceReferencesLeft() {
    return g_deviceReferences;
}

long Recolours() {
    return g_recolours;
}

void Trouble(long lose, long unable) {
    g_lose = lose;
    g_unable = unable;
}

long ThumbnailsLeft() {
    return Preview::Registered();
}

bool RenderPng(const std::wstring& path, const std::wstring& dataDirectory, const std::wstring& appId,
               const Picture& picture) {
    using namespace metrics;
    SetColours(picture.colours);
    ConfigStore store;
    const std::shared_ptr<const Config> config = store.Load(dataDirectory);
    const Folder* folder = config ? config->Find(appId.c_str()) : nullptr;
    if (!folder) return false;

    const float scale = picture.scale;
    Limits limits;
    limits.monitorWidth = picture.monitor.cx / scale;
    limits.monitorHeight = picture.monitor.cy / scale;
    limits.roomAbove = limits.monitorHeight - kButtonHeight - kGap - kScreenMargin;
    limits.widthShare = config->settings.maxWidthShare;
    limits.heightShare = config->settings.maxHeightShare;
    limits.paged = folder->paged;
    limits.maxColumns = folder->maxColumns;
    limits.maxRows = folder->maxRows;

    const Item* current = folder;
    const Item* parent = nullptr;
    for (const int index : picture.into) {
        if (index < 0 || index >= static_cast<int>(current->items.size())) return false;
        parent = current;
        current = &current->items[index];
    }
    const Layout layout = LayoutFor(static_cast<int>(current->items.size()), current->columns, limits);

    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;
    const UINT width = static_cast<UINT>(std::ceil((layout.width + 2 * kShadow) * scale));
    const UINT height = static_cast<UINT>(std::ceil((layout.height + kShadow + kShadowBelow) * scale));
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
    if (SUCCEEDED(hr))
        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (SUCCEEDED(hr))
        hr = wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap);
    if (SUCCEEDED(hr))
        hr = d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &target);
    Painter painter;
    if (FAILED(hr) || !painter.Create(dwrite.Get())) return false;

    IconCache icons;
    std::vector<std::wstring> labels;
    PageView view;
    view.items = &current->items;
    view.layout = &layout;
    view.title = current->name.c_str();
    view.back = parent ? parent->name.c_str() : nullptr;
    // In a paged folder the number is a page rather than rows.
    view.scroll = layout.paged ? layout.ScrollOf(static_cast<int>(picture.scrolledRows))
                               : Between(picture.scrolledRows * kCellHeight, 0.0f, layout.MaxScroll());
    view.hover = picture.hover;
    view.selected = picture.selected;
    view.calloutX = layout.width / 2;
    view.scale = scale;

    target->BeginDraw();
    target->Clear(D2D1::ColorF(0x7A8796));  // stands in for the wallpaper behind the panel
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                         D2D1::Matrix3x2F::Translation(kShadow * scale, kShadow * scale));
    hr = painter.DrawBubble(target.Get(), layout, view.calloutX);
    if (SUCCEEDED(hr)) hr = painter.DrawPage(target.Get(), view, icons, wic.Get(), dataDirectory + L"\\icons", labels);
    const HRESULT ended = target->EndDraw();
    if (FAILED(hr) || FAILED(ended)) return false;

    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    hr = wic->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr)) hr = frame->WriteSource(bitmap.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    return SUCCEEDED(hr);
}
#endif

}  // namespace tbf::panel
