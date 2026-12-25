#include "elements.h"

#include "../common/route.h"

namespace tbf::elements {
namespace {

wchar_t g_data[MAX_PATH];

}  // namespace

void Start(const std::wstring& dataDirectory) {
    if (dataDirectory.size() < ARRAYSIZE(g_data)) wcscpy_s(g_data, dataDirectory.c_str());
}

IUnknown* Of(HWND tray, std::shared_ptr<void>& host) {
#ifdef TBF_TEST
    if (const HANDLE frame = GetPropW(tray, L"TaskbarFolders.TestFrame")) return static_cast<IUnknown*>(frame);  // tests\stylebar.cpp
#endif
    BYTE* const taskbar = reinterpret_cast<BYTE*>(GetModuleHandleW(L"Taskbar.dll"));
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

}  // namespace tbf::elements
