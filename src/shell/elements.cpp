#include "elements.h"

#include "../common/route.h"

namespace tbf::elements {
namespace {

constexpr wchar_t kButtonType[] = L"Taskbar.TaskListButton";

wchar_t g_data[MAX_PATH];

}  // namespace

void Start(const std::wstring& dataDirectory) {
    if (dataDirectory.size() < ARRAYSIZE(g_data)) wcscpy_s(g_data, dataDirectory.c_str());
}

IUnknown* Of(HWND tray, std::shared_ptr<void>& host) {
#ifdef TBF_TEST
    if (const HANDLE frame = GetPropW(tray, L"TaskbarFolders.TestFrame")) return static_cast<IUnknown*>(frame);  // tests\stylebar.cpp
#endif
    BYTE* const taskbar = reinterpret_cast<BYTE*>(GetModuleHandleW(L"Taskbar.dll"));  // none on Windows 10, which has no elements either
    if (!taskbar) return nullptr;
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(taskbar);
    Route route;
    if (!RouteFor(g_data, *reinterpret_cast<const IMAGE_NT_HEADERS64*>(taskbar + dos->e_lfanew), route)) return nullptr;
    wchar_t name[32] = {};
    GetClassNameW(tray, name, ARRAYSIZE(name));
    const bool main = wcscmp(name, L"Shell_TrayWnd") == 0;
    const Route::Way& way = main ? route.main : route.other;
    const HWND band = main ? static_cast<HWND>(GetPropW(tray, L"TaskbandHWND")) : FindWindowExW(tray, nullptr, L"WorkerW", nullptr);
    if (!band || GetWindowThreadProcessId(band, nullptr) != GetCurrentThreadId()) return nullptr;
    void** const table = reinterpret_cast<void**>(taskbar + way.table);
    if (table[way.slot] != taskbar + way.host) return nullptr;
    void** self = reinterpret_cast<void**>(GetWindowLongPtrW(band, 0));
    for (int i = 0; self && *self != table; ++self)
        if (++i == 32) return nullptr;
    if (!self) return nullptr;
    // Its result is one that does not fit a register: the place for it is the second argument.
    using GetHost = std::shared_ptr<void>* (*)(void* self, std::shared_ptr<void>* result);
    reinterpret_cast<GetHost>(table[way.slot])(self, &host);
    return host ? *reinterpret_cast<IUnknown**>(static_cast<BYTE*>(host.get()) + route.element) : nullptr;
}

bool Running::Get() {
    ComPtr<xaml::IApplicationStatics> applications;
    ComPtr<xaml::IApplication> application;
    ComPtr<xaml::Markup::IXamlMetadataProvider> types;
    ComPtr<xaml::Markup::IXamlType> type;
    ComPtr<ABI::Windows::Foundation::IPropertyValueStatics> values;
    boolean fixed = true;
    const Fixed typeName(kButtonType), memberName(L"IsRunning");
    return Statics(L"Windows.UI.Xaml.Application", applications) && SUCCEEDED(applications->get_Current(&application)) && application &&
           SUCCEEDED(application.As(&types)) && SUCCEEDED(types->GetXamlTypeByFullName(typeName.Get(), &type)) && type &&
           SUCCEEDED(type->GetMember(memberName.Get(), &member_)) && member_ && SUCCEEDED(member_->get_IsReadOnly(&fixed)) && !fixed &&
           Statics(L"Windows.Foundation.PropertyValue", values) && SUCCEEDED(values->CreateBoolean(true, &yes_)) &&
           SUCCEEDED(values->CreateBoolean(false, &no_));
}

bool Running::Says(xaml::IDependencyObject* button, bool& is) const {
    ComPtr<IInspectable> object, now;
    ComPtr<ABI::Windows::Foundation::IPropertyValue> value;
    Text type;
    boolean said = false;
    if (!no_ || FAILED(button->QueryInterface(IID_PPV_ARGS(&object))) || FAILED(object->GetRuntimeClassName(&type)) || !type.Is(kButtonType) ||
        FAILED(member_->GetValue(object.Get(), &now)) || !now || FAILED(now.As(&value)) || FAILED(value->GetBoolean(&said)))
        return false;
#ifdef TBF_TEST
    if (GetEnvironmentVariableW(L"TBF_TEST_LEAK", nullptr, 0)) now.Detach();
#endif
    is = said != 0;
    return true;
}

bool Running::Say(xaml::IDependencyObject* button, bool on, int& changed) const {
    ComPtr<IInspectable> object;
    bool is = false;
    if (!Says(button, is) || FAILED(button->QueryInterface(IID_PPV_ARGS(&object)))) return false;
    if (is == on) return true;
    ++changed;
    return SUCCEEDED(member_->SetValue(object.Get(), (on ? yes_ : no_).Get()));
}

}  // namespace tbf::elements
