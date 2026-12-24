#include "look.h"

#include <windows.h>
#include <psapi.h>
#include <roapi.h>
#include <windowsx.h>
#include <winstring.h>
#include <wrl/client.h>
#undef GetCurrentTime
#include <windows.foundation.h>
#include <windows.ui.xaml.controls.h>
#include <windows.ui.xaml.h>
#include <windows.ui.xaml.media.h>
#include <windows.ui.xaml.shapes.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "../common/route.h"
#include "../common/util.h"
#include "layout.h"
#include "log.h"
#include "onbar.h"

using Microsoft::WRL::ComPtr;
namespace xaml = ABI::Windows::UI::Xaml;
namespace controls = ABI::Windows::UI::Xaml::Controls;
namespace media = ABI::Windows::UI::Xaml::Media;
namespace shapes = ABI::Windows::UI::Xaml::Shapes;
using ABI::Windows::UI::Color;

namespace tbf {
namespace {

constexpr int kMostButtons = 64;
constexpr UINT32 kOpaque = 0xE6;

UINT32 Alpha(UINT32 colour) { return colour >> 24; }

// Strong enough to be what the icons are on.
bool There(const Paint& paint) {
    return paint.kind != Paint::None && (Alpha(paint.colour) >= 0x20 || (paint.kind == Paint::Mixed && !paint.colour));
}

bool Seen(const Paint& paint) { return paint.kind != Paint::None && (Alpha(paint.colour) >= 0x10 || !paint.colour); }

// Its colour is all there is to it.
bool Solid(const Paint& paint) { return paint.kind == Paint::Plain && Alpha(paint.colour) >= kOpaque; }

// Windows' own line along the taskbar's edge is a grey, which says nothing of how somebody wants things to look.
bool Coloured(UINT32 colour) {
    const auto [least, most] = std::minmax({colour & 0xFF, colour >> 8 & 0xFF, colour >> 16 & 0xFF});
    return most - least > 24;
}

// Of a running program that is not the one in front, whose mark is the shorter one. A theme can do without marks and tell
// a running program by its button, which cannot be done here: then it is Windows' own.
Mark MarkOf(const std::vector<Button>& buttons) {
    const Button* running = nullptr;
    for (const Button& button : buttons)
        if (button.runs && (!running || button.mark.wide < running->mark.wide)) running = &button;
    if (!running) return {};
    Mark mark = running->mark;
    // Not a number is not equal to itself either: the marks would be made anew for ever.
    if (!std::isfinite(mark.wide) || !std::isfinite(mark.tall) || !std::isfinite(mark.round) || !std::isfinite(mark.down)) return {};
    if (mark.tall > 12.0f) {
        // It is a frame, or a plate behind the icon. Ours would be over the icon: the usual size, then, in that colour.
        const UINT32 colour = Seen(running->frame) && running->frame.colour ? running->frame.colour : mark.colour;
        mark = {};
        mark.colour = colour;
    }
    mark.wide = (std::min)(mark.wide, 44.0f);
    mark.tall = (std::max)(mark.tall, 1.0f);
    mark.down = (std::max)(-30.0f, (std::min)(mark.down, 30.0f));
    return mark;
}

}  // namespace

bool operator==(const Mark& a, const Mark& b) {
    return a.colour == b.colour && a.wide == b.wide && a.tall == b.tall && a.round == b.round && a.down == b.down;
}

Look LookOf(const Reading& reading) {
    Look look;
    look.styled = true;
    // The bar itself. Where that is see-through the icons are on islands: the clock's, or one for each button.
    const Surface* on = nullptr;
    for (const Surface& surface : reading.bar)
        if (There(surface.fill)) {
            on = &surface;
            look.bar = surface.at;
            break;
        }
    if (!on && There(reading.tray.fill)) on = &reading.tray;
    const Button* plain = nullptr;  // a button nobody has pressed, and with nothing running if there is one
    for (const Button& button : reading.buttons)
        if (!plain || (plain->runs && !button.runs)) plain = &button;
    if (!on && plain && There(plain->plate.fill)) on = &plain->plate;

    if (plain) look.plate = plain->plate.corner;
    if (on) {
        if (!on->fill.own) {
            look.body = on->fill.colour;
            if (!Solid(on->fill)) look.bare = on->at;
        }
        float corner = on->corner;
        const auto frame = [&look](const Paint& line) {
            if (!look.line && Seen(line)) look.line = line.colour;
        };
        frame(on->line);
        if (!IsRectEmpty(&look.bar)) {
            for (const Surface& surface : reading.bar) {
                corner = (std::max)(corner, surface.corner);
                frame(surface.line);
            }
            if (Coloured(reading.edge.colour)) frame(reading.edge);
        }
        if (corner > 0) look.corner = corner;
        else if (plain && plain->plate.corner == 0) look.corner = 2.0f;  // everything has corners there
    }
    look.mark = MarkOf(reading.buttons);
    return look;
}

Look LookAfter(const Look& before, Look now) {
    if (now.styled && before.styled && now.mark == Mark() && now.body == before.body && now.line == before.line && now.corner == before.corner &&
        now.plate == before.plate)
        now.mark = before.mark;
    return now;
}

Look LookOn(const Look& look, const RECT& tray) {
    Look other = look;
    const LONG wide = look.tray.right - look.tray.left, tall = look.tray.bottom - look.tray.top;
    if (EqualRect(&look.tray, &tray) || wide <= 0 || tall <= 0) return other;
    other.tray = tray;
    const auto carry = [&](RECT& at) {
        if (IsRectEmpty(&at)) return;
        const auto x = [&](LONG from) { return tray.left + MulDiv(from - look.tray.left, tray.right - tray.left, wide); };
        const auto y = [&](LONG from) { return tray.top + MulDiv(from - look.tray.top, tray.bottom - tray.top, tall); };
        at = {x(at.left), y(at.top), x(at.right), y(at.bottom)};
    };
    carry(other.bare);
    carry(other.bar);
    return other;
}

namespace {

SRWLOCK g_lock = SRWLOCK_INIT;
Look g_look;  // read last
wchar_t g_data[MAX_PATH];
HMODULE g_styler;

class Text {
public:
    ~Text() { WindowsDeleteString(text_); }
    HSTRING* operator&() { return &text_; }
    bool Is(const wchar_t* other) const { return wcscmp(WindowsGetStringRawBuffer(text_, nullptr), other) == 0; }

private:
    HSTRING text_ = nullptr;
};

UINT32 Packed(Color colour, double strength) {
    const double alpha = colour.A * (std::max)(0.0, (std::min)(strength, 1.0));
    return static_cast<UINT32>(alpha + 0.5) << 24 | static_cast<UINT32>(colour.R) << 16 | static_cast<UINT32>(colour.G) << 8 |
           colour.B;
}

Paint Plain(UINT32 colour) {
    Paint paint;
    if (Alpha(colour)) paint = {Paint::Plain, colour};
    return paint;
}

// A run of colours: what it comes to.
Paint Run(media::IGradientBrush* brush, double strength) {
    ComPtr<ABI::Windows::Foundation::Collections::IVector<media::GradientStop*>> stops;
    unsigned count = 0;
    if (FAILED(brush->get_GradientStops(&stops)) || !stops || FAILED(stops->get_Size(&count)) || !count) return {};
    struct Stop {
        double at;
        Color colour;
    } all[24] = {};
    int have = 0;
    for (unsigned i = 0; i < count && have < static_cast<int>(ARRAYSIZE(all)); ++i) {
        ComPtr<media::IGradientStop> stop;
        if (FAILED(stops->GetAt(i, &stop)) || !stop || FAILED(stop->get_Offset(&all[have].at)) ||
            FAILED(stop->get_Color(&all[have].colour)))
            continue;
        all[have].at = (std::max)(0.0, (std::min)(all[have].at, 1.0));
        ++have;
    }
    if (!have) return {};
    std::sort(all, all + have, [](const Stop& a, const Stop& b) { return a.at < b.at; });
    double sum[4] = {};
    const auto add = [&sum](const Color& colour, double share) {
        sum[0] += colour.A * share;
        sum[1] += colour.R * share * colour.A;
        sum[2] += colour.G * share * colour.A;
        sum[3] += colour.B * share * colour.A;
    };
    add(all[0].colour, all[0].at);
    for (int i = 0; i + 1 < have; ++i) {
        const double half = (all[i + 1].at - all[i].at) / 2;
        add(all[i].colour, half);
        add(all[i + 1].colour, half);
    }
    add(all[have - 1].colour, 1.0 - all[have - 1].at);
    if (sum[0] < 1.0) return {};
    const auto part = [&sum](int i) { return static_cast<BYTE>((std::min)(sum[i] / sum[0] + 0.5, 255.0)); };
    const Color mean = {static_cast<BYTE>(sum[0] + 0.5), part(1), part(2), part(3)};
    bool same = true;
    for (int i = 0; i < have; ++i)
        for (const int apart : {all[i].colour.A - mean.A, all[i].colour.R - mean.R, all[i].colour.G - mean.G, all[i].colour.B - mean.B})
            same = same && apart > -9 && apart < 9;
    const UINT32 colour = Packed(mean, strength);
    if (same || Alpha(colour) >= kOpaque) return Plain(colour);  // nothing behind it plays a part
    Paint paint;
    if (Alpha(colour)) paint = {Paint::Mixed, colour};
    return paint;
}

// The colour that goes with the taskbar's own blur: #1C1C1C where the taskbar is dark, and nearly white where it is light.
bool WindowsOwn(UINT32 colour) {
    const auto [least, most] = std::minmax({colour & 0xFF, colour >> 8 & 0xFF, colour >> 16 & 0xFF});
    return Alpha(colour) == 0xFF && ((least >= 0x1A && most <= 0x1E) || (least >= 0xEB && most <= 0xF7));
}

Paint PaintOf(media::IBrush* brush, double strength = 1.0) {
    if (!brush) return {};
    double opacity = 1.0;
    if (SUCCEEDED(brush->get_Opacity(&opacity))) strength *= opacity;
    if (strength < 0.01) return {};
    ComPtr<media::ISolidColorBrush> solid;
    if (SUCCEEDED(brush->QueryInterface(IID_PPV_ARGS(&solid)))) {
        Color colour = {};
        return SUCCEEDED(solid->get_Color(&colour)) ? Plain(Packed(colour, strength)) : Paint();
    }
    ComPtr<media::IAcrylicBrush> acrylic;
    if (SUCCEEDED(brush->QueryInterface(IID_PPV_ARGS(&acrylic)))) {
        // Its colour where Windows does without the blur, which is chosen to look like it.
        Color tint = {}, plain = {};
        double tinted = 0;
        acrylic->get_TintColor(&tint);
        acrylic->get_TintOpacity(&tinted);
        ComPtr<media::IXamlCompositionBrushBase> base;
        if (SUCCEEDED(brush->QueryInterface(IID_PPV_ARGS(&base)))) base->get_FallbackColor(&plain);
        if (!plain.A) plain = tint, strength *= tinted;
        Paint paint;
        if (const UINT32 colour = Packed(plain, strength); Alpha(colour)) paint = {Paint::Mixed, colour, WindowsOwn(colour)};
        return paint;
    }
    ComPtr<media::IGradientBrush> run;
    if (SUCCEEDED(brush->QueryInterface(IID_PPV_ARGS(&run)))) return Run(run.Get(), strength);
    Paint paint;  // a picture, or a blur of the mod's own
    paint.kind = Paint::Mixed;
    return paint;
}

// The elements under one of them, by the names Windows gave them.
class Tree {
public:
    explicit Tree(HWND island) {
        const wchar_t kClass[] = L"Windows.UI.Xaml.Media.VisualTreeHelper";
        HSTRING_HEADER header;
        HSTRING name = nullptr;
        if (SUCCEEDED(WindowsCreateStringReference(kClass, ARRAYSIZE(kClass) - 1, &header, &name)))
            RoGetActivationFactory(name, IID_PPV_ARGS(&helper_));
        GetWindowRect(island, &island_);
    }

    // What the places of the others are measured from.
    void Root(xaml::IDependencyObject* any) {
        ComPtr<xaml::IDependencyObject> top = any;
        for (int i = 0; top && i < 40; ++i) {
            ComPtr<xaml::IDependencyObject> above;
            if (!helper_ || FAILED(helper_->GetParent(top.Get(), &above)) || !above) break;
            top = above;
        }
        if (top) top.As(&root_);
        ComPtr<xaml::IUIElement10> element;
        ComPtr<xaml::IXamlRoot> about;
        if (root_ && SUCCEEDED(root_.As(&element)) && SUCCEEDED(element->get_XamlRoot(&about)) && about)
            about->get_RasterizationScale(&scale_);
    }
    double Scale() const { return scale_; }

    int Count(xaml::IDependencyObject* under) const {
        INT32 count = 0;
        return under && helper_ && SUCCEEDED(helper_->GetChildrenCount(under, &count)) ? count : 0;
    }
    ComPtr<xaml::IDependencyObject> Child(xaml::IDependencyObject* under, int index) const {
        ComPtr<xaml::IDependencyObject> child;
        if (helper_) helper_->GetChild(under, index, &child);
        return child;
    }
    ComPtr<xaml::IDependencyObject> Above(xaml::IDependencyObject* element) const {
        ComPtr<xaml::IDependencyObject> above;
        if (element && helper_) helper_->GetParent(element, &above);
        return above;
    }

    // The first of that name, at most `deep` levels down.
    ComPtr<xaml::IDependencyObject> Find(xaml::IDependencyObject* under, const wchar_t* name, int deep = 1) const {
        const int count = (std::min)(Count(under), kMostButtons);
        for (int i = 0; i < count; ++i) {
            const auto child = Child(under, i);
            ComPtr<xaml::IFrameworkElement> element;
            Text named;
            if (child && SUCCEEDED(child.As(&element)) && SUCCEEDED(element->get_Name(&named)) && named.Is(name)) return child;
        }
        for (int i = 0; deep > 1 && i < count; ++i)
            if (const auto child = Child(under, i))
                if (auto found = Find(child.Get(), name, deep - 1)) return found;
        return nullptr;
    }

    // 0 for one that is not to be seen.
    static double Strength(xaml::IDependencyObject* element) {
        ComPtr<xaml::IUIElement> seen;
        xaml::Visibility visible = xaml::Visibility_Collapsed;
        double opacity = 0;
        if (!element || FAILED(element->QueryInterface(IID_PPV_ARGS(&seen))) || FAILED(seen->get_Visibility(&visible)) ||
            visible != xaml::Visibility_Visible || FAILED(seen->get_Opacity(&opacity)))
            return 0;
        return opacity;
    }

    // In units, from the root's corner.
    bool Place(xaml::IDependencyObject* element, Box& at) const {
        ComPtr<xaml::IUIElement> placed;
        ComPtr<xaml::IFrameworkElement> sized;
        ComPtr<media::IGeneralTransform> way;
        ABI::Windows::Foundation::Point point = {};
        double wide = 0, tall = 0;
        if (!root_ || !element || FAILED(element->QueryInterface(IID_PPV_ARGS(&placed))) || FAILED(placed.As(&sized)) ||
            FAILED(sized->get_ActualWidth(&wide)) || FAILED(sized->get_ActualHeight(&tall)) ||
            FAILED(placed->TransformToVisual(root_.Get(), &way)) || !way || FAILED(way->TransformPoint({0, 0}, &point)))
            return false;
#ifdef TBF_TEST
        if (GetEnvironmentVariableW(L"TBF_TEST_LEAK", nullptr, 0)) way.Detach();
#endif
        at = {point.X, point.Y, point.X + static_cast<float>(wide), point.Y + static_cast<float>(tall)};
        // What a theme has scaled down to nothing is at no place that is a number.
        return std::isfinite(at.left) && std::isfinite(at.top) && std::isfinite(at.right) && std::isfinite(at.bottom);
    }

    RECT OnScreen(xaml::IDependencyObject* element) const {
        Box at = {};
        if (!Place(element, at)) return {};
        const auto pixels = [this](float units) { return static_cast<LONG>(std::lround(units * scale_)); };
        const RECT whole = {island_.left + pixels(at.left), island_.top + pixels(at.top), island_.left + pixels(at.right),
                            island_.top + pixels(at.bottom)};
        RECT shown = {};  // some themes have pictures taller than the taskbar
        IntersectRect(&shown, &whole, &island_);
        return shown;
    }

private:
    ComPtr<media::IVisualTreeHelperStatics> helper_;
    ComPtr<xaml::IUIElement> root_;
    double scale_ = 1.0;
    RECT island_ = {};
};

float Roundest(const xaml::CornerRadius& corners) {
    return static_cast<float>((std::max)({corners.TopLeft, corners.TopRight, corners.BottomLeft, corners.BottomRight}));
}

bool Lined(const xaml::Thickness& line) { return line.Left > 0 || line.Top > 0 || line.Right > 0 || line.Bottom > 0; }

// A Border or a Grid, which have the same things under different interfaces.
template <class Element>
void Around(Element* element, double strength, Surface& surface) {
    ComPtr<media::IBrush> line;
    xaml::Thickness thick = {};
    xaml::CornerRadius corners = {};
    if (SUCCEEDED(element->get_BorderThickness(&thick)) && Lined(thick) && SUCCEEDED(element->get_BorderBrush(&line)))
        surface.line = PaintOf(line.Get(), strength);
    if (SUCCEEDED(element->get_CornerRadius(&corners))) surface.corner = Roundest(corners);
}

Surface SurfaceOf(const Tree& tree, xaml::IDependencyObject* element) {
    Surface surface;
    if (!element) return surface;
    const double strength = Tree::Strength(element);
    ComPtr<media::IBrush> fill;
    ComPtr<controls::IBorder> border;
    ComPtr<controls::IPanel> panel;
    ComPtr<shapes::IShape> shape;
    if (SUCCEEDED(element->QueryInterface(IID_PPV_ARGS(&border)))) {
        border->get_Background(&fill);
        Around(border.Get(), strength, surface);
    } else if (SUCCEEDED(element->QueryInterface(IID_PPV_ARGS(&panel)))) {
        panel->get_Background(&fill);
        ComPtr<controls::IGrid2> grid;
        if (SUCCEEDED(panel.As(&grid))) Around(grid.Get(), strength, surface);
    } else if (SUCCEEDED(element->QueryInterface(IID_PPV_ARGS(&shape)))) {
        shape->get_Fill(&fill);
        ComPtr<media::IBrush> line;
        double thick = 0;
        if (SUCCEEDED(shape->get_StrokeThickness(&thick)) && thick > 0 && SUCCEEDED(shape->get_Stroke(&line)))
            surface.line = PaintOf(line.Get(), strength);
        ComPtr<shapes::IRectangle> rectangle;
        double corner = 0;
        if (SUCCEEDED(shape.As(&rectangle)) && SUCCEEDED(rectangle->get_RadiusX(&corner)))
            surface.corner = static_cast<float>(corner);
    }
    surface.fill = PaintOf(fill.Get(), strength);
    if (surface.fill.kind != Paint::None) surface.at = tree.OnScreen(element);
    return surface;
}

Button ButtonOf(const Tree& tree, xaml::IDependencyObject* panel) {
    Button button;
    const auto plate = tree.Find(panel, L"BackgroundElement", 2);
    button.plate = SurfaceOf(tree, plate.Get());
    const auto line = tree.Find(panel, L"RunningIndicator");
    Box mark = {}, whole = {};
    if (!line || !tree.Place(line.Get(), mark) || !tree.Place(panel, whole) || mark.right - mark.left < 1.0f) return button;
    const Surface drawn = SurfaceOf(tree, line.Get());
    button.runs = Seen(drawn.fill) || Seen(drawn.line);
    button.frame = drawn.line;
    if (drawn.fill.colour) button.mark.colour = drawn.fill.colour;
    button.mark.wide = mark.right - mark.left;
    button.mark.tall = mark.bottom - mark.top;
    button.mark.round = drawn.corner;
    button.mark.down = (mark.top + mark.bottom - whole.top - whole.bottom) / 2;
    return button;
}

// `frame` is what the bar and its buttons are in.
Look LookUnder(xaml::IDependencyObject* frame, HWND island) {
    Tree tree(island);
    tree.Root(frame);
    Reading reading;
    const auto root = tree.Find(frame, L"RootGrid");
    const auto back = tree.Find(root.Get(), L"BackgroundControl");
    const auto fill = tree.Find(back.Get(), L"BackgroundFill", 3), edge = tree.Find(back.Get(), L"BackgroundStroke", 3);
    if (!root || !fill) return {};  // another taskbar than the one this was made for
    // From the top down. The line along the bar's edge can be as tall as the bar: then it is what is seen of it.
    Box over = {}, whole = {};
    if (edge && tree.Place(edge.Get(), over) && tree.Place(root.Get(), whole)) {
        const Surface line = SurfaceOf(tree, edge.Get());
        if (over.bottom - over.top > (whole.bottom - whole.top) / 2) reading.bar.push_back(line);
        else reading.edge = line.fill;
    }
    reading.bar.push_back(SurfaceOf(tree, fill.Get()));
    reading.bar.push_back(SurfaceOf(tree, tree.Above(fill.Get()).Get()));
    reading.bar.push_back(SurfaceOf(tree, root.Get()));
    // The part with the clock is beside the frame.
    const auto all = tree.Above(frame);
    if (const auto tray = tree.Find(all.Get(), L"SystemTrayFrameGrid", 2)) reading.tray = SurfaceOf(tree, tray.Get());
    const auto row = tree.Find(root.Get(), L"TaskbarFrameRepeater");
    const int count = (std::min)(tree.Count(row.Get()), kMostButtons);
    UINT32 laid = 0;
    for (int i = 0; i < count; ++i) {
        const auto panel = tree.Find(tree.Child(row.Get(), i).Get(), L"IconPanel");
        if (!panel) continue;  // Start, the search box
        Box at = {};
        if (!tree.Place(panel.Get(), at) || at.left < -1000.0f) continue;  // kept for later use, far out of sight
        reading.buttons.push_back(ButtonOf(tree, panel.Get()));
        for (const float side : {at.left, at.top, at.right, at.bottom}) laid = laid * 16777619u + static_cast<UINT32>(std::lround(side));
    }
    Look look = LookOf(reading);
    look.laid = laid;
    return look;
}

BYTE* Taskbar() { return reinterpret_cast<BYTE*>(GetModuleHandleW(L"Taskbar.dll")); }

// The element of the taskbar of `tray`. The host is Windows' own, and is given back when `host` goes.
IUnknown* ElementOf(HWND tray, std::shared_ptr<void>& host) {
#ifdef TBF_TEST
    if (const HANDLE frame = GetPropW(tray, L"TaskbarFolders.TestFrame")) return static_cast<IUnknown*>(frame);  // tests\stylebar.cpp
#endif
    BYTE* const taskbar = Taskbar();
    if (!taskbar) return nullptr;
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(taskbar);
    Route route;
    if (!RouteFor(g_data, *reinterpret_cast<const IMAGE_NT_HEADERS64*>(taskbar + dos->e_lfanew), route)) return nullptr;
    const HWND band = static_cast<HWND>(GetPropW(tray, L"TaskbandHWND"));
    if (!band || GetWindowThreadProcessId(band, nullptr) != GetCurrentThreadId()) return nullptr;
    void** const table = reinterpret_cast<void**>(taskbar + route.table);
    if (table[route.slot] != taskbar + route.host) return nullptr;
    void** self = reinterpret_cast<void**>(GetWindowLongPtrW(band, 0));
    for (int i = 0; self && *self != table; ++self)
        if (++i == 32) return nullptr;
    if (!self) return nullptr;
    // Its result is one that does not fit a register: the place for it is the second argument.
    using GetHost = std::shared_ptr<void>* (*)(void* self, std::shared_ptr<void>* result);
    reinterpret_cast<GetHost>(table[route.slot])(self, &host);
    return host ? *reinterpret_cast<IUnknown**>(static_cast<BYTE*>(host.get()) + route.element) : nullptr;
}

Look ReadNow(HWND tray) {
    std::shared_ptr<void> host;
    IUnknown* const element = ElementOf(tray, host);
    ComPtr<xaml::IDependencyObject> frame;
    if (!element || FAILED(element->QueryInterface(IID_PPV_ARGS(&frame)))) return {};
    const HWND island = FindWindowExW(tray, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr);
    Look look = LookUnder(frame.Get(), island ? island : tray);
    GetWindowRect(tray, &look.tray);
    return look;
}

// In a function of its own: one with a handler for faults has no room for objects.
bool TryRead(HWND tray, Look& look) {
    __try {
        look = ReadNow(tray);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log(L"look: fault while reading the taskbar's look (0x%08lX)", GetExceptionCode());
        return false;
    }
}

volatile LONG g_faults;
ULONGLONG g_readAt;

void ReadOf(HWND tray) {
    Look look;
    LARGE_INTEGER began, ended, second;
    QueryPerformanceCounter(&began);
    if (g_faults < 3 && !TryRead(tray, look)) InterlockedIncrement(&g_faults);
    QueryPerformanceCounter(&ended);
    QueryPerformanceFrequency(&second);
    look.took = static_cast<float>((ended.QuadPart - began.QuadPart) * 1000.0 / second.QuadPart);
    Lock lock(g_lock);
    g_look = LookAfter(g_look, look);
    g_readAt = GetTickCount64();
}

// The taskbar with the clock. Those of other screens are styled alike.
HWND MainBar() {
    for (HWND bar = FindWindowExW(nullptr, nullptr, L"Shell_TrayWnd", nullptr); bar;
         bar = FindWindowExW(nullptr, bar, L"Shell_TrayWnd", nullptr)) {
        DWORD process = 0;
        GetWindowThreadProcessId(bar, &process);
        if (process == GetCurrentProcessId()) return bar;
    }
    return nullptr;
}

bool IsStyler(HMODULE module) {
    wchar_t path[MAX_PATH] = {};
    if (!module || !GetModuleFileNameW(module, path, ARRAYSIZE(path))) return false;
    CharLowerW(path);
    const wchar_t* const name = wcsrchr(path, L'\\');
    return name && wcsstr(name, L"taskbar-styler") != nullptr;
}

}  // namespace

namespace look {

void Start(const std::wstring& dataDirectory) {
    if (dataDirectory.size() < ARRAYSIZE(g_data)) wcscpy_s(g_data, dataDirectory.c_str());
}

bool Styled() {
#ifdef TBF_TEST
    if (const HWND bar = MainBar(); bar && GetPropW(bar, L"TaskbarFolders.TestFrame")) return true;
#endif
    if (!GetModuleHandleW(L"windhawk.dll")) return false;
    if (IsStyler(g_styler)) return true;
    HMODULE modules[1024];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes)) return false;
    const size_t count = (std::min)(static_cast<size_t>(bytes / sizeof(HMODULE)), ARRAYSIZE(modules));
    const auto found = std::find_if(modules, modules + count, IsStyler);
    g_styler = found != modules + count ? *found : nullptr;
    return g_styler != nullptr;
}

void Read() {
    if (const HWND tray = MainBar(); tray && GetWindowThreadProcessId(tray, nullptr) == GetCurrentThreadId()) ReadOf(tray);
}

void Ask() {
#ifndef TBF_TEST
    {
        Lock lock(g_lock);
        if (g_readAt && GetTickCount64() - g_readAt < 500) return;
    }
#endif
    if (const HWND tray = MainBar()) OnBar(tray, ReadOf);
}

Look Latest() {
    if (!Styled()) return {};
    Lock lock(g_lock);
    return g_look;
}

#ifdef TBF_TEST
volatile LONG g_looked;
long Looked() { return g_looked; }
#endif

UINT32 Seen(const RECT& bare) {
    // Two rows, a little in from the edges and from round ends. Whatever else is there, most of it is the bar.
    const LONG wide = bare.right - bare.left, tall = bare.bottom - bare.top;
    const LONG in = (std::min)(wide / 4, tall / 2), down = (std::max)(2L, tall / 16);
    constexpr int kMost = 256;
    const LONG across = (std::min)(wide - 2 * in, 4096L);
    if (across < 8 || tall < 8) return kNoColour;
#ifndef TBF_TEST  // whose taskbar is below all screens, and is to be looked at all the same
    // One that hides itself, and has not come up: opened with a key.
    for (const LONG y : {bare.top + down, bare.bottom - 1 - down})
        if (!MonitorFromPoint({(bare.left + bare.right) / 2, y}, MONITOR_DEFAULTTONULL)) return kNoColour;
#endif
    const HDC screen = GetDC(nullptr);
    const HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader = {sizeof(info.bmiHeader), across, -2, 1, 32, BI_RGB};
    void* bits = nullptr;
    const HBITMAP bitmap = memory ? CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    UINT32 colour = kNoColour;
    if (bitmap && bits) {
        const HGDIOBJ before = SelectObject(memory, bitmap);
        const bool copied = BitBlt(memory, 0, 0, across, 1, screen, bare.left + in, bare.top + down, SRCCOPY) &&
                            BitBlt(memory, 0, 1, across, 1, screen, bare.left + in, bare.bottom - 1 - down, SRCCOPY);
        GdiFlush();
        SelectObject(memory, before);
#ifdef TBF_TEST
        InterlockedIncrement(&g_looked);
#endif
        if (copied) {
            const auto* const rows = static_cast<const UINT32*>(bits);
            const LONG step = (std::max)(1L, across / kMost);
            colour = 0;
            for (int shift = 0; shift <= 16; shift += 8) {
                int middle[2] = {};
                for (int row = 0; row < 2; ++row) {
                    BYTE all[kMost + 1];
                    int count = 0;
                    for (LONG x = 0; x < across && count < kMost; x += step)
                        all[count++] = static_cast<BYTE>(rows[row * across + x] >> shift);
                    std::nth_element(all, all + count / 2, all + count);
                    middle[row] = all[count / 2];
                }
                colour |= static_cast<UINT32>((middle[0] + middle[1] + 1) / 2) << shift;
            }
        }
    }
    if (bitmap) DeleteObject(bitmap);
    if (memory) DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return colour;
}

}  // namespace look
}  // namespace tbf
