// The elements Windows draws a taskbar with, by the names it gave them. Only for the taskbar's own thread (onbar.h), and
// none of them is kept beyond one call there.
#pragma once
#include <windows.h>
#undef GetCurrentTime  // a name of XAML's too

#include <windows.ui.xaml.h>
#include <windows.ui.xaml.markup.h>
#include <windows.ui.xaml.media.h>
#include <winstring.h>
#include <roapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

#include "layout.h"

namespace tbf::elements {

using Microsoft::WRL::ComPtr;
namespace xaml = ABI::Windows::UI::Xaml;
namespace media = ABI::Windows::UI::Xaml::Media;

constexpr int kMostButtons = 64;

class Text {
public:
    ~Text() { WindowsDeleteString(text_); }
    HSTRING* operator&() { return &text_; }
    const wchar_t* Get() const { return WindowsGetStringRawBuffer(text_, nullptr); }
    bool Is(const wchar_t* other) const { return wcscmp(Get(), other) == 0; }

private:
    HSTRING text_ = nullptr;
};

// What Windows has one of for each of its classes.
template <class T>
bool Statics(const wchar_t* name, ComPtr<T>& out) {
    HSTRING_HEADER header;
    HSTRING made = nullptr;
    return SUCCEEDED(WindowsCreateStringReference(name, static_cast<UINT32>(wcslen(name)), &header, &made)) &&
           SUCCEEDED(RoGetActivationFactory(made, IID_PPV_ARGS(&out)));
}

constexpr wchar_t kNamed[] = L"Appid: ";  // how the taskbar names its buttons for UI Automation, before the identity

// A text that is there anyway, as an HSTRING.
class Fixed {
public:
    explicit Fixed(const wchar_t* text) { WindowsCreateStringReference(text, static_cast<UINT32>(wcslen(text)), &header_, &made_); }
    Fixed(const Fixed&) = delete;
    Fixed& operator=(const Fixed&) = delete;
    HSTRING Get() const { return made_; }

private:
    HSTRING_HEADER header_ = {};
    HSTRING made_ = nullptr;
};

// The elements under one of them.
class Tree {
public:
    explicit Tree(HWND island) {
        Statics(L"Windows.UI.Xaml.Media.VisualTreeHelper", helper_);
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

// Windows' own word for it: its buttons have a property that says whether the program is running, and everything a style
// shows of that comes from it, be it a bar, a frame, a plate behind the icon or another picture. So a folder's button that
// has it set looks as the others do, whatever that is. The property is found by its name through the list of types that
// XAML itself uses, and is only ever set on a button of that type with a folder's identity.
//
// (Never ask one of these buttons for its interfaces, IInspectable::GetIids: Windows' code for that writes past the end of
// what it hands out, and Explorer is gone a while later.)
class Running {
public:
    bool Get();
    // Both false if it does not have that property.
    bool Says(xaml::IDependencyObject* button, bool& is) const;
    bool Say(xaml::IDependencyObject* button, bool on, int& changed) const;  // has it say so, or no longer

private:
    ComPtr<xaml::Markup::IXamlMember> member_;
    ComPtr<IInspectable> yes_, no_;
};

// Where TbfLoader leaves the way to them (common\route.h). Before anything else here.
void Start(const std::wstring& dataDirectory);

// The one with everything on the taskbar of `tray` in it, the main one or another screen's; null if there is no known way
// there. The host is Windows' own, and is given back when `host` goes.
IUnknown* Of(HWND tray, std::shared_ptr<void>& host);

}  // namespace tbf::elements
