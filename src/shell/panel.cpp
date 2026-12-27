#include "panelwindow.h"

#include <imm.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwctype>

#include "../common/util.h"
#include "../common/words.h"
#include "dragout.h"
#include "hold.h"
#include "log.h"
#include "look.h"
#include "onbar.h"
#include "pins.h"
#include "search.h"
#include "theme.h"

using tbf::words::Say;

namespace tbf::panel {

#ifdef TBF_TEST
int g_leakOnPurpose;
#endif
std::atomic<int> g_faults{0};

namespace {

SRWLOCK g_pendingLock = SRWLOCK_INIT;
Opening g_pending;
std::atomic<HWND> g_window{nullptr};
HANDLE g_thread;
HINSTANCE g_instance;
Options g_options;
#ifdef TBF_TEST
ULONG g_deviceReferences;
long g_recolours;  // times the graphics were recoloured, or for TBF_TEST_REMAKE made again
bool g_remakeEveryTime;
std::atomic<long> g_lose{0}, g_unable{0};  // openings to lose the device in; times it cannot be made
#endif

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

}  // namespace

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

void Panel::Begin() {
    reader_.Start(window_, this);
    bool mark = options_.markPins;
#ifdef TBF_TEST
    mark = mark || GetEnvironmentVariableW(L"TBF_TEST_MARKS", nullptr, 0) != 0;
#endif
    if (mark) marks_.Start(g_instance, window_, options_.dataDirectory);
    Listen(true);
}

// Releases in dependency order and makes Direct3D destroy what it had only queued.
void Panel::ReleaseDevices() {
    preview_.Release();
    menu_.Release();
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

// How a folder is laid out in the room there is.
static Limits LimitsFor(Limits limits, const Item& folder, bool mirrored) {
    limits.maxColumns = folder.size.columns;
    limits.maxRows = folder.size.rows;
    limits.exact = folder.size.exact;
    limits.fill = folder.fill.Within(mirrored);
    return limits;
}

// How large the body may get, of a folder's page and of those of the folders inside it.
struct Extent {
    float wide, tall;
};
static Extent MostOf(const Item& folder, const Limits& room) {
    const Limits limits = LimitsFor(room, folder, false);
    Extent most = {WidthLimit(limits), HeightLimit(limits, kTallestCell) - CalloutTall(limits)};
    for (const Item& inside : folder.items) {
        if (!inside.isFolder) continue;
        const Extent its = MostOf(inside, room);
        most = {(std::max)(most.wide, its.wide), (std::max)(most.tall, its.tall)};
    }
    return most;
}

Page Panel::PageOf(const Item& folder, const edit::Address& at) {
    Page page;
    page.folder = &folder;
    page.at = at;
    if (!folder.live.empty()) {
        page.own = std::make_shared<Item>();
        page.own->isFolder = true;
        page.own->name = folder.name;
        page.own->live = folder.live;
        page.own->most = folder.most;
        page.own->byName = folder.byName;
        page.own->columns = folder.columns;
        page.own->size = folder.size;
        page.own->fill = folder.fill;
        page.known = live::Read(options_.dataDirectory, *page.own, Manager());  // from the last time
        page.folder = page.own.get();
    }
    Lay(page);
    return page;
}

void Panel::Lay(Page& page) {
    if (page.kind == Kind::Question) {
        page.layout = LayoutToAsk();
        return;
    }
    const std::vector<Item>& items = page.folder->items;
    const int lines = painter_.Label(items, page.labels), count = static_cast<int>(items.size());
    const bool results = page.kind == Kind::Results;
    Limits limits = results ? limits_ : LimitsFor(limits_, *page.folder, mirrored_);
    if (results) limits.paged = false;
    limits.leastWide = outside_.wide;
    limits.leastTall = outside_.tall;
    // While letters are typed the panel keeps at least the width of four.
    page.layout = LayoutFor(results ? (std::max)(count, 4) : count, results || limits.maxColumns ? 0 : page.folder->columns, limits,
                            CellsFor(!page.folder->live.empty(), results ? (std::max)(lines, 2) : lines));
    page.layout.items = count;
    page.scroll = Between(page.scroll, 0.0f, page.layout.MaxScroll());
}

const Item* Panel::ItemAt(const Page& page, int index) const {
    if (index < 0 || index >= static_cast<int>(page.folder->items.size())) return nullptr;
    if (page.kind == Kind::Results && page.within.Any()) return edit::At(*config_, page.found[index]);
    return &page.folder->items[index];
}

edit::Address Panel::AddressOf(const Page& page, int index) const {
    if (index < 0 || index >= static_cast<int>(page.folder->items.size())) return {};
    if (page.kind == Kind::Results) return page.within.Any() ? page.found[index] : edit::Address();
    return page.at.Any() && page.folder->live.empty() ? page.at.Child(index) : edit::Address();
}

// The body of a page this large, beside the pin and within the monitor.
RECT Panel::BodyOf(float width, float bodyHeight) const {
    using namespace metrics;
    const float wide = width * scale_, tall = bodyHeight * scale_;
    const float out = (kGap + kCalloutHeight) * scale_, margin = kScreenMargin * scale_;
    float left, top;
    if (Upright(side_)) {
        const float middle = (anchor_.top + anchor_.bottom) / 2.0f - followedBy_;  // where the button was
        left = side_ == Side::Left ? anchor_.right + out : anchor_.left - out - wide;
        top = Between(middle - tall / 2, monitor_.top + margin, monitor_.bottom - margin - tall);
    } else {
        const float middle = (anchor_.left + anchor_.right) / 2.0f - followedBy_;
        left = Between(middle - wide / 2, monitor_.left + margin, monitor_.right - margin - wide);
        top = side_ == Side::Top ? anchor_.bottom + out : anchor_.top - out - tall;
        if (beside_) left = beside_ < 0 ? avoid_.left - margin - wide : avoid_.right + margin;
    }
    const LONG x = std::lround(left), y = std::lround(top);
    return {x, y, x + static_cast<LONG>(std::ceil(wide)), y + static_cast<LONG>(std::ceil(tall))};
}

// Puts a page beside the pin, inside the window.
void Panel::Place(Page& page) {
    const RECT body = BodyOf(page.layout.width, page.layout.bodyHeight);
    const auto pixels = [this](float units) { return static_cast<LONG>(std::ceil(units * scale_)); };
    page.place = {body.left - pixels(around_.left) - bounds_.left, body.top - pixels(around_.top) - bounds_.top,
                  body.right + pixels(around_.right) - bounds_.left, body.bottom + pixels(around_.bottom) - bounds_.top};
    page.callout = (Upright(side_) ? (anchor_.top + anchor_.bottom) / 2.0f - body.top
                                   : (anchor_.left + anchor_.right) / 2.0f - body.left) / scale_;
}

POINT Panel::Tip() const {
    const LONG gap = std::lround(metrics::kGap * scale_);
    const LONG x = (anchor_.left + anchor_.right) / 2 - bounds_.left, y = (anchor_.top + anchor_.bottom) / 2 - bounds_.top;
    switch (side_) {
        case Side::Top: return {x, anchor_.bottom + gap - bounds_.top};
        case Side::Left: return {anchor_.right + gap - bounds_.left, y};
        case Side::Right: return {anchor_.left - gap - bounds_.left, y};
        default: return {x, anchor_.top - gap - bounds_.top};
    }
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
                          D2D1::Matrix3x2F::Translation(left + std::ceil(around_.left * scale_),
                                                        top + std::ceil(around_.top * scale_)));
    PageView view;
    view.items = &page.folder->items;
    view.layout = &page.layout;
    view.title = page.folder->name.c_str();
    const bool current = !pages_.empty() && &page == &pages_.back();
    view.back = current && pages_.size() > 1 && page.kind == Kind::Folder ? pages_[pages_.size() - 2].folder->name.c_str() : nullptr;
    view.scroll = page.scroll;
    view.hover = page.hover;
    view.selected = page.selected;
    view.callout = page.callout;
    view.side = side_;
    view.scale = scale_;
    view.mirrored = mirrored_;
    view.running = &page.running;
    std::wstring prompt;
    if (page.kind == Kind::Results) {
        view.empty = search_.text.empty() ? L"" : page.known == live::Known::Nothing || page.known == live::Known::Partly ? Say(L"Looking\x2026") : Say(L"Nothing found");
        if (current && pages_.size() > 1) prompt = Say(L"Search in {0}", {pages_[pages_.size() - 2].folder->name});
        view.title = prompt.c_str();
    }
    else if (page.own)
        view.empty = Say(page.known == live::Known::Unreadable ? L"It cannot be read" : L"Looking\x2026");
    std::wstring question, aim;
    if (current) {
        view.over = over_;
        if (page.kind == Kind::Results) view.search = &search_;
        if (!notice_.empty()) view.hint = notice_.c_str(), view.action = noticeAction_;
        else if (lift_.moving && lift_.out) view.hint = Say(L"Let go to remove it");
        else if (outside_.over && outside_.on != DropOn::Nothing) aim = Say(L"Let go to put it in {0}", {AimName()}), view.hint = aim.c_str();
        else if ((holding_ || lift_.moving) && Editable(page) && !page.folder->items.empty())
            view.hint = page.folder->items.size() > 1 ? Say(L"Drag to rearrange, out to remove") : Say(L"Drag out to remove");
        view.kept = kept_;
        if (renaming_ >= 0) view.renamed = renaming_, view.name = &name_;
        if (lift_.moving) {
            view.moving = lift_.item;
            view.dragX = lift_.at.x;
            view.dragY = lift_.at.y;
            view.landing = lift_.landing;
            if (lift_.back) view.over = Part::Back;
        } else if (outside_.over) {
            view.landing = outside_.landing;
            if (outside_.back) view.over = Part::Back;
        }
        if (page.kind == Kind::Question) {
            question = Question();
            view.asked = page.folder;
            view.question = question.c_str();
            for (const Item& item : page.folder->items)
                if (item.isFolder) view.besides = Say(L"Its subfolders stay closed.");
            view.ticked = ticked_;
            view.focus = focus_;
        }
    }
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
    TellPlace();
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

// Makes the panel a stand-in's (dock.h), or nobody's. Never the taskbar's, which HoldTaskbar keeps up without that: while the
// Start menu is open Windows has the taskbar and all it owns in a higher layer than other programs' windows, and one that is
// let go of then stays there for good. What is dragged over the panel would never reach TbfOpen.exe's window again.
void Panel::SetOwner(HWND owner) {
    SetWindowLongPtrW(window_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
}

// Joins the panel's input queue with the taskbar's, or with nobody's: the other thing that being its window did. When the
// folder closes, Windows then gives the keyboard back to the program that had it before the click on the pin; it would be
// the taskbar otherwise, and one that hides itself would stay up. Only while the panel is on screen, and only while no mouse
// button is down: the taskbar must see the release of a press it saw.
void Panel::ShareInput(HWND tray) {
    const DWORD thread = tray ? GetWindowThreadProcessId(tray, nullptr) : 0;
    if (thread == sharedWith_) return;
    if (sharedWith_) AttachThreadInput(GetCurrentThreadId(), sharedWith_, FALSE);
    sharedWith_ = thread && AttachThreadInput(GetCurrentThreadId(), thread, TRUE) ? thread : 0;
}

bool IsStandIn(HWND window) {
    wchar_t name[64] = {};
    return GetClassNameW(window, name, ARRAYSIZE(name)) && wcscmp(name, kStandInClass) == 0;
}

// Only the folder that is open takes one, and one of ours: the panel is then its, as it is otherwise the taskbar's.
LRESULT Panel::TakeStandIn(HWND window, DWORD token) {
    if (!open_ || !docked_ || token != dockToken_) return 0;
    if (!window) return Close(L"icon pressed again"), 1;
    if (standIn_ || !IsStandIn(window)) return 0;
#ifdef TBF_TEST
    if (g_leakOnPurpose == 17) CoTaskMemAlloc(64);
#endif
    standIn_ = window;
    SetOwner(window);
    return 1;
}

// It goes at once, and the Dock's mark with it. Its end leaves the panel without an owner, not without a window.
void Panel::LeaveStandIn() {
    if (standIn_) PostMessageW(standIn_, kStandInOver, 0, 0);
    standIn_ = nullptr;
}

// TbfLoader.exe --dock says that it is there: the latest one counts.
LRESULT Panel::TakeHelper(HWND helper) {
    wchar_t name[64] = {};
    if (!GetClassNameW(helper, name, ARRAYSIZE(name)) || wcscmp(name, kHelperClass) != 0) return 0;
    helper_ = helper;
    TellHelper();
    if (open_ && docked_) PostMessageW(helper_, kFolderOpened, dockToken_, NumberOf(appId_.c_str()));
    return 1;
}

void Panel::TellHelper() {
    if (!helper_) return;
    if (!IsWindow(helper_)) {
        helper_ = nullptr;
        return;
    }
    PostMessageW(helper_, kFolderRuns, 0, 0);
    for (const std::wstring& folder : marks_.Folders()) PostMessageW(helper_, kFolderRuns, 1, NumberOf(folder.c_str()));
    PostMessageW(helper_, kFolderRuns, 2, 0);
}

// The sender waits for this answer, and COM cannot call out while it does: noted now, done after.
LRESULT Panel::TakePin(const COPYDATASTRUCT& data) {
    if (data.cbData != sizeof(PinRequest) || !data.lpData || pinsWaiting_.size() >= kMostPinsWaiting ||
        g_faults >= kMostFaults)
        return FALSE;
    PinWait pin = {*static_cast<const PinRequest*>(data.lpData), 0};
    pin.request.appId[ARRAYSIZE(pin.request.appId) - 1] = L'\0';
    pin.request.shortcut[ARRAYSIZE(pin.request.shortcut) - 1] = L'\0';
    pin.request.replaces[ARRAYSIZE(pin.request.replaces) - 1] = L'\0';
    Detail(L"pins: asked for %s%s", pin.request.appId, pin.request.replaces[0] ? L", in the place of another" : L"");
    NotePin(pin.request.appId, {PinOutcome::Waiting, S_OK});
    pinsWaiting_.push_back(pin);
    PostMessageW(window_, kPinMessage, 0, 0);
    return TRUE;
}

void Panel::PinsWaiting() {
    KillTimer(window_, kPinTimer);
    std::vector<PinWait> waiting;
    waiting.swap(pinsWaiting_);
    bool again = false;
    for (PinWait& pin : waiting) {
        const pins::Result result =
            pins::Put(pin.request.appId, pin.request.shortcut, pin.request.replaces, options_.moduleDirectory, options_.dataDirectory);
#ifdef TBF_TEST
        if (g_leakOnPurpose == 11) CoTaskMemAlloc(64);
#endif
        if (result.Passing() && ++pin.tries < kMostPinTries) {
            pinsWaiting_.push_back(pin);
            again = true;
            continue;
        }
        NotePin(pin.request.appId, result);
        ++(result.outcome == PinOutcome::Done ? pinsMade_ : pinsNot_);
    }
    if (again) SetTimer(window_, kPinTimer, kPinAgainMs, nullptr);
}

void Panel::NotePin(const wchar_t* appId, pins::Result result) {
    const LPARAM folder = NumberOf(appId);
    PinAnswer* answer = std::find_if(std::begin(pinAnswers_), std::end(pinAnswers_), [&](const PinAnswer& known) { return known.folder == folder; });
    if (answer == std::end(pinAnswers_)) {
        answer = &pinAnswers_[nextPinAnswer_];
        nextPinAnswer_ = (nextPinAnswer_ + 1) % ARRAYSIZE(pinAnswers_);
    }
    *answer = {folder, result};
}

LRESULT Panel::OutcomeOfPin(LPARAM folder) const {
    for (const PinAnswer& answer : pinAnswers_)
        if (folder && answer.folder == folder)
            return static_cast<LRESULT>(static_cast<ULONGLONG>(answer.result.outcome) << 32 | static_cast<DWORD>(answer.result.error));
    return 0;
}

// product.h: kGiveFront. Nobody loses the front by it who can be seen to have it.
static bool GiveFront(DWORD process) {
    const HWND front = GetForegroundWindow();
    DWORD owner = 0;
    wchar_t type[64] = L"";
    if (!front || !GetWindowThreadProcessId(front, &owner) || owner != GetCurrentProcessId() || !GetClassNameW(front, type, ARRAYSIZE(type)))
        return false;
    return wcscmp(type, L"ApplicationManager_DesktopShellWindow") == 0 && AllowSetForegroundWindow(process);
}

void Panel::OnToggle() {
    Opening request;
    {
        Lock lock(g_pendingLock);
        request = g_pending;
    }
    request.appId[ARRAYSIZE(request.appId) - 1] = L'\0';
    Detail(L"panel: asked for %s at %ld,%ld%s", request.appId, request.anchorX, request.anchorY,
           g_faults >= kMostFaults ? L", which has stood down" : request.docked ? L", by the Dock" : L"");
    if (g_faults >= kMostFaults) return;
    const bool same = appId_ == request.appId;
    const bool all = askAll_ == NumberOf(request.appId) && GetTickCount64() - askAllAt_ < 5000;  // no click on the pin, then
    if (!all) askAll_ = 0;
    if (waitingToOpen_ && !all && wcscmp(waiting_.appId, request.appId) == 0) {  // pressed twice before it opened
        waitingToOpen_ = false;
        KillTimer(window_, kOpenTimer);
        return;
    }
    if (open_ && same && !all) return Close(L"pin activated again");
    if (!all && GetTickCount64() < ignoreUntil_ && ignoreAppId_ == request.appId) {
        ignoreUntil_ = 0;
        if (!Presses()) return;  // this click is the one that just closed the panel, not a new one
    }
    if (!options_.takeFocus) return Open(request);  // no taskbar click to wait for
    if (request.docked && !PrimaryButtonDown()) {   // nor is that Dock Explorer's
        waitingToOpen_ = false;
        KillTimer(window_, kOpenTimer);
        static_cast<void>(Presses());
        presses_ = 0;
        return Open(request);
    }
    waiting_ = request;
    waitingToOpen_ = true;
    pressedMeanwhile_ = false;
    waitingSince_ = GetTickCount64();
    SetTimer(window_, kOpenTimer, 40, nullptr);
}

// What the taskbar the button is on looks like, 0xRRGGBB, or kNoColour if that cannot be told.
UINT32 Panel::BodyOn(const Opening& request, const Theme& system) {
    RECT bar = {};
    const HWND tray = TaskbarOn(MonitorFromPoint({request.anchorX + 2, request.anchorY + 2}, MONITOR_DEFAULTTONEAREST));
    if (tray && GetWindowRect(tray, &bar)) look_ = LookOn(look_, bar);
    const UINT32 seen = IsRectEmpty(&look_.bare) ? kNoColour : look::Seen(look_.bare);
    return seen != kNoColour ? seen : Told(look_, system);
}

void Panel::Open(const Opening& request) {
    // Windows' colours may have changed since the last time. The few pictures the compositor keeps in
    // them are drawn again where they are, and the pages are drawn at every opening anyway. The device
    // is not made again for this: a graphics driver in the process, as in explorer, can keep a heap
    // block for every device made (NVIDIA's does), and colours change as often as anyone likes.
    if (!open_) {
        const DockRequest& dock = request.dock;
        look_ = {};
        if (!request.docked && options_.ownTaskbar && look::Styled()) {
            look::Ask();
            look_ = look::Latest();
        }
        Theme now = SystemTheme();
        if (request.docked) now = DockTheme(now, dock.light != 0, dock.body, dock.ink, dock.accent);
        else if (look_.styled) {
            const UINT32 body = BodyOn(request, now);
            now = StyledTheme(now, look_, body);
            Log(L"panel: the taskbar is styled: %06lX (%hs), line %08lX, corners %.1f and %.1f, mark %.0f x %.0f in %08lX%s, plate %08lX, frame %08lX, read in %.2f ms", now.body,
                IsRectEmpty(&look_.bare) ? "told" : body == kNoColour ? "not seen" : "seen", look_.line, look_.corner, look_.plate, look_.mark.wide, look_.mark.tall, look_.mark.colour,
                look_.mark.bar ? L"" : L" (not shown)", look_.mark.plate, look_.mark.frame, look_.took);
        }
        if (!(now == Colours())) {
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
    const auto show = [&] {
        if (!Show(request)) return false;
        const bool all = askAll_ && askAll_ == NumberOf(request.appId);
        askAll_ = 0;
        if (all) OpenAll(pages_.front().at, kNothing);
        return true;
    };
    if (show()) return;
    if (deviceLost_) {
        // The only reason to make a second graphics device: the first was lost (a driver reset).
        Log(L"panel: graphics device lost, making a new one");
        if (Remake() && show()) return;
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
    open_ = kept_ = false;
    KillTimer(window_, kFollowTimer);
    KillTimer(window_, kWatchTimer);
    KillTimer(window_, kProbeTimer);
    HoldTaskbar(nullptr);
    LeaveStandIn();
    ShareInput(nullptr);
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

bool Panel::Show(const Opening& request) {
    using namespace metrics;
    KillTimer(window_, kHideTimer);
    KillTimer(window_, kSettleTimer);
    HideLayers();
    DropList();
    StopSlide();
    EndDrag();
    wheel_ = 0;
    kept_ = kept_ && open_;  // with another folder in it, too
    open_ = false;
    LeaveStandIn();  // of the folder this one takes the place of
    docked_ = request.docked;
    dockToken_ = request.dock.token;
    cards_ = request.dock.cards;
    middleCloses_ = request.dock.middleCloses != 0;

    if (launch::EditFailed()) store_.Forget();  // what the panel made of the folders is not what the file says
    config_ = store_.Load(options_.dataDirectory);
    const Folder* folder = config_ ? config_->Find(request.appId) : nullptr;
    const Settings settings = config_ ? config_->settings : Settings();
    words::Use(settings.language);
    mirrored_ = words::RightToLeft();
    appId_ = request.appId;
    missing_.isFolder = true;
    missing_.name = Say(L"Folder not found");

    const POINT inside = {request.anchorX + 2, request.anchorY + 2};
    const HMONITOR monitor = docked_ ? MonitorFromRect(&request.dock.icon, MONITOR_DEFAULTTONEAREST)
                                     : MonitorFromPoint(inside, MONITOR_DEFAULTTONEAREST);
    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    scale_ = dpiX / 96.0f;
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    monitor_ = info.rcMonitor;
    const LONG buttonWide = std::lround(kButtonWidth * scale_), buttonTall = std::lround(kButtonHeight * scale_);
    side_ = Side::Bottom;
    anchor_ = {request.anchorX, request.anchorY, request.anchorX + buttonWide, request.anchorY + buttonTall};
    RECT bar = {};
    if (docked_) {
        side_ = static_cast<Side>(request.dock.side);
        anchor_ = request.dock.icon;
    } else if (const HWND tray = options_.takeFocus ? TaskbarOn(monitor) : nullptr; tray && GetWindowRect(tray, &bar)) {
        side_ = SideOf(bar, monitor_);
        const float along = ButtonAlong(Upright(side_), Windows10(), SmallButtons());
        anchor_ = ButtonOn({request.anchorX, request.anchorY}, bar, monitor_, side_, std::lround(along * scale_));
        // A bar that stands free can reach higher than its buttons.
        if (RECT both; side_ == Side::Bottom && IntersectRect(&both, &look_.bar, &anchor_)) anchor_.top = (std::min)(anchor_.top, look_.bar.top);
    }
#ifdef TBF_TEST
    wchar_t wanted[2] = {};  // for the tests, whose windows have no taskbar beside them
    if (GetEnvironmentVariableW(L"TBF_TEST_SIDE", wanted, ARRAYSIZE(wanted)))
        side_ = wanted[0] == L't' ? Side::Top : wanted[0] == L'l' ? Side::Left : wanted[0] == L'r' ? Side::Right : Side::Bottom;
#endif
    around_ = Around(side_);
    followedBy_ = 0;  // before anything is placed by it
    following_ = false;
    pin_ = anchor_;
    avoid_ = request.avoid;

    limits_ = {};
    limits_.side = side_;
    limits_.monitorWidth = (monitor_.right - monitor_.left) / scale_;
    limits_.monitorHeight = (monitor_.bottom - monitor_.top) / scale_;
    // From the bar to the other end of the screen; beside an upright one there is all of its height.
    const LONG room = side_ == Side::Top    ? monitor_.bottom - anchor_.bottom
                      : side_ == Side::Left ? monitor_.right - anchor_.right
                      : side_ == Side::Right ? anchor_.left - monitor_.left
                                             : anchor_.top - monitor_.top;
    limits_.roomTall = Upright(side_) ? limits_.monitorHeight - 2 * kScreenMargin : room / scale_ - kGap - kScreenMargin;
    limits_.roomWide = Upright(side_) ? room / scale_ - kGap - kCalloutHeight - kScreenMargin : 0;
    limits_.widthShare = settings.maxWidthShare;
    limits_.heightShare = settings.maxHeightShare;
    limits_.paged = folder && folder->paged;
    const Item& pinned = folder ? static_cast<const Item&>(*folder) : missing_;
    // Nothing can be put in front of the Start menu: beside it, then, where the pin is if there is room for four, and with as
    // many in a row as fit.
    beside_ = 0;
    if (!Upright(side_) && avoid_.right > avoid_.left) {
        const Extent most = MostOf(pinned, limits_);
        const RECT body = BodyOf(most.wide, most.tall + CalloutTall(limits_));
        if (body.left < avoid_.right && body.right > avoid_.left && body.top < avoid_.bottom && body.bottom > avoid_.top) {
            const float before = (avoid_.left - monitor_.left) / scale_ - 2 * kScreenMargin, after = (monitor_.right - avoid_.right) / scale_ - 2 * kScreenMargin;
            const bool first = anchor_.left + anchor_.right < avoid_.left + avoid_.right;
            const float here = first ? before : after, there = first ? after : before;
            const bool own = here >= 4 * kCellWidth + 2 * kPadding || here >= there;
            beside_ = first == own ? -1 : 1;
            limits_.roomWide = (std::max)(own ? here : there, 1.0f);
        }
    }

    // The window is as large as the largest page may be, so that stepping between folders never
    // has to move or resize it; its region keeps it to the page on screen.
    Extent most = MostOf(pinned, limits_);
    most.wide = (std::max)(most.wide, WidthLimit(limits_));  // of a search
    most.tall = (std::max)(most.tall, HeightLimit(limits_, kTallestCell) - CalloutTall(limits_));
    const RECT asking = BodyOf(Asking::kWidth, AskingFor().height), largest = BodyOf(most.wide, most.tall);
    UnionRect(&bounds_, &largest, &asking);
    // While it is kept open, a folder may be given another size: it gets that as far as there is room in the window.
    limits_.roomWide = most.wide;
    limits_.roomTall = most.tall + CalloutTall(limits_);
    const auto edge = [this](float units) { return static_cast<LONG>(std::ceil(units * scale_)) + 1; };
    bounds_ = {bounds_.left - edge(around_.left), bounds_.top - edge(around_.top), bounds_.right + edge(around_.right),
               bounds_.bottom + edge(around_.bottom)};
    const LONG width = bounds_.right - bounds_.left, height = bounds_.bottom - bounds_.top;

    pages_.clear();
    pages_.reserve(8);
    edit::Address at;
    if (folder) at.root = static_cast<int>(folder - config_->folders.data());
    pages_.push_back(PageOf(pinned, at));
    ++generation_;
    reader_.Renew();
    over_ = pressedPart_ = Part::None;
    pressed_ = kNothing;
    search_ = Typing();
    renaming_ = kNothing;
    holding_ = false;
    lift_ = {};
    EndNotice();
    removed_.any = added_.any = false;
    refocused_ = 0;
    probed_ = false;
    Place(Current());
    if (request.dragged && Behind(Current())) {
        Log(L"panel: there is no room beside the Start menu");
        return false;
    }

    // From the Dock, Explorer's taskbar has no part in it: it is often hidden, and is not to be brought up.
    // Nor is the input shared while something is dragged: a button is down.
    const bool shown = settings.keepTaskbarShown && !docked_;
    SetOwner(nullptr);
    ShareInput(options_.takeFocus && shown && !request.dragged ? TaskbarOn(monitor) : nullptr);
    HoldTaskbar(shown ? TaskbarOn(monitor) : nullptr);
    SetWindowPos(window_, HWND_TOPMOST, bounds_.left, bounds_.top, width, height, SWP_NOACTIVATE);
    SetRegion(Current().place);
#ifdef TBF_TEST
    if (g_lose > 0) return --g_lose, deviceLost_ = true, false;
#endif

    Slot& slot = slots_[active_];
    EndTransition();  // of a step the last close cut short
    if (!Paint(slot, Current())) return false;
    if (FAILED(chrome_.Prepare(scale_, {width, height}, side_))) {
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
    if (!docked_) SetTimer(window_, kFollowTimer, kFollowAfterMs, nullptr);

    // Grow out of the point of the callout, which touches the pin.
    const POINT tip = Tip();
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
    if (options_.takeFocus && !request.dragged) {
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
    if (docked_ && helper_) PostMessageW(helper_, kFolderOpened, dockToken_, NumberOf(appId_.c_str()));
    SetTimer(window_, kProbeTimer, 1200, nullptr);
    // After the opening has been handed to the compositor, so that it never waits for this.
    FindTargets();
    AskForFiles(Current());
    LookForWindows();
    if (Mark(Current())) Repaint();
    reader_.Shown();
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
    EndRename(true);  // as File Explorer: a name typed is a name given
    EndLift();
    open_ = kept_ = false;
    outside_.over = outside_.opened = false;
    TellPlace();
    HoldTaskbar(nullptr);
    LeaveStandIn();
    DropList();
    HideLayers();
    StopSlide();
    EndDrag();
    KillTimer(window_, kWatchTimer);
    KillTimer(window_, kProbeTimer);
    KillTimer(window_, kNoticeTimer);
    KillTimer(window_, kFollowTimer);
    followWaiting_ = false;
    POINT tip = Tip();
    if (!pages_.empty()) {  // the button may have left the panel behind, which the window is cut to
        const RECT& place = Current().place;
        tip = {std::clamp(tip.x, place.left, place.right), std::clamp(tip.y, place.top, place.bottom)};
    }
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
    ShareInput(nullptr);  // both first, or hiding would hand the focus to them
    SetOwner(nullptr);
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
    open_programs_ = {};
    config_.reset();
    removed_ = {};
    added_ = {};
    if (edited_) {
        // The folders' own pictures, and those of the pins, are drawn by Settings.
        edited_ = false;
        launch::Post({options_.moduleDirectory + L"\\TbfSettings.exe", L"--after-edit", L"", launch::Verb::Open});
    }
}

Bubble Panel::BubbleOf(const Page& page) const {
    const float left = page.place.left + std::ceil(around_.left * scale_);
    const float top = page.place.top + std::ceil(around_.top * scale_);
    return {left, top, left + page.layout.width * scale_, top + page.layout.bodyHeight * scale_,
            (Upright(side_) ? top : left) + page.callout * scale_};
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
        for (const float y : {(std::min)(before.top, after.top), (std::max)(before.bottom, after.bottom)})
            reach = (std::max)(reach, std::hypot(x - centre.x, y - centre.y));
    // And the callout's point, which is outside the body.
    const D2D1_POINT_2F point = chrome_.Point(after);
    reach = (std::max)(reach, std::hypot(point.x - centre.x, point.y - centre.y));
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

void Panel::Reshape(const Bubble& before) {
    if (!open_) return;
    EndTransition();
    Page& page = Current();
    Place(page);
    if (!Paint(slots_[active_], page)) return Close(L"could not draw");
    const Bubble after = BubbleOf(page);
    const bool same = std::fabs(before.left - after.left) + std::fabs(before.top - after.top) +
                          std::fabs(before.right - after.right) + std::fabs(before.bottom - after.bottom) < 1.0f;
    if (!motion::Wanted() || same) {
        chrome_.Set(after);
        morph_ = {after, after, 0, 0};
        SetRegion(page.place);
    } else {
        RECT both;
        UnionRect(&both, &region_, &page.place);
        SetRegion(both);
        chrome_.Morph(before, after, {kReshapeSeconds, motion::kSettle});
        morph_ = {before, after, GetTickCount64(), kReshapeSeconds};
        SetTimer(window_, kSettleTimer, static_cast<UINT>(kReshapeSeconds * 1000) + 40, nullptr);
    }
    composition_->Commit();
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

// Where the middle of the button is now. Only along the bar is followed: a button that has gone to another
// monitor, or well off the bar's line, leaves the panel as it is.
LRESULT Panel::Follow(WPARAM token, LPARAM where) {
    if (!open_ || token != followToken_) return 0;
    const int x = GET_X_LPARAM(where), y = GET_Y_LPARAM(where);
    const bool upright = Upright(side_);
    const LONG along = upright ? y : x;
    const LONG across = upright ? x - (anchor_.left + anchor_.right) / 2 : y - (anchor_.top + anchor_.bottom) / 2;
    // The bar itself may still be on its way up from behind the screen's edge.
    if (x == run::kNowhere || along < (upright ? monitor_.top : monitor_.left) ||
        along >= (upright ? monitor_.bottom : monitor_.right) || std::abs(across) > std::lround(metrics::kButtonHeight / 2 * scale_))
        return 1;
    followAt_ = along;
    followWaiting_ = true;
    ApplyFollow();
    return 1;
}

// The panel stays where it is and its callout goes after the button, as far as the panel's edge.
void Panel::ApplyFollow() {
    if (!followWaiting_ || !open_ || held_ || pages_.empty()) return;  // after a step, in Settle
    followWaiting_ = false;
    const bool upright = Upright(side_);
    const LONG by = followAt_ - (upright ? anchor_.top + anchor_.bottom : anchor_.left + anchor_.right) / 2;
    if (std::abs(by) < 2 * scale_) return;  // the two ways of placing the button may differ by a pixel
    const Bubble before = Shape();
    OffsetRect(&anchor_, upright ? 0 : by, upright ? by : 0);
    followedBy_ += by;
    for (Page& page : pages_) page.callout += by / scale_;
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

// A page is worked out left to right. In a language written the other way it is turned round here, and in
// the drawing (Painter), and nowhere else.
POINT Panel::ClientPoint(const Page& page, float x, float y) {
    if (mirrored_) x = page.layout.width - x;
    return {page.place.left + static_cast<LONG>(std::ceil(around_.left * scale_)) + std::lround(x * scale_),
            page.place.top + static_cast<LONG>(std::ceil(around_.top * scale_)) + std::lround(y * scale_)};
}

POINTF Panel::PagePoint(LPARAM lParam) {
    const Page& page = Current();
    const float x = (GET_X_LPARAM(lParam) - page.place.left - std::ceil(around_.left * scale_)) / scale_;
    const float y = (GET_Y_LPARAM(lParam) - page.place.top - std::ceil(around_.top * scale_)) / scale_;
    return {mirrored_ ? page.layout.width - x : x, y};
}

POINT Panel::MiddleOf(const Page& page, int index) {
    if (index < 0 || index >= static_cast<int>(page.folder->items.size()))
        return ClientPoint(page, page.layout.width / 2, metrics::kHeader / 2);
    const Box cell = page.layout.Cell(index, page.scroll);
    return ClientPoint(page, (cell.left + cell.right) / 2, cell.top + metrics::kIconTop + page.layout.icon / 2);
}

RECT Panel::OnScreen(const Page& page, const Box& box) {
    const POINT a = ClientPoint(page, box.left, box.top), b = ClientPoint(page, box.right, box.bottom);
    return {(std::min)(a.x, b.x) + bounds_.left, a.y + bounds_.top, (std::max)(a.x, b.x) + bounds_.left, b.y + bounds_.top};
}

void Panel::Step(int into, bool keyboard) {
    const Item* const item = ItemAt(Current(), into);
    if (!item) return;
    StopSlide();
    EndDrag();
    EndNotice();
    wheel_ = 0;
    const POINT centre = MiddleOf(Current(), into);
    const Bubble before = Shape();
    Current().hover = kNothing;
    Page page = PageOf(*item, AddressOf(Current(), into));
    page.openedFrom = into;
    page.selected = keyboard && !page.folder->items.empty() ? 0 : kNothing;
    pages_.push_back(std::move(page));
    ++generation_;
    reader_.Renew();
    over_ = Part::None;
    DropList();
    HideLayers();
    Place(Current());
    Mark(Current());
    Log(L"panel: into \"%s\"", Current().folder->name.c_str());
    Transition(before, centre, true);
    AskForFiles(Current());
    Attend();
}

void Panel::Back(bool keyboard) {
    if (!open_ || pages_.size() < 2) return;
    StopSlide();
    EndDrag();
    EndLift();
    EndRename(true);
    EndNotice();
    if (!open_) return;
    wheel_ = 0;
    int from = Current().openedFrom;
    const bool searched = Current().kind == Kind::Results;
    const std::wstring files = Current().own ? Current().own->live : std::wstring();
    const Bubble before = Shape();
    pages_.pop_back();
    ++generation_;
    reader_.Renew();
    over_ = Part::None;
    Page& parent = Current();
    DropList();
    HideLayers();
    // What it showed may have changed meanwhile: the files, or the folders by an edit further in.
    if (parent.kind == Kind::Results) {
        FillResults(parent);
    } else if (parent.own) {
        ReadFiles(parent);
        const std::vector<Item>& items = parent.folder->items;
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].isFolder && items[i].live == files) from = static_cast<int>(i);
    }
    const float scroll = parent.scroll;
    Lay(parent);
    parent.scroll = Between(scroll, 0.0f, parent.layout.MaxScroll());
    Place(parent);
    Mark(parent);
    parent.hover = kNothing;
    Log(L"panel: back to \"%s\"", parent.folder->name.c_str());
    if (searched) {
        parent.selected = kNothing;
        Reshape(before);
    } else {
        if (keyboard && from >= 0 && from < static_cast<int>(parent.folder->items.size())) parent.selected = from;
        else if (parent.kind != Kind::Results) parent.selected = kNothing;
        Transition(before, MiddleOf(parent, from), false);
    }
    Attend();
}

void Panel::Activate(int index, bool keyboard, launch::Verb verb) {
    if (!open_ || index < 0 || index >= ItemCount()) return;
    const Item& item = Current().folder->items[index];
    if (item.isFolder) return Step(index, keyboard);
    if (item.target.empty()) return;
    if (verb == launch::Verb::Open && item.runAsAdmin) verb = launch::Verb::RunAsAdmin;
    Log(L"panel: chose \"%s\"", item.name.c_str());
    AllowSetForegroundWindow(ASFW_ANY);  // while we still have the foreground to give
    launch::Post({item.target, item.args, item.workingDir, verb, {}, docked_});
    Leave(L"item chosen");
}

// A program or a shortcut, which the taskbar has a list of its own for.
bool Panel::HasList(const Item& item) {
    const auto ends = [&](const wchar_t* end) {
        const size_t length = wcslen(end);
        return item.target.size() > length && _wcsicmp(item.target.c_str() + item.target.size() - length, end) == 0;
    };
    return !item.isFolder && (ends(L".exe") || ends(L".lnk") || _wcsnicmp(item.target.c_str(), L"shell:AppsFolder\\", 17) == 0);
}

// The taskbar's own list, which is Windows'. Shift or Ctrl with the click asks for our menu, which has what the list leaves
// out; and on the Dock of RustyFiles there is only that, with the list's entries in it.
bool Panel::OpenList(int index, bool plain) {
    if (docked_ || plain || index < 0 || index >= ItemCount()) return false;
    const Page& page = Current();
    const Item& item = page.folder->items[index];
    if (!HasList(item)) return false;
    HideLayers();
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
        case run::Jump::Chosen: Leave(L"chosen from the list"); return 1;
        case run::Jump::Away:  // a press on the pin closes the panel by itself
            if (!PtInRect(&page, cursor) && !PtInRect(&pin_, cursor)) {
                Leave(L"clicked elsewhere");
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
    edit::Address at = Current().kind == Kind::Question ? edit::Address() : AddressOf(Current(), index);
    const Item* const item = at.Any() ? edit::At(*config_, at) : nullptr;
    // Among files, or with nothing under the pointer: the nearest folder that Settings has.
    for (size_t i = pages_.size(); !at.Any() && i-- > 0;) at = pages_[i].at;
    run::Append(line, at.Any() ? config_->folders[at.root].appId : appId_);
    const Item* folder = at.Any() ? &config_->folders[at.root] : nullptr;
    for (size_t i = 0; i < at.steps.size(); ++i) {
        const Item& next = folder->items[at.steps[i]];
        run::Append(line, i + 1 < at.steps.size() || !item || item->isFolder ? run::kAtStep : run::kAtItem);
        run::Append(line, std::to_wstring(at.steps[i]) + L"|" + next.name);
        folder = &next;
    }
    return line.size() < 16000 ? line : std::wstring();  // a command line has an end
}

void Panel::Edit(int index) {
    const std::wstring where = WhereAt(index);
    AllowSetForegroundWindow(ASFW_ANY);  // while we still have the foreground to give
    launch::Post({options_.moduleDirectory + L"\\TbfSettings.exe", where, L"", launch::Verb::Open});
    Close(L"editing");
}

// The menu of an item, or of the folder where there is none under the pointer. From the Dock it has what the Dock's menu
// of an icon has: the item's name, which opens it, and at the end what is done to its windows.
void Panel::OpenMenu(int index, POINT screen) {
    if (!open_) return;
    DropList();
    HideLayers();
    EndRename(true);
    if (!open_ || Current().kind == Kind::Question) return;
    const Page& page = Current();
    const Item* const source = ItemAt(page, index);
    asked_ = {};
    asked_.index = source ? index : kNothing;
    asked_.at = source ? AddressOf(page, index) : page.at;
    asked_.generation = generation_;
    if (source) {
        asked_.target = source->target;
        Select(index);
    }
    // What is asked of the folder: the one under the pointer, or the one shown.
    const Item* const folder = !source ? page.folder : source->isFolder ? source : nullptr;
    const int all = folder && asked_.at.Any() && folder->live.empty() && (source || page.kind == Kind::Folder) ? Startable(*folder) : 0;
    if (folder) asked_.directory = folder->live;

    std::vector<rows::Row> all_;
    const auto entry = [&all_](MenuCommand command, Sign sign, const wchar_t* words) {
        all_.push_back({rows::Row::Kind::Entry, command, words, sign});
    };
    const auto line = [&all_] {
        if (!all_.empty()) all_.push_back({rows::Row::Kind::Line});
    };
    if (source) {
        entry(kMenuOpen, source->isFolder ? Sign::Location : Sign::Open, Say(L"Open"));
        if (docked_) {
            all_.back().text = source->name;
            all_.back().picture = PictureOf(*source);
            all_.back().strong = true;
        }
        if (IsFile(*source)) {
            entry(kMenuRunAsAdmin, Sign::Admin, Say(L"Run as administrator"));
            entry(kMenuShow, Sign::Location, Say(L"Open file location"));
            if (docked_) entry(kMenuProperties, Sign::Properties, Say(L"Properties"));
        }
    }
    if (all) entry(kMenuOpenAll, Sign::Grid, folder->unasked ? Say(L"Open everything in it") : Say(L"Open everything in it\x2026"));
    if (!asked_.directory.empty()) {
        Item files;  // as they were the last time, with the row that is meant here at their end
        files.live = asked_.directory;
        live::Read(options_.dataDirectory, files, Manager());
        entry(kMenuExplore, Sign::Location, (files.items.empty() ? live::OpenIn(Manager()) : files.items.back().name).c_str());
    }
    if (source && Editable(page)) {
        line();
        entry(kMenuRename, Sign::Rename, Say(L"Rename"));
        entry(kMenuRemove, Sign::Remove, Say(L"Remove from the folder"));
    }
    line();
    entry(kMenuEdit, Sign::Edit, Say(L"Edit folder\x2026"));
    if (docked_ && source && !source->isFolder) {
        LookForWindows();
        const apps::Identity identity = targets_.Of(*source);
        if (identity.Any()) asked_.windows = apps::WindowsOf(identity, windows_);
        if (const size_t count = asked_.windows.size()) {
            line();
            entry(kMenuClose, Sign::Close, Say(L"Close window"));
            if (count > 1) all_.back().text = Say(L"Close all windows ({0})", {std::to_wstring(count)});
            entry(kMenuEnd, Sign::End, Say(L"End task"));
        }
    }

    Menu::Where where;
    const RECT cell = source ? OnScreen(page, page.layout.Cell(index, page.scroll)) : RECT();
    if (docked_ && source) where.cell = &cell;
    where.at = screen;
    where.monitor = monitor_;
    where.scale = scale_;
    where.mirrored = mirrored_;
    where.dock = docked_;
    if (options_.dryLaunch) {  // a test has the panel out of the way of whoever is at the computer, and the menu goes there too
        RECT panel = {};
        GetWindowRect(window_, &panel);
        OffsetRect(&where.monitor, panel.right - where.monitor.right, panel.bottom - where.monitor.bottom);
    }
    if (!menu_.Show(g_instance, window_, {composition_.Get(), dwrite_.Get(), wic_.Get()}, std::move(all_), where)) return;
#ifdef TBF_TEST
    if (g_leakOnPurpose == 18) CoTaskMemAlloc(64);
#endif
    reader_.Renew();
    reader_.Attend(reader::kWhole, true);
    if (docked_ && source && HasList(*source)) AskForEntries(*source);
}

void Panel::DropMenu() {
    if (!menu_.Shown()) return;
    menu_.Hide();
    asked_ = {};
    if (!open_) return;
    reader_.Renew();
    Attend();
}

void Panel::MenuChosen(int command, unsigned token) {
    if (!menu_.Shown() || token != menu_.Token()) return;
    const auto asked = std::move(asked_);
    DropMenu();
    if (!open_ || asked.generation != generation_) return;
    const auto start = [this](launch::Request request, const wchar_t* reason) {
        AllowSetForegroundWindow(ASFW_ANY);  // while we still have the foreground to give
        launch::Post(std::move(request));
        Leave(reason);
    };
    if (command >= kMenuEntries) {
        const size_t which = command - kMenuEntries;
        if (which >= asked.entries.size()) return;
        const Item& entry = asked.entries[which];
        return start({entry.target, entry.args, entry.workingDir, launch::Verb::Open, {}, docked_}, L"chosen from the program's list");
    }
    switch (command) {
        case kMenuOpen: return Activate(asked.index, false);
        case kMenuRunAsAdmin: return Activate(asked.index, false, launch::Verb::RunAsAdmin);
        case kMenuShow: return start({asked.target, L"", L"", launch::Verb::ShowInExplorer, {}, docked_}, L"location shown");
        case kMenuProperties: return start({asked.target, L"", L"", launch::Verb::Properties}, L"properties shown");
        case kMenuEdit: return Edit(asked.index);
        case kMenuOpenAll: return OpenAll(asked.at, asked.index);
        case kMenuExplore: return start({asked.directory, L"", L"", launch::Verb::Open, {}, docked_}, L"opened in the file manager");
        case kMenuRename: return StartRename(asked.index);
        case kMenuRemove: return Remove(asked.index);
        case kMenuClose:  // as their title bars' close buttons would; a program may still ask about unsaved work
            for (const HWND each : asked.windows) PostMessageW(each, WM_SYSCOMMAND, SC_CLOSE, 0);
            return Leave(L"windows closed");
        case kMenuEnd: {
            launch::Request request;
            request.verb = launch::Verb::End;
            request.command = {run::kEnd};
            for (const HWND each : asked.windows) {
                DWORD process = 0;
                GetWindowThreadProcessId(each, &process);
                request.command.push_back(std::to_wstring(reinterpret_cast<INT_PTR>(each)) + L":" + std::to_wstring(process));
            }
            return start(std::move(request), L"task ended");
        }
    }
}

// TbfOpen.exe reads the list that the program has on the taskbar: what it can do, and its latest files.
void Panel::AskForEntries(const Item& item) {
    launch::Request request;
    request.verb = launch::Verb::List;
    request.command = {run::kEntries,
                       options_.dataDirectory,
                       std::to_wstring(reinterpret_cast<INT_PTR>(window_)),
                       std::to_wstring(menu_.Token()),
                       std::to_wstring(std::lround(rows::kPicture * scale_)),
                       words::Language(),
                       item.target,
                       item.args,
                       item.workingDir};
    launch::Post(std::move(request));
}

// Its answer: a line for each part's title and for each entry, whose words are between tabs.
LRESULT Panel::TakeEntries(const COPYDATASTRUCT& data) {
    if (!menu_.Shown() || !data.lpData || data.cbData < sizeof(DWORD) || data.cbData > kMostEntriesBytes) return 0;
    DWORD token = 0;
    memcpy(&token, data.lpData, sizeof(token));
    if (token != menu_.Token()) return 0;
    std::wstring said((data.cbData - sizeof(token)) / sizeof(wchar_t), L'\0');
    memcpy(said.data(), static_cast<const char*>(data.lpData) + sizeof(token), said.size() * sizeof(wchar_t));
    std::vector<rows::Section> sections;
    const Item* const source = ItemAt(Current(), asked_.index);
    const std::wstring picture = source ? PictureOf(*source) : std::wstring();  // for those without one of their own
    asked_.entries.clear();
    for (size_t at = 0; at < said.size();) {
        const size_t end = (std::min)(said.find(L'\n', at), said.size());
        std::vector<std::wstring> parts;
        for (size_t from = at; from <= end;) {
            const size_t to = (std::min)(said.find(L'\t', from), end);
            parts.push_back(said.substr(from, to - from));
            from = to + 1;
        }
        at = end + 1;
        if (parts.size() == 1) {
            sections.push_back({parts[0], {}});
        } else if (parts.size() == 5 && !sections.empty() && !parts[0].empty() && !parts[2].empty()) {
            rows::Row row;
            row.command = kMenuEntries + static_cast<int>(asked_.entries.size());
            row.text = parts[0];
            row.picture = parts[1].empty() ? picture : parts[1];
            Item entry;
            entry.target = parts[2];
            entry.args = parts[3];
            entry.workingDir = parts[4];
            asked_.entries.push_back(std::move(entry));
            sections.back().entries.push_back(std::move(row));
        }
    }
    menu_.Add(std::move(sections));
    reader_.Renew();
    return 1;
}

// The file with an item's picture, or nothing.
std::wstring Panel::PictureOf(const Item& item) const {
    const bool path = item.icon.find(L'\\') != std::wstring::npos;  // a file's picture, which is not among the icons
    return item.icon.empty() || path ? item.icon : options_.dataDirectory + L"\\icons\\" + item.icon;
}

void Panel::ScrollTo(float scroll) {
    if (!open_) return;
    Page& page = Current();
    scroll = Between(scroll, 0.0f, page.layout.MaxScroll());
    if (scroll == page.scroll) return;
    page.scroll = scroll;
    HideLayers();
    Repaint();
}

void Panel::ScrollDown(float by) {
    const Page& page = Current();
    ScrollTo(page.layout.Rises() ? page.scroll - by : page.scroll + by);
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
    HideLayers();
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
    } else {
        page.scroll = Between(page.layout.Reveal(item, page.scroll), 0.0f, page.layout.MaxScroll());
    }
    Repaint();
    Attend();
}

void Panel::Key(WPARAM key) {
    if (!open_) return;
    Page& page = Current();
    const bool control = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (renaming_ >= 0) {
        if (key == VK_RETURN || key == VK_TAB) return EndRename(true);
        if (key == VK_ESCAPE) return EndRename(false);
        if (key == VK_UP || key == VK_DOWN) return EndRename(true);
        if (MoveIn(name_, key)) Repaint();
        return;  // the letters come as such
    }
    if (lift_.moving) {
        if (key == VK_ESCAPE) EndLift(), Repaint();
        return;
    }
    if (page.kind == Kind::Question) {
        constexpr Part kOrder[] = {Part::Check, Part::Open, Part::Cancel};
        const int at = focus_ == Part::Check ? 0 : focus_ == Part::Open ? 1 : 2;
        switch (key) {
            case VK_ESCAPE:
            case VK_BACK:
            case VK_BROWSER_BACK: return Back(true);
            case VK_RETURN: return Press(focus_ == Part::Check ? Part::Open : focus_);
            case VK_SPACE: return Press(focus_);
            case VK_TAB:
            case VK_LEFT:
            case VK_RIGHT:
            case VK_UP:
            case VK_DOWN: {
                const bool on = key == VK_TAB ? !shift : key == VK_DOWN || key == (mirrored_ ? VK_LEFT : VK_RIGHT);
                focus_ = kOrder[(at + (on ? 1 : 2)) % 3];
                Repaint();
                return Attend();
            }
        }
        return;
    }
    if (mirrored_ && (key == VK_LEFT || key == VK_RIGHT)) key = key == VK_LEFT ? VK_RIGHT : VK_LEFT;
    const int selected = page.selected, count = ItemCount();
    const Layout::Way way = {key == VK_LEFT ? -1 : key == VK_RIGHT ? 1 : 0, key == VK_UP ? -1 : key == VK_DOWN ? 1 : 0};
    const bool searching = page.kind == Kind::Results;
    if (control && Editable(page)) {
        switch (key) {
            case VK_LEFT:
            case VK_RIGHT:
            case VK_UP:
            case VK_DOWN: return selected < 0 ? void() : MoveBy(page.layout.Toward(selected, way) - selected);
            case VK_DELETE: return Remove(selected);
            case 'Z': return Undo();
        }
    }
    if (control && key == 'F' && !searching) return StartSearch(0);
    if (key == VK_F2) return StartRename(selected);
    // With nothing chosen, the arrows start on the page in view.
    const int top = page.layout.paged ? PageWanted() * page.layout.PerPage() : 0;
    const int from = selected >= 0 ? selected : (page.hover >= 0 ? page.hover : top);
    const bool fresh = selected < 0;  // the first arrow only shows where we are
    switch (key) {
        case VK_ESCAPE:
            if (lift_.moving) return EndLift(), Repaint();  // it stays where it was
            return pages_.size() > 1 ? Back(true) : Close(L"Esc");
        case VK_BACK:  // while searching it takes a letter away
            if (searching) return;
            erased_ = true;
            return Back(true);
        case VK_BROWSER_BACK: return Back(true);
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN: {
            const int to = fresh || !count ? from : page.layout.Toward(from, way);
            return Select(to >= 0 && to < count ? to : from);
        }
        case VK_HOME: return Select(0);
        case VK_END: return Select(count - 1);
        case VK_PRIOR:
        case VK_NEXT: return Select(from + ((key == VK_NEXT) != page.layout.Rises() ? 1 : -1) * page.layout.PerPage());
        case VK_TAB:
            if (count) Select(fresh ? 0 : (from + (shift ? count - 1 : 1)) % count);
            return;
        case VK_RETURN: {
            const Item* const item = ItemAt(page, selected);
            if (control && !shift && item && item->isFolder) return OpenAll(AddressOf(page, selected), selected);
            if (control && shift && CanRunAsAdmin(selected)) return Activate(selected, true, launch::Verb::RunAsAdmin);
            return Activate(selected, true);
        }
        case VK_SPACE: return searching ? void() : Activate(selected, true);
        case VK_APPS: {
            if (selected < 0) return;
            const Box cell = page.layout.Cell(selected, page.scroll);
            POINT at = ClientPoint(page, (cell.left + cell.right) / 2, cell.top + metrics::kIconTop);
            ClientToScreen(window_, &at);
            listClick_ = at;
            if (!OpenList(selected, shift || control)) OpenMenu(selected, at), menu_.Key(VK_HOME, false), Attend();
            return;
        }
    }
}

void Panel::Deactivated() {
    if (!open_ || listOpen_ || draggingOut_ || Staying()) return;
    presses_ |= Presses();
    // Pressing our own pin takes the focus first; its Launch must not reopen us.
    POINT cursor = {};
    GetCursorPos(&cursor);
    if (PtInRect(&pin_, cursor) && (presses_ & kPrimaryPress)) {
        if (!docked_) {  // the Dock starts nothing for a press on what it takes for running
            ignoreUntil_ = GetTickCount64() + 5000;
            ignoreAppId_ = appId_;
        }
        return Close(L"pin pressed");
    }
    // Right after opening, the taskbar can take the focus back as it finishes the click. Not once a
    // button has gone down again: that is the next click, often on another folder's pin, and taking the
    // focus from the taskbar in the middle of it would make it drop the click.
    // Nor is it the user's doing when the Start menu goes away, or the window that something was dragged out of comes to the
    // front, now that it has been dropped here.
    const ULONGLONG now = GetTickCount64();
    if (options_.takeFocus && !presses_ && (now - openedAt_ < 700 || now - droppedAt_ < kSettlesMs) && refocused_ < 3) {
        PostMessageW(window_, kRefocusMessage, 0, 0);
        return;
    }
    Close(L"focus lost");
}

void Panel::LookForWindows() {
    targets_.Load(options_.dataDirectory);
    windows_ = apps::OpenWindows();
    open_programs_ = apps::Running(windows_);
}

// Has TbfOpen.exe find out what the programs and shortcuts of these folders are filed under, once for each
// state of the folders.
void Panel::FindTargets() {
    if (store_.Written() == resolvedFor_) return;
    resolvedFor_ = store_.Written();
    launch::Post({options_.dataDirectory, L"", L"", launch::Verb::Resolve});
}

bool Panel::IsOpen(const Item& item) const {
    const auto open = [this](const Item& program) { return open_programs_.Has(targets_.Of(program)); };
    if (!item.isFolder) return open(item);
    return (!config_ || config_->settings.markFolders) && Marked(item, open);
}

bool Panel::Mark(Page& page) {
    std::vector<char> running;
    const int count = page.kind == Kind::Question ? 0 : static_cast<int>(page.folder->items.size());
    running.reserve(count);
    for (int i = 0; i < count; ++i) {
        const Item* const item = ItemAt(page, i);
        running.push_back(item && IsOpen(*item));
    }
    if (running == page.running) return false;
    page.running = std::move(running);
    return true;
}

// The same for the folders on the taskbar, open or not: a change of the windows there, of the folders or
// of the taskbar has been heard of (marks.h).
void Panel::MarkPins() {
    const std::shared_ptr<const Config> config = store_.Load(options_.dataDirectory);
    if (!config || !config->settings.markFolders) {
        marks_.Clear();
        return TellHelper();
    }
    FindTargets();
    LookForWindows();
    const auto open = [this](const Item& program) { return open_programs_.Has(targets_.Of(program)); };
    std::vector<std::wstring> folders;
    for (const Folder& folder : config->folders)
        if (Marked(folder, open)) folders.push_back(folder.id.empty() ? folder.appId : folder.id);
    marks_.Set(std::move(folders), marks_.Now());
    TellHelper();
    if (open_) {
        if (Mark(Current())) Repaint();
    } else {
        windows_.clear();
        open_programs_ = {};
    }
}

// Like the taskbar: a moment's rest on a program's icon shows its windows. Moving away does not
// hide them at once (the linger timer does), or the pointer could never reach them.
void Panel::Hover(int item) {
    KillTimer(window_, kHoverTimer);
    previewItem_ = item;
    if (item < 0 || listOpen_ || lift_.moving || renaming_ >= 0 || Current().folder->items[item].isFolder) return;
    UINT wait = 0;
    if (!SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &wait, 0) || !wait) wait = 400;
    if (docked_) {
        if (cards_) SetTimer(window_, kHoverTimer, preview_.Shown() ? kDockNextMs : kDockHoverMs, nullptr);
        return;
    }
    SetTimer(window_, kHoverTimer, preview_.Shown() ? kNextPreviewMs : wait, nullptr);
}

int Panel::ShowPreview(int index) {
    if (!open_ || menu_.Shown() || listOpen_ || dragging_ || index < 0 || index >= ItemCount()) return 0;
    Page& page = Current();
    const Item& item = page.folder->items[index];
    LookForWindows();  // what is open may have changed since the folder was
    if (Mark(page)) Repaint();
    const apps::Identity identity = targets_.Of(item);
    const std::vector<HWND> windows = identity.Any() ? apps::WindowsOf(identity, windows_) : std::vector<HWND>();

    const RECT cell = OnScreen(page, page.layout.Cell(index, page.scroll));
    const std::wstring icon = PictureOf(item);
    previewItem_ = index;
    leftAt_ = 0;
    if (!preview_.Show(g_instance, window_, {composition_.Get(), dwrite_.Get(), wic_.Get()}, windows, icon, cell,
                       monitor_, scale_, docked_ ? Preview::Manner{true, cards_ / 100.0f, middleCloses_} : Preview::Manner())) {
        KillTimer(window_, kLingerTimer);
        return 0;
    }
#ifdef TBF_TEST
    if (g_leakOnPurpose == 9) preview_.LoseOne();
#endif
    SetTimer(window_, kLingerTimer, 60, nullptr);
    return static_cast<int>(windows.size());
}

void Panel::HideLayers() {
    KillTimer(window_, kHoverTimer);
    KillTimer(window_, kLingerTimer);
    previewItem_ = kNothing;
    preview_.Hide();
    DropMenu();
}

// Brings a window to the front, as choosing its picture on the taskbar does. Nothing here waits
// for the window's program.
void Panel::Switch(HWND chosen) {
    if (!open_ || !IsWindow(chosen)) return;
    Log(L"panel: switched to a window");
    if (IsIconic(chosen)) ShowWindowAsync(chosen, SW_RESTORE);
    const HWND popup = GetLastActivePopup(chosen);  // a dialog it is waiting on comes with it
    SetForegroundWindow(popup && IsWindowVisible(popup) ? popup : chosen);
    Leave(L"window chosen");
}

LRESULT Panel::Answer(Query question, LPARAM extra) {
    if (question == Query::Paints) return static_cast<LRESULT>(paints_);
    if (question == Query::Open) return open_ ? 1 : 0;
    if (question == Query::Menu) {
        if (extra < 0) return menu_.Token();
        const auto& rows = menu_.Rows();
        return !extra ? static_cast<LRESULT>(rows.size()) : extra <= static_cast<LPARAM>(rows.size()) ? rows[extra - 1].command : -1;
    }
    // Answered when closed too: a slide left running would then be a timer drawing unseen.
    if (question == Query::Sliding) return slide_.running || sweeping_ ? 1 : 0;
    if (question == Query::Pins) return MAKELONG(pinsMade_, pinsNot_);
    if (question == Query::Follows) return follows_;
    if (question == Query::Marks) return MAKELONG(marks_.Shown(), marks_.Token());
    if (question == Query::Readers) return reader::Reader::Handed();
    if (question == Query::Dragging) return MAKELONG(outside_.token != 0, kept_);
    if (question == Query::Moving) return held_ || slide_.running || preview_.Fading() ? 1 : 0;
    if (!open_) return -1;
    Page& page = Current();
    switch (question) {
        case Query::Follow: return static_cast<LRESULT>(followToken_);
        case Query::Callout: {
            const Bubble bubble = BubbleOf(page);
            const bool upright = Upright(side_);
            const float from = upright ? bubble.top : bubble.left, to = upright ? bubble.bottom : bubble.right;
            return MAKELONG(std::lround(chrome_.TipAt(bubble) - from), std::lround(to - from));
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
            const float x = (cell.left + cell.right) / 2, y = cell.top + metrics::kIconTop + page.layout.icon / 2;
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
        case Query::Kind: return static_cast<LRESULT>(page.kind);
        case Query::Part: {
            const Asking ask = AskingFor();
            const Part part = static_cast<Part>(extra);
            const Box box = part == Part::Check    ? ask.check
                            : part == Part::Open   ? ask.open
                            : part == Part::Cancel ? ask.cancel
                            : part == Part::Action && noticeAction_ ? painter_.ActionButton(noticeAction_, page.layout)
                            : part == Part::Search ? Painter::SearchButton(page.layout)
                            : part == Part::Settings ? Painter::SettingsButton(page.layout)
                            : part == Part::Keep ? Painter::KeepButton(page.layout)
                                                   : Box{};
            if (box.right <= box.left) return -1;
            const POINT at = ClientPoint(page, (box.left + box.right) / 2, (box.top + box.bottom) / 2);
            return MAKELONG(at.x, at.y);
        }
        case Query::Renaming: return renaming_;
        case Query::Lifted: return lift_.moving ? lift_.item : -1;
        case Query::Running: return extra >= 0 && extra < static_cast<LPARAM>(page.running.size()) ? page.running[extra] : -1;
        case Query::Look: return static_cast<LRESULT>(page.look);
        default: return -1;
    }
}

LRESULT Panel::Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case kToggleMessage: wParam ? OpenForDrag(wanted_) : OnToggle(); return 0;
        case kQueryMessage: return Answer(static_cast<Query>(wParam), lParam);
        case kPreviewChose: Switch(reinterpret_cast<HWND>(wParam)); return 0;
        case run::kJumpMessage: return List(wParam, static_cast<run::Jump>(lParam));
        case run::kFollowMessage: return Follow(wParam, lParam);
        case run::kListMessage: return Files(wParam, lParam);
        case WM_GETOBJECT:
            if (static_cast<LONG>(lParam) == reader::kAsked) {
#ifdef TBF_TEST
                if (g_leakOnPurpose == 16) CoTaskMemAlloc(64);
#endif
                return reader_.Answer(window, wParam, lParam);
            }
            break;
        case kMenuMessage:  // not for another page than the one that asked
            if (open_ && wParam == generation_) OpenMenu(listItem_ < ItemCount() ? listItem_ : kNothing, listClick_);
            return 0;
        case kPinMessage: PinsWaiting(); return 0;
        case kPinOutcome: return OutcomeOfPin(lParam);
        case kGiveFront: return GiveFront(static_cast<DWORD>(wParam));
        case kStandInMessage: return TakeStandIn(reinterpret_cast<HWND>(wParam), static_cast<DWORD>(lParam));
        case kHelperMessage: return TakeHelper(reinterpret_cast<HWND>(wParam));
        case kAskAll:
            askAll_ = lParam;
            askAllAt_ = GetTickCount64();
            return 1;
        case kTakeFocus:
            if (open_ && docked_ && GetForegroundWindow() != window) SetForegroundWindow(window);
            return 0;
        case kDragBegan:
            dragger_ = reinterpret_cast<HWND>(wParam);
            dragSpent_ = false;
            LookForDrag();
            return 0;
        case kDragMessage: return DragAt(static_cast<DWORD>(wParam), lParam);
        case kDropAsk: return TellWhere(static_cast<DWORD>(wParam));
        case reader::kAskMessage: return reader_.Told(wParam);
        case kMenuChose: MenuChosen(static_cast<int>(wParam), static_cast<unsigned>(lParam)); return 0;
        case kUseMessage:
            if (!open_ || static_cast<unsigned>(lParam) != generation_) return 0;
            if (menu_.Shown()) return menu_.Choose(static_cast<int>(wParam) - kRows), 0;
            if (const int id = static_cast<int>(wParam); id >= kParts) Press(static_cast<Part>(id - kParts));
            else Activate(id, true);
            return 0;
        case WM_COPYDATA: {  // another program asking us to open a folder, or to pin one
            const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            if (data && data->dwData == kPinRequest) return TakePin(*data);
            if (data && data->dwData == kEntriesFound) return TakeEntries(*data);
            if (data && data->dwData == kDragRequest) return TakeDrag(*data);
            if (data && data->dwData == kDropped) return TakeDropped(*data);
            if (data && data->dwData == kSpots) {
#ifdef TBF_TEST
                if (g_leakOnPurpose == 15) CoTaskMemAlloc(64);
#endif
                return marks_.Take(*data);
            }
            Opening opening;
            if (g_faults >= kMostFaults || !data || !data->lpData) return FALSE;  // the stub then shows its menu instead
            if (data->dwData == kOpenRequest && data->cbData == sizeof(OpenRequest)) {
                static_cast<OpenRequest&>(opening) = *static_cast<const OpenRequest*>(data->lpData);
            } else if (data->dwData == kDockRequest && data->cbData == sizeof(DockRequest)) {
                opening.docked = true;
                opening.dock = *static_cast<const DockRequest*>(data->lpData);
                const RECT& icon = opening.dock.icon;
                if (icon.right <= icon.left || icon.bottom <= icon.top || opening.dock.side > static_cast<DWORD>(Side::Right) ||
                    !opening.dock.token)
                    return FALSE;
                opening.anchorX = icon.left;
                opening.anchorY = icon.top;
                memcpy(opening.appId, opening.dock.appId, sizeof(opening.appId));
            } else {
                return FALSE;
            }
            {
                Lock lock(g_pendingLock);
                g_pending = opening;
            }
            PostMessageW(window, kToggleMessage, 0, 0);  // reply first: the sender may hold the focus
            return TRUE;
        }
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) Deactivated();
            return 0;
        case kRefocusMessage: {
            if (!open_ || Staying()) return 0;
            const HWND front = GetForegroundWindow();
            if (front == window) return 0;
            presses_ |= Presses();
            if (presses_ || (front && !IsTaskbar(front) && !(docked_ && IsStandIn(front)) && GetTickCount64() - droppedAt_ >= kSettlesMs)) {
                Close(L"focus lost");
                return 0;
            }
            ++refocused_;
            SetForegroundWindow(window);
            return 0;
        }
        case WM_KEYDOWN:
            // The Start menu comes by way of the taskbar, which is not to lose the focus to us then. Told by this message, as
            // others ask whether the key has gone down and take that away. Not for one still held: Windows+3 opens a folder.
            if ((wParam == VK_LWIN || wParam == VK_RWIN) && !(lParam & (1 << 30))) presses_ |= kOtherPress;
            if (wParam == VK_CONTROL && !holding_ && open_) {
                holding_ = true;
                Repaint();
            }
            erased_ = false;
            if (menu_.Shown()) {
                if (wParam == VK_ESCAPE || wParam == VK_APPS) DropMenu();
                else if (menu_.Key(wParam, GetKeyState(VK_SHIFT) < 0)) Attend();
                return 0;
            }
            // A key still held down from what brought the question up does not answer it.
            if (open_ && Current().kind == Kind::Question && (lParam & (1 << 30))) return 0;
            Key(wParam);
            return 0;
        case WM_KEYUP:
            if (wParam == VK_CONTROL && holding_) {
                holding_ = false;
                if (open_) Repaint();
            }
            return 0;
        case WM_SYSKEYDOWN:
            if (menu_.Shown() && wParam != VK_F4) return DropMenu(), 0;
            if (wParam == static_cast<WPARAM>(mirrored_ ? VK_RIGHT : VK_LEFT)) return Back(true), 0;
            if (wParam == VK_F10 && GetKeyState(VK_SHIFT) < 0) return Key(VK_APPS), 0;  // as the menu key
            break;  // Alt+F4 and the like
        case WM_CHAR:
            if (!menu_.Shown()) return Character(static_cast<wchar_t>(wParam)), 0;
            if (wParam > L' ') menu_.Letter(static_cast<wchar_t>(wParam)), Attend();
            return 0;
        case WM_MOUSEWHEEL:  // a row or a page a notch; touchpads send fractions of one
            if (!open_) return 0;
            if (!Current().layout.paged) {
                ScrollDown(-GET_WHEEL_DELTA_WPARAM(wParam) * Current().layout.cellHeight / WHEEL_DELTA);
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
                HideLayers();
                Current().hover = kNothing;
            }
            Drag(sweepFrom_, Current().scroll + (mirrored_ ? -1 : 1) * GET_WHEEL_DELTA_WPARAM(wParam) * metrics::kCellWidth / WHEEL_DELTA);
            SetTimer(window, kSnapTimer, kSwipeQuietMs, nullptr);
            return 0;
        case WM_MOUSEMOVE: {
            if (!open_ || menu_.Shown()) return 0;
            if (!trackingMouse_) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
                trackingMouse_ = TrackMouseEvent(&track) != FALSE;
                if (kept_) Freshen();
                if (!open_) return 0;
            }
            Page& page = Current();
            const POINTF point = PagePoint(lParam);
            if (dragging_) {
                const float travel = page.layout.GridHeight() - page.layout.ThumbHeight();
                if (travel > 0) ScrollTo(page.layout.Above((point.y - dragOffset_ - page.layout.gridTop) / travel * page.layout.MaxScroll()));
                return 0;
            }
            if (lift_.item >= 0 && (wParam & MK_LBUTTON)) {
                const float moved = std::hypot(point.x - lift_.from.x, point.y - lift_.from.y) * scale_;
                if (!lift_.moving && moved >= (std::max)(GetSystemMetrics(SM_CXDRAG), 5)) {
                    lift_.moving = true;
                    pressed_ = kNothing;
                    page.hover = page.selected = kNothing;
                    HideLayers();
                    EndNotice();
                    SetCapture(window);
                    SetTimer(window, kLiftTimer, 40, nullptr);
                }
                if (lift_.moving) Lift(point);
                return 0;
            }
            if (!carried_.empty() && (wParam & MK_LBUTTON)) {
                if (std::hypot(point.x - lift_.from.x, point.y - lift_.from.y) * scale_ >= (std::max)(GetSystemMetrics(SM_CXDRAG), 5)) DragOut();
                return 0;
            }
            if (mayPage_ && (wParam & MK_LBUTTON)) {
                const float moved = point.x - swipeStart_;
                if (!swiping_ && std::fabs(moved) * scale_ >= (std::max)(GetSystemMetrics(SM_CXDRAG), 6)) {
                    swiping_ = true;  // no longer a click on anything
                    pressed_ = kNothing;
                    SetCapture(window);
                    HideLayers();
                    page.hover = kNothing;
                }
                if (swiping_) {
                    Drag(swipeFrom_, swipeFrom_ - moved);
                    return 0;
                }
            }
            if (slide_.running) return 0;  // nothing under the pointer is staying there
            const int hover = page.layout.ItemAt(point.x, point.y, page.scroll);
            const Part over = PartAt(point);
            if (hover != page.hover || over != over_) {
                page.hover = hover;
                if (hover >= 0 && page.kind != Kind::Results) page.selected = kNothing;
                if (hover != previewItem_) Hover(hover);
                over_ = over;
                Repaint();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            KillTimer(window_, kHoverTimer);
            if (open_ && (Current().hover != kNothing || over_ != Part::None)) {
                Current().hover = kNothing;
                over_ = Part::None;
                Repaint();
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            if (!open_) return 0;
            if (menu_.Shown()) {  // the press puts it away and does nothing more
                pressed_ = kNothing;
                pressedPart_ = Part::None;
                return DropMenu(), 0;
            }
            Page& page = Current();
            const POINTF point = PagePoint(lParam);
            const float out = metrics::kCalloutHeight;  // it has the callout beside it
            const Box body = {-(side_ == Side::Left ? out : 0), -(side_ == Side::Top ? out : 0),
                              page.layout.width + (side_ == Side::Right ? out : 0),
                              page.layout.bodyHeight + (side_ == Side::Bottom ? out : 0)};
            if (!body.Has(mirrored_ ? page.layout.width - point.x : point.x, point.y)) {  // in the shadow: as good as outside
                Leave(L"clicked outside");
                return 0;
            }
            if (renaming_ >= 0) {  // done with the name; the press does nothing more
                EndRename(true);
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
                    ScrollDown(point.y < top ? -page.layout.GridHeight() : page.layout.GridHeight());
                }
                return 0;
            }
            pressedPart_ = PartAt(point);
            pressed_ = pressedPart_ == Part::None ? page.layout.ItemAt(point.x, point.y, page.scroll) : kNothing;
            if (pressed_ >= 0 && (wParam & MK_CONTROL) && Editable(page)) {  // to be moved, not opened
                lift_ = {};
                lift_.item = pressed_;
                lift_.from = point;
                mayPage_ = false;
            }
            carried_.clear();
            // The last one is not a file but the way to all of them.
            if (page.own && pressed_ >= 0 && pressed_ + 1 < ItemCount()) {
                const Item& file = page.own->items[pressed_];
                carried_ = file.isFolder ? file.live : file.target;
                lift_.from = point;
                mayPage_ = false;  // a file is dragged out; the pages turn by the wheel and the dots
            }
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
            const Part part = pressedPart_;
            carried_.clear();
            pressed_ = kNothing;
            pressedPart_ = Part::None;
            if (lift_.item >= 0) {
                const int item = lift_.item;
                const bool moving = lift_.moving;
                Drop();
                if (open_ && !moving) Select(item);
                return 0;
            }
            if (!open_) return 0;
            const POINTF point = PagePoint(lParam);
            if (part != Part::None) {
                if (PartAt(point) == part) Press(part);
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
            if (!OpenList(item, (wParam & (MK_SHIFT | MK_CONTROL)) != 0)) OpenMenu(item, screen);
            return 0;
        }
        case WM_MBUTTONUP: {  // as on a folder of a browser's bookmarks
            if (!open_) return 0;
            const POINTF point = PagePoint(lParam);
            const int item = Current().layout.ItemAt(point.x, point.y, Current().scroll);
            if (const Item* const folder = ItemAt(Current(), item); folder && folder->isFolder) OpenAll(AddressOf(Current(), item), item);
            return 0;
        }
        case WM_XBUTTONUP:
            if (GET_XBUTTON_WPARAM(wParam) == XBUTTON1) Back(false);
            return TRUE;
        case WM_CAPTURECHANGED:
            if (lift_.moving) {  // taken from us: it stays where it was
                lift_ = {};
                KillTimer(window, kLiftTimer);
                if (open_) Repaint();
            }
            dragging_ = false;
            if (swiping_) {  // taken from us: the pages settle where they are
                swiping_ = false;
                if (open_) SlideTo(Current().layout.PageAt(Current().scroll));
            }
            mayPage_ = false;
            return 0;
        case WM_DISPLAYCHANGE:
            Close(L"the display changed");
            marks_.Moved();
            return 0;
        case WM_SETTINGCHANGE:
            marks_.Told(wParam, reinterpret_cast<const wchar_t*>(lParam));
            break;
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
                // The Dock takes the focus from nobody, so a press on it has to be seen here even while we have it;
                // but not one that began in the panel.
                if (open_ && !listOpen_ && !draggingOut_ && !Staying() && AnyButtonDown() &&
                    (GetForegroundWindow() != window || (docked_ && !GetCapture()))) {
                    POINT cursor = {};
                    GetCursorPos(&cursor);
                    RECT page = Current().place;
                    OffsetRect(&page, bounds_.left, bounds_.top);
                    if (!PtInRect(&page, cursor) && !PtInRect(&pin_, cursor) && !preview_.Covers(cursor) && !menu_.Covers(cursor))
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
                if (!preview_.Shown() || (leftAt_ && GetTickCount64() - leftAt_ >= kLingerMs)) HideLayers();
                return 0;
            }
            if (wParam == kSlideTimer) {  // runs until the slide is over
                SlideOn();
                return 0;
            }
            if (wParam == kLiftTimer) {
                LiftOn();
                return 0;
            }
            if (wParam == kDragTimer) {
                DragOn();
                return 0;
            }
            if (wParam == Marks::kTimer) {
                if (marks_.Tick(open_)) MarkPins();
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
            if (wParam == kPinTimer) PinsWaiting();
            if (wParam == kFindTimer && open_ && Current().kind == Kind::Results) AskForFound(Current());
            if (wParam == kHoverTimer && open_) ShowPreview(previewItem_);
            if (wParam == kJumpTimer && open_ && listOpen_) OpenMenu(listItem_ < ItemCount() ? listItem_ : kNothing, listClick_);
            if (wParam == kHideTimer) FinishClosing();
            if (wParam == kSettleTimer) Settle();
            if (wParam == kNoticeTimer) {
                EndNotice();
                if (open_) Repaint();
            }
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
            if (draggingOut_) {  // leave the drag's loop first
                dragout::Cancel();
                PostMessageW(window, kQuitMessage, 0, 0);
                return 0;
            }
            open_ = false;
            outside_ = {};
            HoldTaskbar(nullptr);
            LeaveStandIn();
            marks_.Stop();
            Listen(false);
            OnBarOver();
            reader_.Stop();
            preview_.Release();  // while their windows, which ours owns, are still there
            menu_.Release();
            StopSlide();
            EndDrag();
            ShareInput(nullptr);
            SetOwner(nullptr);
            DestroyWindow(window);  // also destroys the window's timers
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    if (marks_.Heard(message, wParam)) return 0;
    return DefWindowProcW(window, message, wParam, lParam);
}

// A fault in the panel's own code hides the panel instead of taking explorer down. With /EHa the
// objects owned by the unwound frames are still released.
void Panel::Fault(DWORD code, UINT message) {
    const int faults = ++g_faults;
    Log(L"panel: contained fault 0x%08lX in message 0x%X (%d of %d)", code, message, faults, kMostFaults);
    open_ = kept_ = false;
    outside_ = {};
    HoldTaskbar(nullptr);
    LeaveStandIn();
    listOpen_ = false;
    waitingToOpen_ = false;
    HideLayers();
    EndDrag();
    slide_.running = sweeping_ = false;  // without touching the pages: this may be why we are here
    renaming_ = kNothing;
    lift_ = {};
    for (const UINT_PTR timer : {kSlideTimer, kSnapTimer, kWatchTimer, kProbeTimer, kFollowTimer, kNoticeTimer, kLiftTimer, kOpenTimer,
                                 kHoverTimer, kLingerTimer, kJumpTimer, kFindTimer, kDragTimer})
        KillTimer(window_, timer);
    ShareInput(nullptr);
    SetOwner(nullptr);
    ShowWindow(window_, SW_HIDE);
    if (faults >= kMostFaults) StandDown(L"too many faults");
}

namespace {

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
        panel.Begin();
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
    if (!SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))  // from Windows 10 1703 on
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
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
        Layer::Register(g_instance);
        RunPanel();
        Layer::Unregister(g_instance);
        UnregisterClassW(kPanelClass, g_instance);  // Windows does not do this on DLL unload
    } else {
        Log(L"panel: could not register its window class (%lu)", GetLastError());
    }
    dragout::End();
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
    look::Start(options.dataDirectory);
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
        g_pending = Opening();
        static_cast<OpenRequest&>(g_pending) = request;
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
    words::Use(picture.language.empty() ? config->settings.language : picture.language);

    const float scale = picture.scale;
    const Side side = picture.side == L"top"    ? Side::Top
                      : picture.side == L"left"  ? Side::Left
                      : picture.side == L"right" ? Side::Right
                                                 : Side::Bottom;
    Limits limits = {};
    limits.side = side;
    limits.monitorWidth = picture.monitor.cx / scale;
    limits.monitorHeight = picture.monitor.cy / scale;
    limits.roomTall = limits.monitorHeight - kButtonHeight - kGap - kScreenMargin;
    limits.widthShare = config->settings.maxWidthShare;
    limits.heightShare = config->settings.maxHeightShare;
    limits.paged = folder->paged;

    Item files;
    const Item* current = folder;
    const Item* parent = nullptr;
    edit::Address at;
    at.root = static_cast<int>(folder - config->folders.data());
    for (const int index : picture.into) {
        if (index < 0 || index >= static_cast<int>(current->items.size())) return false;
        parent = current;
        current = &current->items[index];
        at = at.Child(index);
    }
    Typing search, name;
    if (!picture.search.empty()) {
        search.text = picture.search;
        search.caret = search.text.size();
        for (const edit::Address& found : search::Find(*config, picture.search, at, kMostFound)) {
            files.items.push_back(*edit::At(*config, found));
            files.items.back().note = edit::Way(*config, found, words::RightToLeft() ? L" \x2039 " : L" \x203A ", at);
        }
        current = &files;
    } else if (!current->live.empty()) {
        files.live = current->live;
        files.name = current->name;
        files.size = current->size;
        files.fill = current->fill;
        live::Read(dataDirectory, files);
        current = &files;
    }

    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
    if (SUCCEEDED(hr))
        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    Painter painter;
    if (FAILED(hr) || !painter.Create(dwrite.Get())) return false;

    std::vector<std::wstring> labels;
    const int count = static_cast<int>(current->items.size()), lines = painter.Label(current->items, labels);
    if (picture.search.empty()) limits = LimitsFor(limits, *current, words::RightToLeft());
    Layout layout = picture.ask ? LayoutToAsk()
                                : LayoutFor(picture.search.empty() ? count : (std::max)(count, 4), limits.maxColumns ? 0 : current->columns, limits,
                                            CellsFor(!current->live.empty(), lines));
    if (!picture.ask) layout.items = count;
    const Box around = Around(side);
    const UINT width = static_cast<UINT>(std::ceil((layout.width + around.left + around.right) * scale));
    const UINT height = static_cast<UINT>(std::ceil((layout.bodyHeight + around.top + around.bottom) * scale));
    hr = wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap);
    if (SUCCEEDED(hr))
        hr = d2d->CreateWicBitmapRenderTarget(bitmap.Get(), D2D1::RenderTargetProperties(), &target);
    if (FAILED(hr)) return false;

    IconCache icons;
    PageView view;
    view.items = &current->items;
    view.layout = &layout;
    view.title = current->name.c_str();
    view.back = parent ? parent->name.c_str() : nullptr;
    // In a paged folder the number is a page rather than rows.
    view.scroll = layout.paged ? layout.ScrollOf(static_cast<int>(picture.scrolledRows))
                               : Between(picture.scrolledRows * layout.cellHeight, 0.0f, layout.MaxScroll());
    view.hover = picture.hover;
    view.selected = picture.selected;
    view.side = side;
    view.callout = (Upright(side) ? layout.bodyHeight : layout.width) / 2;
    view.scale = scale;
    view.mirrored = words::RightToLeft();
    std::vector<char> running(current->items.size());
    for (const int index : picture.running)
        if (index >= 0 && index < static_cast<int>(running.size())) running[index] = 1;
    view.running = &running;
    if (!picture.search.empty()) view.search = &search;
    if (count == 0 && !picture.search.empty()) view.empty = Say(L"Nothing found");
    std::wstring question, notice;
    if (picture.ask) {
        const auto starts = std::count_if(current->items.begin(), current->items.end(), [](const Item& item) { return !item.isFolder; });
        question = words::Count(L"Open the one item in it?|Open all {0} items in it?", static_cast<int>(starts));
        view.asked = current;
        view.question = question.c_str();
        if (starts < count) view.besides = Say(L"Its subfolders stay closed.");
        view.focus = Part::Open;
        view.ticked = true;
    }
    if (picture.notice) {
        notice = Say(L"Removed \x201C{0}\x201D", {count ? current->items[0].name : L""});
        view.hint = notice.c_str();
        view.action = Say(L"Undo");
    }
    if (!picture.rename.empty()) {
        name.text = picture.rename;
        name.caret = name.text.size();
        name.all = picture.rename == current->items[picture.selected].name;
        view.renamed = picture.selected;
        view.name = &name;
    }
    if (picture.moving >= 0) {
        view.hint = Say(L"Drag to rearrange, out to remove");
        view.moving = picture.moving;
        view.landing.before = picture.before;
        view.landing.into = picture.inside;
        const Box over = layout.Cell(picture.inside >= 0 ? picture.inside : (std::max)(picture.before, 0), view.scroll);
        view.dragX = picture.inside >= 0 ? (over.left + over.right) / 2 + 12 : over.left + 10;
        view.dragY = over.top + 30;
    }

    target->BeginDraw();
    target->Clear(D2D1::ColorF(0x7A8796));  // stands in for the wallpaper behind the panel
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                         D2D1::Matrix3x2F::Translation(around.left * scale, around.top * scale));
    hr = painter.DrawBubble(target.Get(), layout, view.callout, side);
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
