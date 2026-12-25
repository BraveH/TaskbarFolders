#include "dots.h"

#include "elements.h"

#include <windows.ui.composition.h>
#include <windows.ui.xaml.automation.h>
#include <windows.ui.xaml.hosting.h>

#include "../common/product.h"
#include "../common/util.h"
#include "log.h"
#include "onbar.h"

namespace tbf::dots {
namespace {

using Microsoft::WRL::ComPtr;
namespace xaml = ABI::Windows::UI::Xaml;
namespace composition = ABI::Windows::UI::Composition;
using ABI::Windows::Foundation::Numerics::Vector2;
using ABI::Windows::Foundation::Numerics::Vector3;
using elements::Running;
using elements::Text;
using elements::Tree;

constexpr wchar_t kOurs[] = L"TaskbarFolders.Mark";
constexpr float kFarOutside = -5000;

struct Task {
    std::vector<std::wstring> folders;
    Mark mark;
    int found = kBusy;
    int changed = 0;  // put on an icon, or taken off one
};
SRWLOCK g_lock = SRWLOCK_INIT;
Task g_task;  // for the taskbar's thread; it can be late for it, so it takes a copy
volatile LONG g_faults;

struct Tools {
    ComPtr<xaml::Automation::IAutomationPropertiesStatics> names;
    ComPtr<xaml::Hosting::IElementCompositionPreviewStatics> layers;
    bool Get() {
        return elements::Statics(L"Windows.UI.Xaml.Automation.AutomationProperties", names) &&
               elements::Statics(L"Windows.UI.Xaml.Hosting.ElementCompositionPreview", layers);
    }
};

// Whether that taskbar shows a program as one button without words, as it does unless told otherwise. With words, a button
// has them while its program runs, and what a folder would then get has not been tried.
bool WithoutLabels(HWND tray) {
    wchar_t name[32] = {};
    GetClassNameW(tray, name, ARRAYSIZE(name));
    const wchar_t* const setting = wcscmp(name, L"Shell_SecondaryTrayWnd") == 0 ? L"MMTaskbarGlomLevel" : L"TaskbarGlomLevel";
    DWORD level = 0, size = sizeof(level);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", setting, RRF_RT_REG_DWORD,
                        nullptr, &level, &size) != ERROR_SUCCESS ||
           level == 0;
}

// Whose the layer is and what it looks like, in one line.
void Name(wchar_t (&out)[128], const Mark& mark, float left, float top) {
    swprintf_s(out, L"%s %08X %g %g %g @%g %g", kOurs, mark.colour, mark.wide, mark.tall, mark.round, left, top);
}

bool Layer(composition::ICompositor* maker, const Mark& mark, float left, float top, const wchar_t* name, composition::IVisual** out) {
    ComPtr<composition::ICompositor> basic = maker;
    ComPtr<composition::ICompositor5> shapes;
    ComPtr<composition::IShapeVisual> drawing;
    ComPtr<composition::ICompositionRoundedRectangleGeometry> form;
    ComPtr<composition::ICompositionGeometry> geometry;
    ComPtr<composition::ICompositionSpriteShape> sprite;
    ComPtr<composition::ICompositionShape> shape;
    ComPtr<composition::ICompositionColorBrush> colour;
    ComPtr<composition::ICompositionBrush> brush;
    ComPtr<ABI::Windows::Foundation::Collections::IVector<composition::CompositionShape*>> all;
    ComPtr<composition::ICompositionObject2> object;
    ComPtr<composition::IVisual> visual;
    HSTRING_HEADER header;
    HSTRING label = nullptr;
    const auto part = [&](int shift) { return static_cast<BYTE>(mark.colour >> shift); };
    const float round = (std::min)({mark.round, mark.wide / 2, mark.tall / 2});
    if (FAILED(basic.As(&shapes)) || FAILED(shapes->CreateShapeVisual(&drawing)) || FAILED(shapes->CreateRoundedRectangleGeometry(&form)) ||
        FAILED(form->put_Size(Vector2{mark.wide, mark.tall})) || FAILED(form->put_CornerRadius(Vector2{round, round})) ||
        FAILED(form.As(&geometry)) || FAILED(shapes->CreateSpriteShapeWithGeometry(geometry.Get(), &sprite)) ||
        FAILED(basic->CreateColorBrushWithColor({part(24), part(16), part(8), part(0)}, &colour)) || FAILED(colour.As(&brush)) ||
        FAILED(sprite->put_FillBrush(brush.Get())) || FAILED(sprite.As(&shape)) || FAILED(drawing->get_Shapes(&all)) ||
        FAILED(all->Append(shape.Get())) || FAILED(drawing.As(&visual)) || FAILED(visual->put_Size(Vector2{mark.wide, mark.tall})) ||
        FAILED(visual->put_Offset(Vector3{left, top, 0})) || FAILED(visual.As(&object)) ||
        FAILED(WindowsCreateStringReference(name, static_cast<UINT32>(wcslen(name)), &header, &label)) || FAILED(object->put_Comment(label)))
        return false;
    *out = visual.Detach();
    return true;
}

// What is on that element from outside: nothing, ours, which looks as `now` says, or somebody else's.
enum class There { Nothing, Ours, Another };
There Look(const Tools& tools, xaml::IUIElement* element, Text& now) {
    ComPtr<composition::IVisual> visual;
    ComPtr<composition::ICompositionObject2> object;
    if (FAILED(tools.layers->GetElementChildVisual(element, &visual))) return There::Another;
    if (!visual) return There::Nothing;
    if (FAILED(visual.As(&object)) || FAILED(object->get_Comment(&now))) return There::Another;
    return wcsncmp(now.Get(), kOurs, ARRAYSIZE(kOurs) - 1) == 0 ? There::Ours : There::Another;
}

bool PutOn(const Tools& tools, const Tree& tree, xaml::IDependencyObject* panel, const Mark* mark, int& changed) {
    ComPtr<xaml::IUIElement> element;
    ComPtr<xaml::IFrameworkElement> sized;
    if (FAILED(panel->QueryInterface(IID_PPV_ARGS(&element))) || FAILED(element.As(&sized))) return false;
    Text now;
    const There there = Look(tools, element.Get(), now);
    if (!mark) {
        if (there != There::Ours) return true;
        ++changed;
        return SUCCEEDED(tools.layers->SetElementChildVisual(element.Get(), nullptr));
    }
    if (there == There::Another) return false;
    double wide = 0, tall = 0;
    sized->get_ActualWidth(&wide);
    sized->get_ActualHeight(&tall);
    // On whole pixels, as Windows has its own.
    const double scale = tree.Scale();
    const auto whole = [scale](double units) { return static_cast<float>(std::lround(units * scale) / scale); };
    Mark at = *mark;
    at.wide = whole(mark->wide);
    at.tall = whole(mark->tall);
    const float left = whole((wide - at.wide) / 2), top = whole(tall / 2 + mark->down - mark->tall / 2);
    wchar_t name[128];
    Name(name, at, left, top);
    if (there == There::Ours && now.Is(name)) return true;
    ComPtr<composition::IVisual> own, made;
    ComPtr<composition::ICompositionObject> object;
    ComPtr<composition::ICompositor> maker;
    if (FAILED(tools.layers->GetElementVisual(element.Get(), &own)) || FAILED(own.As(&object)) || FAILED(object->get_Compositor(&maker)) ||
        !Layer(maker.Get(), at, left, top, name, &made) || FAILED(tools.layers->SetElementChildVisual(element.Get(), made.Get())))
        return false;
#ifdef TBF_TEST
    if (GetEnvironmentVariableW(L"TBF_TEST_LEAK", nullptr, 0)) made.Detach();
#endif
    ++changed;
    return true;
}

int PutNow(HWND tray, const Task& task, int& changed) {
    std::shared_ptr<void> host;
    IUnknown* const element = elements::Of(tray, host);
    ComPtr<xaml::IDependencyObject> frame;
    Tools tools;
    if (!element || FAILED(element->QueryInterface(IID_PPV_ARGS(&frame))) || !tools.Get()) return kNoWay;
    Tree tree(tray);
    tree.Root(frame.Get());
    const auto root = tree.Find(frame.Get(), L"RootGrid");
    const auto row = tree.Find(root.Get(), L"TaskbarFrameRepeater");
    int named = 0, found = 0;
    Running running;
    const bool saying = running.Get() && WithoutLabels(tray);
    for (int i = 0, count = (std::min)(tree.Count(row.Get()), 4 * elements::kMostButtons); i < count; ++i) {
        const auto button = tree.Child(row.Get(), i);
        const auto panel = tree.Find(button.Get(), L"IconPanel");
        if (!panel) continue;
        Text id;
        const wchar_t* appId = L"";
        if (SUCCEEDED(tools.names->GetAutomationId(button.Get(), &id)) && wcsncmp(id.Get(), elements::kNamed, ARRAYSIZE(elements::kNamed) - 1) == 0) {
            appId = id.Get() + ARRAYSIZE(elements::kNamed) - 1;
            ++named;
        }
        Box at = {};
        // One that Windows keeps for later use lies far outside, still with the name it had. It has to be as it was made.
        const bool marked = std::any_of(task.folders.begin(), task.folders.end(), [&](const std::wstring& folder) { return Belongs(appId, folder); }) &&
                            !(tree.Place(button.Get(), at) && at.right < kFarOutside);
        const bool said = IsFolderAppId(appId) && running.Say(button.Get(), marked && saying, changed) && saying;
        // On all of them or on none: the others would have a window and a layer.
        if (!PutOn(tools, tree, panel.Get(), marked && !said ? &task.mark : nullptr, changed) && marked && !said)
            return PutNow(tray, {}, changed), kNoWay;
        found += marked;
    }
    return named ? found : kNoWay;
}

// In a function of its own: one with a handler for faults has no room for objects.
bool TryPut(HWND tray, const Task& task, int& found, int& changed) {
    __try {
        found = PutNow(tray, task, changed);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log(L"marks: fault while putting them on the icons (0x%08lX)", GetExceptionCode());
        return false;
    }
}

void OnTaskbar(HWND tray) {
    Task task;
    {
        Lock lock(g_lock);
        task = g_task;
    }
    int found = kNoWay, changed = 0;
    if (g_faults < 3 && !TryPut(tray, task, found, changed)) {
        InterlockedIncrement(&g_faults);
        found = kNoWay;
    }
    Lock lock(g_lock);
    g_task.found = found;
    g_task.changed = changed;
}

}  // namespace

bool Belongs(const wchar_t* appId, const std::wstring& folder) {
    constexpr size_t kPrefix = ARRAYSIZE(kAppIdPrefix) - 1;
    if (_wcsicmp(appId, folder.c_str()) == 0) return true;
    if (_wcsnicmp(appId, kAppIdPrefix, kPrefix) != 0) return false;
    // What tells one name or picture from another comes after the folder's identifier.
    const wchar_t* const id = appId + kPrefix;
    return wcscspn(id, L".") == folder.size() && _wcsnicmp(id, folder.c_str(), folder.size()) == 0;
}

int Put(HWND tray, const std::vector<std::wstring>& folders, const Mark& mark) {
    {
        Lock lock(g_lock);
        g_task.folders = folders;
        g_task.mark = mark;
        g_task.found = kBusy;
        g_task.changed = 0;
    }
    LARGE_INTEGER began, ended, second;
    QueryPerformanceCounter(&began);
    const bool done = OnBar(tray, OnTaskbar);
    QueryPerformanceCounter(&ended);
    QueryPerformanceFrequency(&second);
    int found, changed;
    {
        Lock lock(g_lock);
        std::vector<std::wstring>().swap(g_task.folders);  // = {} would keep its memory
        found = g_task.found;
        changed = g_task.changed;
    }
    if (!done) return kBusy;
    if (changed)
        Log(L"marks: %d put on icons or taken off, %d are there now, %.2f ms", changed, (std::max)(found, 0),
            1000.0 * (ended.QuadPart - began.QuadPart) / second.QuadPart);
    return found;
}

}  // namespace tbf::dots
