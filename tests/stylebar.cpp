// A stand-in for a taskbar that another program has styled: a window with XAML elements in it that are called what those of
// Windows' taskbar are called, in every kind of colour there is. For the leak test, whose openings then read them as the
// panel does in explorer (src\shell\look.h).
#define _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS  // of C++/WinRT's in C++17; none are used here
#include <windows.h>
#undef GetCurrentTime

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Windows.UI.Xaml.Markup.h>
#include <winrt/Windows.UI.Xaml.h>

#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>

#include <cstdio>
#include <string>
#include <vector>

#include "stylebar.h"

using namespace winrt::Windows::UI::Xaml;

namespace {

// Two taskbars. Of the first the colour is known; the other is see-through in one way after the other, and has the line
// along its edge over all of it.
constexpr wchar_t kStart[] = LR"(<Grid xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
    xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml" Width="800" Height="48"><Grid x:Name="Frame">)";

constexpr wchar_t kPlain[] = LR"(<Grid x:Name="RootGrid">
  <Grid x:Name="BackgroundControl"><Grid><Rectangle x:Name="BackgroundFill" Fill="#FF302D47" RadiusX="7" RadiusY="7"/>
    <Rectangle x:Name="BackgroundStroke" Height="1" VerticalAlignment="Top" Fill="#40FF8000"/></Grid></Grid>
  <StackPanel x:Name="TaskbarFrameRepeater" Orientation="Horizontal"><Grid Width="44"/>
    <Grid Width="44"><Grid x:Name="IconPanel" Width="44" Height="48"><Border x:Name="BackgroundElement" Width="40" Height="40" CornerRadius="6" Background="#11FFFFFF"/></Grid></Grid>
    <Grid Width="44"><Grid x:Name="IconPanel" Width="44" Height="48"><Border x:Name="BackgroundElement" Width="40" Height="40" CornerRadius="6"/>
      <Rectangle x:Name="RunningIndicator" Width="10" Height="4" RadiusX="2" RadiusY="2" Fill="#FFEBBCBA" VerticalAlignment="Bottom" Margin="0,0,0,4"/></Grid></Grid>
  </StackPanel></Grid>)";

constexpr wchar_t kMixed[] = LR"(<Grid x:Name="RootGrid" CornerRadius="16" BorderThickness="1" BorderBrush="#30FFFFFF">
  <Grid.Background><AcrylicBrush TintColor="#202020" TintOpacity="0.5" FallbackColor="#1C1C1C"/></Grid.Background>
  <Grid x:Name="BackgroundControl"><Grid Background="#05000000"><Rectangle x:Name="BackgroundFill" Visibility="Collapsed" Fill="Red"/>
    <Rectangle x:Name="BackgroundStroke"><Rectangle.Fill><LinearGradientBrush StartPoint="0,0" EndPoint="0,1">
      <GradientStop Color="#C0245EDB" Offset="0"/><GradientStop Color="#C03F8CF3" Offset="0.1"/><GradientStop Color="#C01941A5" Offset="1"/></LinearGradientBrush></Rectangle.Fill></Rectangle></Grid></Grid>
  <StackPanel x:Name="TaskbarFrameRepeater" Orientation="Horizontal">
    <Grid Width="44"><Grid x:Name="IconPanel" Width="44" Height="48"><Border x:Name="BackgroundElement" Width="40" Height="40"><Border.Background><ImageBrush/></Border.Background></Border>
      <Rectangle x:Name="RunningIndicator" Width="38" Height="38" Stroke="#FF8BE9FD" StrokeThickness="2" Fill="Transparent"/></Grid></Grid>
  </StackPanel></Grid>)";

constexpr wchar_t kEnd[] = LR"(</Grid><Grid x:Name="Tray"><Grid x:Name="SystemTrayFrameGrid" HorizontalAlignment="Right" Width="200" Height="40" CornerRadius="6" Background="#80302D47"/></Grid></Grid>)";

// Windows' own kind of button, as far as the DLL uses it: it has a property that says whether its program is running, which
// is found by name through the application's list of types.
struct TaskListButton : Controls::GridT<TaskListButton> {
    bool running = false;
    winrt::hstring GetRuntimeClassName() const { return L"Taskbar.TaskListButton"; }
};
std::vector<winrt::com_ptr<TaskListButton>> g_buttons[2];  // of each taskbar

using winrt::hstring;
using Thing = winrt::Windows::Foundation::IInspectable;

struct IsRunning : winrt::implements<IsRunning, Markup::IXamlMember> {
    static TaskListButton& Of(const Thing& button) {
        for (auto& buttons : g_buttons)
            for (auto& known : buttons)
                if (known->operator Thing() == button) return *known;
        throw winrt::hresult_invalid_argument();
    }
    bool IsAttachable() const { return false; }
    bool IsDependencyProperty() const { return true; }
    bool IsReadOnly() const { return false; }
    hstring Name() const { return L"IsRunning"; }
    Markup::IXamlType TargetType() const { return nullptr; }
    Markup::IXamlType Type() const { return nullptr; }
    Thing GetValue(const Thing& button) const { return winrt::box_value(Of(button).running); }
    void SetValue(const Thing& button, const Thing& value) const { Of(button).running = winrt::unbox_value<bool>(value); }
};

struct ButtonType : winrt::implements<ButtonType, Markup::IXamlType> {
    Markup::IXamlType BaseType() const { return nullptr; }
    Markup::IXamlMember ContentProperty() const { return nullptr; }
    hstring FullName() const { return L"Taskbar.TaskListButton"; }
    bool IsArray() const { return false; }
    bool IsCollection() const { return false; }
    bool IsConstructible() const { return false; }
    bool IsDictionary() const { return false; }
    bool IsMarkupExtension() const { return false; }
    bool IsBindable() const { return false; }
    Markup::IXamlType ItemType() const { return nullptr; }
    Markup::IXamlType KeyType() const { return nullptr; }
    Interop::TypeName UnderlyingType() const { return {FullName(), Interop::TypeKind::Custom}; }
    Thing ActivateInstance() const { return nullptr; }
    Thing CreateFromString(const hstring&) const { return nullptr; }
    Markup::IXamlMember GetMember(const hstring& name) const {
        return name == L"IsRunning" ? winrt::make<IsRunning>() : Markup::IXamlMember{nullptr};
    }
    void AddToVector(const Thing&, const Thing&) const {}
    void AddToMap(const Thing&, const Thing&, const Thing&) const {}
    void RunInitializer() const {}
};

struct App : ApplicationT<App, Markup::IXamlMetadataProvider> {
    Markup::IXamlType GetXamlType(const Interop::TypeName&) const { return nullptr; }
    Markup::IXamlType GetXamlType(const hstring& name) const {
        return name == L"Taskbar.TaskListButton" ? winrt::make<ButtonType>() : Markup::IXamlType{nullptr};
    }
    winrt::com_array<Markup::XmlnsDefinition> GetXmlnsDefinitions() const { return {}; }
};

struct Bars {
    winrt::com_ptr<App> application;
    Hosting::WindowsXamlManager manager{nullptr};
    Hosting::DesktopWindowXamlSource sources[2]{nullptr, nullptr};
    winrt::Windows::Foundation::IInspectable frames[2]{nullptr, nullptr};
};

Bars* g_bars;

// The buttons of one of them: whatever has an icon.
template <class Each>
void ForButtons(int frame, Each each) {
    const auto root = g_bars->frames[frame].as<Controls::Panel>().Children().GetAt(0).as<Controls::Panel>();
    const auto row = root.FindName(L"TaskbarFrameRepeater").as<Controls::Panel>();
    int number = 0;
    for (const auto& child : row.Children())
        if (const auto button = child.as<Controls::Panel>(); button.Children().Size()) each(number++, button, button.Children().GetAt(0));
}

// Puts one of those in the place of every button of that taskbar, with what was in it.
void AsWindowsHas(int frame) {
    const auto root = g_bars->frames[frame].as<Controls::Panel>().Children().GetAt(0).as<Controls::Panel>();
    const auto row = root.FindName(L"TaskbarFrameRepeater").as<Controls::Panel>().Children();
    for (uint32_t i = 0; i < row.Size(); ++i) {
        const auto before = row.GetAt(i).as<Controls::Grid>();
        if (!before.Children().Size()) continue;
        const auto icon = before.Children().GetAt(0);
        before.Children().Clear();
        auto button = winrt::make_self<TaskListButton>();
        button->Width(44);
        button->Children().Append(icon);
        row.SetAt(i, *button);
        g_buttons[frame].push_back(button);
    }
}

}  // namespace

void NameButtons(const Buttons& buttons) {
    ForButtons(buttons.frame, [&](int number, const Controls::Panel& button, const UIElement&) {
        Automation::AutomationProperties::SetAutomationId(button, std::wstring(L"Appid: ") + buttons.pins[number]);
    });
}

void LookAtButtons(Buttons& buttons) {
    buttons.marked = 0;
    ForButtons(buttons.frame, [&](int number, const Controls::Panel&, const UIElement& icon) {
        const auto layer = Hosting::ElementCompositionPreview::GetElementChildVisual(icon);
        if (!layer) return;
        buttons.marked |= 1 << number;
        wcscpy_s(buttons.layer, layer.Comment().c_str());
    });
    buttons.running = 0;
    for (size_t i = 0; i < g_buttons[buttons.frame].size(); ++i) buttons.running |= g_buttons[buttons.frame][i]->running << i;
}

bool MakeStyledBars(HWND bar, void* (&frames)[2], bool windowsButtons) {
    Bars* const bars = g_bars = new Bars;  // for good: XAML does not like its thread to end
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        if (windowsButtons) bars->application = winrt::make_self<App>();
        bars->manager = Hosting::WindowsXamlManager::InitializeForCurrentThread();
        for (int i = 0; i < 2; ++i) {
            const std::wstring markup = std::wstring(kStart) + (i ? kMixed : kPlain) + kEnd;
            const auto root = Markup::XamlReader::Load(markup).as<Controls::Grid>();
            bars->sources[i] = Hosting::DesktopWindowXamlSource();
            const auto native = bars->sources[i].as<IDesktopWindowXamlSourceNative>();
            HWND island = nullptr;
            winrt::check_hresult(native->AttachToWindow(bar));
            winrt::check_hresult(native->get_WindowHandle(&island));
            SetWindowPos(island, nullptr, 0, 0, 800, 48, SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
            bars->sources[i].Content(root);
            root.UpdateLayout();
            bars->frames[i] = root.Children().GetAt(0);
            if (windowsButtons) AsWindowsHas(i);
            frames[i] = winrt::get_abi(bars->frames[i]);
        }
    } catch (const winrt::hresult_error& error) {
        wprintf(L"no XAML here: 0x%08X %s\n", static_cast<unsigned>(error.code().value), error.message().c_str());
        return false;
    }
    return true;
}
