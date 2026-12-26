// What makes a folder pin open a folder: loaded into explorer by TbfLoader.exe through the
// documented SetWindowsHookEx API, it replaces one entry in one of Taskbar.dll's virtual tables,
// CTaskBand::Launch, and keeps folder pins from launching anything. Everything else passes through.
//
// Where another program draws the taskbar (StartAllBack does, with a taskbar of its own inside explorer), Windows' is not
// there and nothing is hooked: a pin starts TbfOpen.exe, as Windows would have it, and that asks the panel for the folder.
//
// It stays until explorer exits, or until the unload event asks it to leave.
#include <windows.h>
#include <strsafe.h>

#include <cstdlib>

#include "../common/product.h"
#include "../common/state.h"
#include "../common/taskbar.h"
#include "../common/util.h"
#include "log.h"
#include "look.h"
#include "panel.h"

namespace {

HMODULE g_self;     // for the panel
HMODULE g_selfRef;  // extra reference that keeps the DLL mapped while the hook is live
LONG g_started;     // set once per load of this module
LONG g_inFlight;    // hook bodies currently executing
BYTE* g_taskbar;    // Taskbar.dll base address, or null: the taskbar here is another program's, and there is no hook
tbf::TaskbarOffsets g_offsets;  // for that Taskbar.dll
HANDLE g_loaded;    // the mutex that says we are in
HANDLE g_unload;    // the event that asks us to leave
wchar_t g_data[MAX_PATH];

using LaunchFn = HRESULT (*)(void* self, void* group, const POINT* point, int options);
using GetAppIdFn = PCWSTR (*)(void* self);
LaunchFn g_origLaunch;

constexpr DWORD kStableAfter = 30000;  // a load that lasts this long is not a crashing one

// The pin's AppUserModelID, but only from an object whose vtable proves it is a CTaskGroup.
PCWSTR AppIdOf(void* group) {
    if (!group) return nullptr;
    void** vtable = *static_cast<void***>(group);
    if (reinterpret_cast<BYTE*>(vtable) != g_taskbar + g_offsets.taskGroupVftable) return nullptr;
    return reinterpret_cast<GetAppIdFn>(vtable[g_offsets.getAppIdSlot])(group);
}

// Runs on the taskbar thread: reads a pointer or two and posts a message. (And on a taskbar styled by another program
// reads how it looks.)
HRESULT LaunchHook(void* self, void* group, const POINT* point, int options) {
    InterlockedIncrement(&g_inFlight);
    bool suppress = false;
    __try {
        const PCWSTR appId = AppIdOf(group);
        if (tbf::IsFolderAppId(appId) && tbf::panel::Healthy()) {
            tbf::OpenRequest request = {};
            POINT at = {};
            if (point) at = *point;
            else GetCursorPos(&at);
            request.anchorX = at.x + (tbf::Windows10() ? 0 : 1);  // Windows 11 reports the button's left edge minus one
            request.anchorY = at.y;
            StringCchCopyW(request.appId, ARRAYSIZE(request.appId), appId);
            if (tbf::look::Styled()) {  // this is the thread to do it on
                tbf::look::Read();
                const POINT corner = tbf::look::Corner(request.appId, {request.anchorX, request.anchorY});
                request.anchorX = corner.x;
            }
            tbf::panel::Toggle(request);
            suppress = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        tbf::Log(L"shell: fault in the hook (0x%08lX), passing through", GetExceptionCode());
        suppress = false;
    }
    // A folder pin we cannot serve launches its stub, which explains or opens it itself.
    const HRESULT result = suppress ? S_OK : g_origLaunch(self, group, point, options);
    InterlockedDecrement(&g_inFlight);
    return result;
}

void** LaunchSlot() {
    return reinterpret_cast<void**>(g_taskbar + g_offsets.taskBandVftable) + g_offsets.launchSlot;
}

// Writes `replacement` into the slot only if it currently holds `expected`.
bool SwapSlot(void** slot, void* expected, void* replacement) {
    DWORD protection = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &protection)) return false;
    const bool swapped = InterlockedCompareExchangePointer(slot, replacement, expected) == expected;
    VirtualProtect(slot, sizeof(void*), protection, &protection);
    return swapped;
}

// Offsets for the taskbar loaded here: the built-in ones, or those TbfLoader has worked out since.
bool FindOffsets() {
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_taskbar);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(g_taskbar + dos->e_lfanew);
    return tbf::OffsetsFor(g_data, *nt, g_offsets);
}

bool XfgEnforced() {
    PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY policy = {};
    if (!GetProcessMitigationPolicy(GetCurrentProcess(), ProcessControlFlowGuardPolicy, &policy, sizeof(policy)))
        return true;  // cannot tell, so assume the worst
    return policy.EnableXfg;
}

// Fails closed: anything unexpected and the taskbar stays as Windows made it.
bool InstallHook() {
    if (!FindOffsets())
        return tbf::Log(L"shell: no hook, there are no offsets for this taskbar (Windows updated?)"), false;
    if (XfgEnforced()) return tbf::Log(L"shell: no hook, extended flow guard is enforced"), false;

    const auto appIdSlot =
        reinterpret_cast<void**>(g_taskbar + g_offsets.taskGroupVftable) + g_offsets.getAppIdSlot;
    if (*LaunchSlot() != g_taskbar + g_offsets.launch || *appIdSlot != g_taskbar + g_offsets.getAppId)
        return tbf::Log(L"shell: no hook, a table entry is not what was expected (another tool hooked it?)"), false;

    g_origLaunch = reinterpret_cast<LaunchFn>(*LaunchSlot());
    if (!SwapSlot(LaunchSlot(), reinterpret_cast<void*>(g_origLaunch), reinterpret_cast<void*>(&LaunchHook)))
        return tbf::Log(L"shell: no hook, could not write the table"), false;
    return true;
}

// False if the slot no longer holds our function: something hooked it since, and still calls ours.
bool RemoveHook() {
    if (!g_taskbar) return true;
    return SwapSlot(LaunchSlot(), reinterpret_cast<void*>(&LaunchHook), reinterpret_cast<void*>(g_origLaunch));
}

// Waits to be asked to leave. Also clears the crash counter once this load has proved stable.
DWORD WINAPI Watch(void*) {
    if (WaitForSingleObject(g_unload, kStableAfter) == WAIT_TIMEOUT) {
        tbf::state::SetFailedLoads(g_data, 0);
        WaitForSingleObject(g_unload, INFINITE);
    }
    // Leaving while another tool's hook calls into this module would crash explorer: stay until asked
    // again with the slot back in our hands.
    while (!RemoveHook()) {
        tbf::Log(L"shell: staying, something else has hooked the same table entry since");
        tbf::state::SetFailedLoads(g_data, 0);
        ResetEvent(g_unload);
        WaitForSingleObject(g_unload, INFINITE);
    }
    while (InterlockedCompareExchange(&g_inFlight, 0, 0) != 0) Sleep(50);
    Sleep(500);  // let any thread that just left the hook finish returning
    tbf::panel::Stop();  // returns once the panel has released everything
    tbf::state::SetFailedLoads(g_data, 0);
    CloseHandle(g_unload);
    CloseHandle(g_loaded);
    g_unload = g_loaded = nullptr;
    tbf::Log(L"shell: unloaded, the taskbar is as it was");
    FreeLibraryAndExitThread(g_selfRef, 0);
}

HWND OwnTaskbar() {
    for (HWND bar = nullptr; (bar = FindWindowExW(nullptr, bar, L"Shell_TrayWnd", nullptr)) != nullptr;) {
        DWORD process = 0;
        GetWindowThreadProcessId(bar, &process);
        if (process == GetCurrentProcessId()) return bar;
    }
    return nullptr;
}

void Start() {
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&g_started), &g_self))
        return;
    const std::wstring data = tbf::DefaultDataDirectory();
    if (data.empty() || data.size() >= ARRAYSIZE(g_data)) return;
    StringCchCopyW(g_data, ARRAYSIZE(g_data), data.c_str());
    tbf::state::Create(data);
    tbf::LogOpen(data);

    wchar_t name[96];
    StringCchPrintfW(name, ARRAYSIZE(name), L"%s%lu", tbf::kLoadedMutex, GetCurrentProcessId());
    g_loaded = CreateMutexW(nullptr, FALSE, name);
    if (!g_loaded || GetLastError() == ERROR_ALREADY_EXISTS) {
        tbf::Log(L"shell: already loaded in this explorer");
        if (g_loaded) CloseHandle(g_loaded);
        g_loaded = nullptr;
        return;
    }
    const auto refuse = [](const wchar_t* why) {
        tbf::Log(L"shell: %s", why);
        CloseHandle(g_loaded);  // so the loader does not take us for loaded
        g_loaded = nullptr;
    };
    const int failed = tbf::state::FailedLoads(data);
    if (failed >= tbf::state::kMostFailedLoads)
        return refuse(L"doing nothing: explorer ended soon after the last loads (TbfLoader --repair resets)");

    const HWND buttons = tbf::ButtonsOf(OwnTaskbar());
    g_taskbar = reinterpret_cast<BYTE*>(GetModuleHandleW(tbf::Windows10() ? nullptr : L"Taskbar.dll"));
    if (!buttons && (!g_taskbar || tbf::Windows10())) return refuse(L"refused, the taskbar is only just being made");  // the loader waits for it

    StringCchPrintfW(name, ARRAYSIZE(name), L"%s%lu", tbf::kUnloadEvent, GetCurrentProcessId());
    g_unload = CreateEventW(nullptr, TRUE, FALSE, name);
    // One that was there already is someone else's, who could then take us out whenever they liked.
    if (g_unload && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(g_unload);
        g_unload = nullptr;
    }
    if (!g_unload) return refuse(L"could not create the unload event");

    tbf::state::SetFailedLoads(data, failed + 1);
    // The panel first: the hook only takes clicks once the panel can answer them.
    tbf::panel::Options options;
    options.dataDirectory = data;
    options.moduleDirectory = tbf::ModuleDirectory(g_self);
    options.markPins = options.ownTaskbar = g_taskbar != nullptr;
    if (!tbf::panel::Start(g_self, options)) {
        tbf::state::SetFailedLoads(data, failed);
        CloseHandle(g_unload);  // else every later load would find its name taken
        g_unload = nullptr;
        return refuse(L"could not start the panel thread");
    }
    const auto back = [&](const wchar_t* why) {
        tbf::panel::Stop();
        tbf::state::SetFailedLoads(data, failed);
        CloseHandle(g_unload);
        g_unload = nullptr;
        refuse(why);
    };
    // A pin that is not hooked starts TbfOpen.exe. On Windows 10 that is as good, but for a moment: the taskbar there is not
    // looked at. On Windows 11 it would leave the folders without what comes with the taskbar's own elements.
    const bool hooked = g_taskbar && InstallHook();
    if (!hooked) {
        const bool own = g_taskbar && !tbf::Windows10();
        g_taskbar = nullptr;
        if (own) return back(L"refused, there is no hook");
    }
    // From here the DLL must stay mapped until the watcher has restored the slot.
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&g_started),
                            &g_selfRef)) {
        RemoveHook();
        return back(L"could not pin the module");
    }
    const HANDLE watcher = CreateThread(nullptr, 0, Watch, nullptr, 0, nullptr);
    if (!watcher) {
        RemoveHook();
        back(L"could not start the watcher thread");
        FreeLibrary(g_selfRef);  // safe while running here: the Windows hook still holds its own reference
        return;
    }
    CloseHandle(watcher);
    if (!hooked) {
        tbf::Log(L"shell: loaded; %s, so folders open by way of TbfOpen.exe",
                 tbf::Windows10() ? L"this taskbar is not known" : L"another program draws the taskbar");
        return;
    }
    tbf::Log(L"shell: loaded, watching for folder pins");
    const auto taskbar = reinterpret_cast<const IMAGE_NT_HEADERS64*>(g_taskbar + reinterpret_cast<const IMAGE_DOS_HEADER*>(g_taskbar)->e_lfanew);
    tbf::Detail(L"shell: from %s, for the taskbar %08lX %lX", options.moduleDirectory.c_str(), taskbar->FileHeader.TimeDateStamp,
                taskbar->OptionalHeader.SizeOfImage);
}

}  // namespace

// Runs on the taskbar thread. Its only job is to get this DLL initialised inside explorer.
extern "C" __declspec(dllexport) LRESULT CALLBACK TbfHookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && InterlockedCompareExchange(&g_started, 1, 0) == 0) Start();
    return CallNextHookEx(nullptr, code, wParam, lParam);
}
