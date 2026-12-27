// Leak test for the code that runs inside explorer.exe.
//
//   leaktest.exe <dll> <data> [open/close cycles] [load/unload rounds] [--paced] [--nav] [--no-open]
//                (--pins: ask for pins instead of opening; only the test DLL, which stops short of
//                making them)
//
// <data> is a data directory made by make-testdata.ps1. The DLL is the one that goes into
// explorer (TbfShell.dll) or the debug build with the deliberate-leak switches. The panel is
// opened below the bottom of the screens with starting of programs turned off, so nothing shows.
//
// A leak is growth that keeps pace with how often the code runs. Caches and pools swell and
// drain, so single readings mislead: each test takes many samples and compares the LOWEST
// value reached in its first half with the lowest in its second. A leak lifts that floor.
//   heap blocks   every allocation in every heap of the process, ours and Windows'
//   own blocks    our C++ allocations (only the debug DLL can count these)
//   plus private and GPU memory, handles, threads, GDI and USER objects.
//
// Exit codes: 0 nothing grew, 1 something grew, 3 our own code kept something, 4 the test did
// not run as intended (the DLL did not load, or the panel did not do what was asked).
#define NOMINMAX
#include <windows.h>

#include <objbase.h>
#include <propkey.h>
#include <propvarutil.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <winternl.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_4.h>
#include <imm.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <oleacc.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <fstream>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "imm32.lib")

#include "../src/common/product.h"
#include "../src/common/run.h"
#include "../src/common/util.h"
#include "../src/shell/rows.h"  // the menus' commands
#include "stylebar.h"

using Microsoft::WRL::ComPtr;

namespace {

// Allocations still held after unloading, over those present before loading. Clean runs keep
// fewer than 2000 (Windows' one-time caches).
constexpr long kAfterUnloadBlocks = 4000;
constexpr wchar_t kFolderAppId[] = L"TaskbarFolders.Folder.test";

struct Options {
    bool paced;   // wait for the panel to hide after every close, as between real clicks
    bool nav;     // also hover, scroll, drag, step into folders and back, open menus, choose items
    bool noOpen;  // reload test: start and stop only
    bool held;    // the same, while someone holds on to an object for screen readers until later
    bool launch;   // start programs for real (tests\noop.cpp) instead of the dry run
    bool preview;  // show an item's open windows, as hovering over it does
    bool pages;    // turn the pages of a paged folder every way there is
    bool orders;   // folders of a size and an order of their own
    bool pins;     // ask for folders to be pinned, as the editor does
    bool follow;   // say that the pin's button has moved, as TbfOpen.exe does while a folder is shown
    bool work;     // search, ask before opening everything, rename, move, remove and put back
    bool files;    // a live folder, with other files in it every time
    bool marks;    // the bars under the folders' buttons on the taskbar
    bool icons;    // the same on the icons themselves, of a taskbar there is a way into
    bool drop;     // things dragged in from outside, and the panel kept open
    bool dock;     // opened from the Dock of RustyFiles, with a window that stands in for the folder
    bool menus;    // from there and from Windows' taskbar by turns, and the menus either has
    bool reader;   // another program reads the panel all the while, as Narrator does
    bool styled;   // on a taskbar that another program has styled, one way and another by turns
};

struct Snapshot {
    double privateMb;
    double gpuMb;
    double heapMb;
    long heapBlocks;
    long heapsSkipped;
    long handles;
    long threads;
    long gdi;
    long user;
};

struct Panel {
    HMODULE module;
    BOOL (*start)(const wchar_t*, BOOL, BOOL);
    BOOL (*ready)();
    void (*stop)();
    unsigned long (*references)();  // graphics device references left; debug DLL only
    long (*ownBlocks)();            // C++ blocks left; debug DLL only
    long (*thumbnails)();           // window pictures not given back; debug DLL only
    long (*recolours)();            // times the colours changed; debug DLL only
    HWND window;                    // null for a control DLL, which has no panel
};

ComPtr<IDXGIAdapter3> g_adapter;
std::wstring g_data;
bool g_ownFailure;  // our own code failed to give something back
unsigned long g_deviceReferences;
long g_thumbnails;            // window pictures left after stopping
long (*g_thumbnailsNow)();    // those registered at this moment
long g_wrong;  // things the panel did not do as asked
HANDLE g_launched;  // --launch: released once by every program that was started

// --launch-control: the same opens and the same programs, but the host starts them itself, the
// plainest way, and the panel only pretends to. What grows then grows without our launch code.
HANDLE g_controlWake;
std::wstring g_controlTargets[2];  // filled before the thread starts, then only read
volatile int g_controlIndex;
bool g_stillRun;  // this run is as with animation effects off (TBF_TEST_STILL)
bool g_controlBare;  // --launch-process: CreateProcessW alone, the shell not involved

DWORD WINAPI ControlLauncher(void*) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        if (MsgWaitForMultipleObjects(1, &g_controlWake, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0) {
            const std::wstring& target = g_controlTargets[g_controlIndex];
            const std::wstring directory = target.substr(0, target.find_last_of(L'\\'));
            if (g_controlBare) {
                STARTUPINFOW startup = {sizeof(startup)};
                PROCESS_INFORMATION process = {};
                if (CreateProcessW(g_controlTargets[0].c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                                   &startup, &process)) {
                    CloseHandle(process.hThread);
                    CloseHandle(process.hProcess);
                }
            } else {
                SHELLEXECUTEINFOW info = {sizeof(info)};
                info.fMask = SEE_MASK_NOASYNC;
                info.lpFile = target.c_str();
                info.lpDirectory = directory.c_str();
                info.nShow = SW_SHOWNORMAL;
                ShellExecuteExW(&info);
            }
        }
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
    }
}

DWORD g_standInThread;  // the one that owns the windows below

// Windows to be found and pictured (--preview): off every monitor, without taskbar buttons, the
// first three with the identity the test folder's items name.
DWORD WINAPI SourceWindows(void* ready) {
    g_standInThread = GetCurrentThreadId();
    // These stand for other programs' windows, so nothing they do may add to what this process holds.
    // Without this, a preview click that Windows lets bring one to the front loads Windows' text
    // input into this process, at whatever opening that happens to be (explorer has it already).
    ImmDisableIME(GetCurrentThreadId());
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW windowClass = {};
    windowClass.lpfnWndProc = DefWindowProcW;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_HIGHLIGHT + 1);
    windowClass.lpszClassName = L"TaskbarFolders.LeakTest.Source";
    RegisterClassW(&windowClass);
    ComPtr<ITaskbarList> taskbar;
    if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar))))
        taskbar->HrInit();
    // Runs side by side each look for their own: TBF_TEST_SOURCE tells them apart (make-testdata.ps1).
    wchar_t own[64] = L"";
    GetEnvironmentVariableW(L"TBF_TEST_SOURCE", own, ARRAYSIZE(own));
    const std::wstring identity = std::wstring(L"TbfTest.Preview") + own;
    for (int i = 0; i < 24; ++i) {
        const HWND window = CreateWindowExW(WS_EX_APPWINDOW, windowClass.lpszClassName, L"Window for the leak test",
                                            WS_OVERLAPPEDWINDOW, -20000, -20000, 640, 480, nullptr, nullptr,
                                            windowClass.hInstance, nullptr);
        ComPtr<IPropertyStore> store;
        if (i < 3 && SUCCEEDED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store)))) {
            PROPVARIANT value;
            if (SUCCEEDED(InitPropVariantFromString(identity.c_str(), &value))) {
                store->SetValue(PKEY_AppUserModel_ID, value);
                PropVariantClear(&value);
            }
        }
        ShowWindow(window, SW_SHOWNOACTIVATE);
        if (taskbar) taskbar->DeleteTab(window);
    }
    SetEvent(static_cast<HANDLE>(ready));
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
    return 0;
}

// A stand-in for the taskbar, so that opening the panel holds it up here as it does in explorer.
HWND g_tray;
bool g_trayStyled, g_trayButtons;
void* g_trayFrames[2];  // what is in it, if it is styled
constexpr UINT kNameButtons = WM_APP + 1, kLookAtButtons = WM_APP + 2;
DWORD WINAPI Tray(void* ready) {
    WNDCLASSW windowClass = {};
    windowClass.lpfnWndProc = [](HWND window, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
        if (message == kNameButtons) return NameButtons(*reinterpret_cast<const Buttons*>(lParam)), 0;
        if (message == kLookAtButtons) return LookAtButtons(*reinterpret_cast<Buttons*>(lParam)), 0;
        return DefWindowProcW(window, message, wParam, lParam);
    };
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = L"Shell_TrayWnd";
    RegisterClassW(&windowClass);
    // Below the screens, where the tests anchor the panel; never shown.
    g_tray = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass.lpszClassName, L"", WS_POPUP, GetSystemMetrics(SM_CXSCREEN) / 2,
                             GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) + 4000, 100, 48,
                             nullptr, nullptr, windowClass.hInstance, nullptr);
    if (g_trayStyled && !MakeStyledBars(g_tray, g_trayFrames, g_trayButtons)) g_trayStyled = false;
    SetEvent(static_cast<HANDLE>(ready));
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
    return 0;
}

// What explorer already holds for itself. With these alive, the graphics libraries stay
// loaded while our DLL comes and goes, as they do in the real host.
struct HostGraphics {
    ComPtr<ID3D11Device> d3d;
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Device> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<IDCompositionDesktopDevice> composition;

    // With `software`, the graphics card's driver stays out of the process.
    bool Create(bool software) {
        ComPtr<IDXGIDevice> dxgi;
        CO_MTA_USAGE_COOKIE cookie;  // explorer keeps COM alive for its whole life
        return SUCCEEDED(CoIncrementMTAUsage(&cookie)) &&
               SUCCEEDED(D3D11CreateDevice(nullptr, software ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE,
                                           nullptr,
                                           D3D11_CREATE_DEVICE_BGRA_SUPPORT |
                                               (software ? D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS
                                                         : 0),
                                           nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr)) &&
               SUCCEEDED(d3d.As(&dxgi)) &&
               SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2dFactory.GetAddressOf())) &&
               SUCCEEDED(d2dFactory->CreateDevice(dxgi.Get(), &d2d)) &&
               SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                             reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))) &&
               SUCCEEDED(DCompositionCreateDevice2(d2d.Get(), IID_PPV_ARGS(&composition)));
    }
};

// ---- heaps ----------------------------------------------------------------------------
// Nothing called during a walk may allocate: the heap being walked is locked.

struct Block {
    const void* address;
    DWORD size;
};

struct Totals {
    long blocks;
    ULONGLONG bytes;
};

using Visit = void (*)(void* context, const void* data, DWORD size);

// False if Windows cannot walk that heap (some private heaps of graphics components make
// HeapWalk fault).
bool WalkHeap(HANDLE heap, Visit visit, void* context) {
    bool locked = false, walked = false;
    __try {
        locked = HeapLock(heap) != FALSE;
        if (locked) {
            PROCESS_HEAP_ENTRY entry = {};
            while (HeapWalk(heap, &entry))
                if (entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) visit(context, entry.lpData, entry.cbData);
            walked = GetLastError() == ERROR_NO_MORE_ITEMS;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (locked) HeapUnlock(heap);
    return walked;
}

void WalkHeaps(Snapshot& s) {
    HANDLE heaps[256];
    const DWORD count = GetProcessHeaps(ARRAYSIZE(heaps), heaps);
    Totals all = {};
    s.heapsSkipped = 0;
    for (DWORD i = 0; i < count && i < ARRAYSIZE(heaps); ++i) {
        Totals one = {};
        const Visit add = [](void* context, const void*, DWORD size) {
            auto* totals = static_cast<Totals*>(context);
            ++totals->blocks;
            totals->bytes += size;
        };
        if (WalkHeap(heaps[i], add, &one)) {
            all.blocks += one.blocks;
            all.bytes += one.bytes;
            continue;
        }
        ++s.heapsSkipped;
        // Our allocations and most of Windows' go to the process heap: blind without it.
        if (heaps[i] == GetProcessHeap()) {
            wprintf(L"the process heap could not be walked; the test cannot judge\n");
            exit(4);
        }
    }
    s.heapBlocks = all.blocks;
    s.heapMb = all.bytes / 1048576.0;
}

// Remembering which blocks exist, to show afterwards what the new ones are.
constexpr size_t kMaxBlocks = 200000;
Block g_blocks[kMaxBlocks];
const void* g_marked[kMaxBlocks];
size_t g_blockCount;
size_t g_markedCount;

void ListBlocks() {
    HANDLE heaps[256];
    const DWORD count = GetProcessHeaps(ARRAYSIZE(heaps), heaps);
    g_blockCount = 0;
    for (DWORD i = 0; i < count && i < ARRAYSIZE(heaps); ++i) {
        const size_t before = g_blockCount;
        const Visit add = [](void*, const void* data, DWORD size) {
            if (g_blockCount < kMaxBlocks) g_blocks[g_blockCount++] = {data, size};
        };
        if (!WalkHeap(heaps[i], add, nullptr)) g_blockCount = before;
    }
}

DWORD g_markedSizes[kMaxBlocks];  // sorted
long g_oneSize;                   // how many more blocks there are of the size that grew the most, and which size
DWORD g_oneSizeBytes;

// Remembers the blocks without allocating, so that marking does not change what is measured.
void MarkBlocks() {
    ListBlocks();
    for (size_t i = 0; i < g_blockCount; ++i) {
        g_marked[i] = g_blocks[i].address;
        g_markedSizes[i] = g_blocks[i].size;
    }
    g_markedCount = g_blockCount;
    std::sort(g_marked, g_marked + g_markedCount);
    std::sort(g_markedSizes, g_markedSizes + g_markedCount);
}

// Every module seen while the DLL was loaded, since some are gone again when we look.
std::map<ULONG_PTR, std::pair<ULONG_PTR, std::wstring>> g_modules;  // base -> end, name

// To tell a step in the counts from a leak: what arrived in the process once the openings were under
// way, and at which of them. Kept without allocating, since it is filled under the loader lock.
struct Arrival {
    int opening;
    DWORD thread;  // that loaded it
    bool front;    // a window of ours was in front just then
    void* callers[40];
    USHORT callerCount;
    wchar_t name[64];
};
DWORD g_panelThread;
Arrival g_arrivals[100];
long g_arrivalCount;
int g_opening;  // of the openings so far, warm-up included
HANDLE g_firstReader;

void RememberModules() {
    HMODULE modules[1024];
    DWORD bytes = 0;
    if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes)) return;
    for (DWORD i = 0; i < bytes / sizeof(HMODULE) && i < ARRAYSIZE(modules); ++i) {
        MODULEINFO info = {};
        wchar_t name[MAX_PATH];
        if (GetModuleInformation(GetCurrentProcess(), modules[i], &info, sizeof(info)) &&
            GetModuleBaseNameW(GetCurrentProcess(), modules[i], name, ARRAYSIZE(name)))
            g_modules[reinterpret_cast<ULONG_PTR>(info.lpBaseOfDll)] = {
                reinterpret_cast<ULONG_PTR>(info.lpBaseOfDll) + info.SizeOfImage, name};
    }
}

// Also every load as it happens: a module can come and go between two looks.
void CALLBACK OnModule(ULONG reason, const void* data, void*) {
    struct Loaded {  // LDR_DLL_NOTIFICATION_DATA
        ULONG flags;
        const UNICODE_STRING* fullName;
        const UNICODE_STRING* baseName;
        void* base;
        ULONG size;
    };
    const auto* module = static_cast<const Loaded*>(data);
    if (reason != 1 || !module) return;  // 1: loaded
    g_modules[reinterpret_cast<ULONG_PTR>(module->base)] = {
        reinterpret_cast<ULONG_PTR>(module->base) + module->size,
        std::wstring(module->baseName->Buffer, module->baseName->Length / sizeof(wchar_t))};
    if (g_opening < 5) return;  // the first openings load what they need
    const long at = InterlockedIncrement(&g_arrivalCount) - 1;
    if (at >= static_cast<long>(ARRAYSIZE(g_arrivals))) return;
    g_arrivals[at].opening = g_opening;
    g_arrivals[at].thread = GetCurrentThreadId();
    DWORD front = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &front);
    g_arrivals[at].front = front == GetCurrentProcessId();
    g_arrivals[at].callerCount = RtlCaptureStackBackTrace(1, ARRAYSIZE(g_arrivals[at].callers), g_arrivals[at].callers, nullptr);
    wcsncpy_s(g_arrivals[at].name, module->baseName->Buffer,
              (std::min<size_t>)(module->baseName->Length / sizeof(wchar_t), ARRAYSIZE(g_arrivals[at].name) - 1));
}

// This process's windows, top-level and message-only, with the module each one's procedure is in.
std::map<HWND, std::wstring> OwnWindows() {
    std::map<HWND, std::wstring> found;
    for (const HWND parent : {HWND(nullptr), HWND_MESSAGE})
        for (HWND window = nullptr; (window = FindWindowExW(parent, window, nullptr, nullptr)) != nullptr;) {
            DWORD process = 0;
            GetWindowThreadProcessId(window, &process);
            if (process != GetCurrentProcessId()) continue;
            wchar_t type[128] = L"";
            GetClassNameW(window, type, ARRAYSIZE(type));
            const auto procedure = static_cast<ULONG_PTR>(GetClassLongPtrW(window, GCLP_WNDPROC));
            std::wstring owner = L"?";
            if (auto after = g_modules.upper_bound(procedure); after != g_modules.begin()) {
                const auto& [base, module] = *--after;
                if (procedure < module.first) owner = module.second;
            }
            found[window] = std::wstring(type) + L" (" + owner + L")" +
                            (GetWindowThreadProcessId(window, nullptr) == g_panelThread ? L" on the panel's thread"
                                                                                        : L" on another thread");
        }
    return found;
}

void PrintArrivals(const std::map<HWND, std::wstring>& before, int warmUp) {
    const long count = (std::min)(g_arrivalCount, static_cast<long>(ARRAYSIZE(g_arrivals)));
    for (long i = 0; i < count; ++i)
        wprintf(L"  module loaded at cycle %d on %s thread, %s: %s\n", g_arrivals[i].opening - warmUp,
                g_arrivals[i].thread == g_panelThread     ? L"the panel's"
                : g_arrivals[i].thread == g_standInThread ? L"the stand-in windows'"
                                                          : L"another",
                g_arrivals[i].front ? L"our window in front" : L"nothing of ours in front", g_arrivals[i].name);
    RememberModules();
    // Who asked for them, as modules: what a program from elsewhere does on our thread is told by this alone.
    for (long i = 0; i < count; ++i) {
        if (g_arrivals[i].thread != g_panelThread) continue;
        wprintf(L"  %s came by way of:", g_arrivals[i].name);
        std::wstring last;
        for (USHORT c = 0; c < g_arrivals[i].callerCount; ++c) {
            const auto address = reinterpret_cast<ULONG_PTR>(g_arrivals[i].callers[c]);
            auto after = g_modules.upper_bound(address);
            const bool known = after != g_modules.begin() && address < std::prev(after)->second.first;
            const std::wstring name = known ? std::prev(after)->second.second : L"?";
            if (name == last && name != L"TbfShell.dll") continue;
            wprintf(L" %s+0x%llX", name.c_str(), known ? static_cast<unsigned long long>(address - std::prev(after)->first) : 0ull);
            last = name;
        }
        wprintf(L"\n");
    }
    for (const auto& [window, what] : OwnWindows())
        if (!before.count(window)) wprintf(L"  window made since the fifth opening: %s\n", what.c_str());
}

void WatchModules() {
    using Register = LONG(NTAPI*)(ULONG, void(CALLBACK*)(ULONG, const void*, void*), void*, void**);
    const auto watch =
        reinterpret_cast<Register>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification"));
    static void* cookie;
    if (watch) watch(0, OnModule, nullptr, &cookie);
}

// Which modules the new blocks of one size point into (vtables, callbacks): who made them.
void PrintPointedModules(DWORD size, size_t count) {
    std::map<std::wstring, long> modules;
    int looked = 0;
    for (size_t i = 0; i < count && looked < 200; ++i) {
        if (g_blocks[i].size != size || std::binary_search(g_marked, g_marked + g_markedCount, g_blocks[i].address))
            continue;
        ++looked;
        ULONG_PTR values[64] = {};
        SIZE_T read = 0;
        ReadProcessMemory(GetCurrentProcess(), g_blocks[i].address, values,
                          (std::min<SIZE_T>)(size, sizeof(values)), &read);
        for (SIZE_T v = 0; v < read / sizeof(values[0]); ++v) {
            auto after = g_modules.upper_bound(values[v]);
            if (after == g_modules.begin()) continue;
            const auto& [base, module] = *--after;
            if (values[v] >= module.first) continue;
            wchar_t entry[MAX_PATH];
            swprintf_s(entry, L"%s+0x%llX", module.second.c_str(), static_cast<unsigned long long>(values[v] - base));
            ++modules[entry];
        }
    }
    if (modules.empty()) return;
    wprintf(L"      pointers into (from %d blocks):", looked);
    for (const auto& [name, hits] : modules)
        if (hits > looked / 4) wprintf(L" %s(%ld)", name.c_str(), hits);
    wprintf(L"\n");
}

// The sizes of which there are many more blocks than at MarkBlocks, with a sample of each.
void PrintNewBlocks(long atLeast) {
    ListBlocks();
    std::map<DWORD, std::pair<long, const void*>> bySize;  // net growth, one of the new ones
    const size_t now = g_blockCount;
    for (size_t i = 0; i < now; ++i) {
        auto& entry = bySize[g_blocks[i].size];
        ++entry.first;
        if (!std::binary_search(g_marked, g_marked + g_markedCount, g_blocks[i].address))
            entry.second = g_blocks[i].address;
    }
    for (auto& [size, entry] : bySize) {
        const auto marked = std::equal_range(g_markedSizes, g_markedSizes + g_markedCount, size);
        entry.first -= static_cast<long>(marked.second - marked.first);
    }
    // What is left behind at every opening is of the same size every time, while what Windows puts by for later is
    // of all sizes. So the size that grew the most tells a leak from noise with far fewer openings than the total does.
    g_oneSize = 0;
    for (const auto& [size, entry] : bySize)
        if (entry.first > g_oneSize) g_oneSize = entry.first, g_oneSizeBytes = size;
    std::vector<std::pair<long, DWORD>> most;
    for (const auto& [size, entry] : bySize) most.push_back({-entry.first, size});
    std::sort(most.begin(), most.end());
    wprintf(L"    grew most:");
    for (size_t i = 0; i < most.size() && i < 6; ++i) wprintf(L" %+ld of %lu bytes,", -most[i].first, most[i].second);
    wprintf(L"\n");
    for (const auto& [size, entry] : bySize) {
        if (entry.first < atLeast || !entry.second) continue;
        BYTE bytes[96] = {};
        SIZE_T read = 0;
        ReadProcessMemory(GetCurrentProcess(), entry.second, bytes, size < sizeof(bytes) ? size : sizeof(bytes), &read);
        wprintf(L"    %+ld blocks of %lu bytes, one reads: ", entry.first, size);
        for (SIZE_T i = 0; i < read; ++i)
            if (bytes[i]) wprintf(L"%c", bytes[i] >= 32 && bytes[i] < 127 ? bytes[i] : L'.');
        wprintf(L"\n      hex:");
        for (SIZE_T i = 0; i < read && i < 64; ++i) wprintf(L" %02x", bytes[i]);
        wprintf(L"\n");
        PrintPointedModules(size, now);
        // A first value that looks like code or constant data, and where the nearest module sits.
        ULONG_PTR first = 0;
        if (read >= sizeof(first)) memcpy(&first, bytes, sizeof(first));
        if (first > 0x7FF000000000ull) {
            auto after = g_modules.upper_bound(first);
            if (after != g_modules.begin()) {
                const auto& [base, module] = *--after;
                wprintf(L"      first value %llX: %s%s+0x%llX\n", static_cast<unsigned long long>(first),
                        first < module.first ? L"" : L"beyond ", module.second.c_str(),
                        static_cast<unsigned long long>(first - base));
            }
        }
    }
}

// ---- address space --------------------------------------------------------------------

// Committed private memory by what it is used for, to say what a change in "private MB" is. The
// walk does not allocate.
struct Memory {
    double code, stacks, rest;  // MB: generated code; thread stacks; heaps and everything else
};

Memory PrivateMemory() {
    Memory sums = {};
    MEMORY_BASIC_INFORMATION region;
    void* allocation = nullptr;
    double pending = 0;  // of the allocation being walked, not yet known to be a stack or not
    bool stack = false;
    const auto close = [&] {
        (stack ? sums.stacks : sums.rest) += pending;
        pending = 0;
        stack = false;
    };
    for (const char* at = nullptr; VirtualQuery(at, &region, sizeof(region)) == sizeof(region);
         at = static_cast<const char*>(region.BaseAddress) + region.RegionSize) {
        if (region.AllocationBase != allocation) {
            close();
            allocation = region.AllocationBase;
        }
        if (region.State != MEM_COMMIT || region.Type != MEM_PRIVATE) continue;
        const double size = region.RegionSize / 1048576.0;
        if (region.Protect & PAGE_GUARD) stack = true;
        if (region.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
            sums.code += size;
        else
            pending += size;
    }
    close();
    return sums;
}

// Every private allocation and how much of it is committed, to compare two moments.
struct Region {
    const void* base;
    SIZE_T committed;
    DWORD protect;  // of its largest committed piece
    SIZE_T largest;
};
constexpr size_t kMaxRegions = 20000;
Region g_regionsBefore[kMaxRegions], g_regionsNow[kMaxRegions], g_regionsPrevious[kMaxRegions];
size_t g_regionsBeforeCount, g_regionsPreviousCount;

size_t ListRegions(Region* out) {
    size_t count = 0;
    MEMORY_BASIC_INFORMATION region;
    for (const char* at = nullptr; VirtualQuery(at, &region, sizeof(region)) == sizeof(region);
         at = static_cast<const char*>(region.BaseAddress) + region.RegionSize) {
        if (region.State != MEM_COMMIT || region.Type != MEM_PRIVATE) continue;
        if (!count || out[count - 1].base != region.AllocationBase) {
            if (count == kMaxRegions) break;
            out[count++] = {region.AllocationBase, 0, 0, 0};
        }
        Region& last = out[count - 1];
        last.committed += region.RegionSize;
        if (region.RegionSize > last.largest) {
            last.largest = region.RegionSize;
            last.protect = region.Protect;
        }
    }
    return count;
}

void MarkRegions() {
    g_regionsBeforeCount = ListRegions(g_regionsBefore);
}

// What appeared, grew, shrank or went between an earlier listing and now.
void PrintRegionChanges(const Region* earlier, size_t earlierCount, const wchar_t* since) {
    const size_t now = ListRegions(g_regionsNow);
    HANDLE heaps[256];
    const DWORD heapCount = GetProcessHeaps(ARRAYSIZE(heaps), heaps);
    double appeared = 0, gone = 0, grown = 0, shrunk = 0;
    std::map<std::pair<SIZE_T, DWORD>, long> byShape;  // (committed KB, protection) of the new ones, less the gone ones
    size_t a = 0, b = 0;
    while (a < earlierCount || b < now) {
        const Region* before = a < earlierCount ? &earlier[a] : nullptr;
        const Region* after = b < now ? &g_regionsNow[b] : nullptr;
        if (before && (!after || before->base < after->base)) {
            gone += before->committed;
            --byShape[{before->committed / 1024, before->protect}];
            ++a;
        } else if (after && (!before || after->base < before->base)) {
            appeared += after->committed;
            ++byShape[{after->committed / 1024, after->protect}];
            ++b;
        } else {
            if (after->committed > before->committed) grown += after->committed - before->committed;
            if (after->committed < before->committed) shrunk += before->committed - after->committed;
            if (after->committed > before->committed + (256 << 10)) {
                bool heap = false;
                for (DWORD i = 0; i < heapCount && i < ARRAYSIZE(heaps); ++i) heap = heap || heaps[i] == after->base;
                wprintf(L"    grown: %p from %zu KB to %zu KB%s\n", after->base, before->committed / 1024,
                        after->committed / 1024, heap ? L" (a heap)" : L"");
            }
            ++a;
            ++b;
        }
    }
    wprintf(L"  private regions since %s: appeared %.2f MB, gone %.2f MB, grown %.2f MB, shrunk %.2f MB\n", since,
            appeared / 1048576, gone / 1048576, grown / 1048576, shrunk / 1048576);
    for (const auto& [shape, count] : byShape)
        if (count && (shape.first >= 64 || count > 4 || count < -4))
            wprintf(L"    %+ld of %zu KB, protection 0x%lX\n", count, shape.first, shape.second);
}

// ---- handles --------------------------------------------------------------------------

// Open handles by kernel object type, to tell what is piling up.
std::map<std::wstring, long> HandleTypes() {
    std::map<std::wstring, long> counts;
    alignas(8) BYTE buffer[1024];
    for (ULONG_PTR value = 4; value <= 0x10000; value += 4) {
        ULONG length = 0;
        if (NtQueryObject(reinterpret_cast<HANDLE>(value), ObjectTypeInformation, buffer, sizeof(buffer), &length) < 0)
            continue;
        const auto* info = reinterpret_cast<const PUBLIC_OBJECT_TYPE_INFORMATION*>(buffer);
        ++counts[std::wstring(info->TypeName.Buffer, info->TypeName.Length / sizeof(wchar_t))];
    }
    return counts;
}

void PrintHandleChanges(const std::map<std::wstring, long>& before) {
    std::map<std::wstring, long> change = HandleTypes();
    for (const auto& [type, count] : before) change[type] -= count;
    wprintf(L"  handle types changed since warm-up:");
    bool any = false;
    for (const auto& [type, count] : change) {
        if (!count) continue;
        wprintf(L" %+ld %s", count, type.c_str());
        any = true;
    }
    wprintf(L"%s\n", any ? L"" : L" none");
}

// Handle value -> "Type name", for the object types that are safe to ask for a name.
std::map<ULONG_PTR, std::wstring> NamedHandles() {
    std::map<ULONG_PTR, std::wstring> names;
    alignas(8) BYTE buffer[2048];
    for (ULONG_PTR value = 4; value <= 0x10000; value += 4) {
        const HANDLE handle = reinterpret_cast<HANDLE>(value);
        ULONG length = 0;
        if (NtQueryObject(handle, ObjectTypeInformation, buffer, sizeof(buffer), &length) < 0) continue;
        const auto* typeInfo = reinterpret_cast<const PUBLIC_OBJECT_TYPE_INFORMATION*>(buffer);
        const std::wstring type(typeInfo->TypeName.Buffer, typeInfo->TypeName.Length / sizeof(wchar_t));
        if (type != L"Mutant" && type != L"Section") continue;
        constexpr auto objectNameInformation = static_cast<OBJECT_INFORMATION_CLASS>(1);
        if (NtQueryObject(handle, objectNameInformation, buffer, sizeof(buffer), &length) < 0) continue;
        const auto* text = reinterpret_cast<const UNICODE_STRING*>(buffer);
        names[value] = type + L"  " +
                       (text->Length ? std::wstring(text->Buffer, text->Length / sizeof(wchar_t)) : L"(no name)");
    }
    return names;
}

void PrintNewNames(const std::map<ULONG_PTR, std::wstring>& before) {
    std::map<std::wstring, long> added;
    for (const auto& [handle, description] : NamedHandles())
        if (!before.count(handle)) ++added[description];
    for (const auto& [description, count] : added)
        if (count > 4) wprintf(L"    new x%ld: %s\n", count, description.c_str());
}

// Threads by the module their first function is in, to tell whose a new one is.
std::map<std::wstring, long> ThreadStarts() {
    std::map<std::wstring, long> counts;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return counts;
    THREADENTRY32 entry = {sizeof(entry)};
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId()) continue;
        std::wstring where = L"(cannot tell)";
        if (const HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID)) {
            void* start = nullptr;
            constexpr auto startAddress = static_cast<THREADINFOCLASS>(9);  // ThreadQuerySetWin32StartAddress
            if (NtQueryInformationThread(thread, startAddress, &start, sizeof(start), nullptr) >= 0) {
                HMODULE module = nullptr;
                wchar_t path[MAX_PATH] = L"";
                if (GetModuleHandleExW(
                        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                        static_cast<LPCWSTR>(start), &module) &&
                    GetModuleFileNameW(module, path, ARRAYSIZE(path)))
                    where = wcsrchr(path, L'\\') ? wcsrchr(path, L'\\') + 1 : path;
                else
                    where = L"code no longer loaded";
            }
            CloseHandle(thread);
        }
        ++counts[where];
    }
    CloseHandle(snapshot);
    return counts;
}

void PrintThreadChanges(const std::map<std::wstring, long>& before) {
    const std::map<std::wstring, long> now = ThreadStarts();
    std::map<std::wstring, long> change = now;
    for (const auto& [where, count] : before) change[where] -= count;
    wprintf(L"  threads changed since warm-up:");
    bool any = false;
    for (const auto& [where, count] : change) {
        if (!count) continue;
        wprintf(L" %+ld in %s", count, where.c_str());
        any = true;
    }
    wprintf(L"%s; now", any ? L"" : L" none");
    for (const auto& [where, count] : now) wprintf(L" %ld in %s,", count, where.c_str());
    wprintf(L"\n");
}

// ---- sampling and judging -------------------------------------------------------------

long ThreadCount() {
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return -1;
    long count = 0;
    THREADENTRY32 entry = {sizeof(entry)};
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
        if (entry.th32OwnerProcessID == GetCurrentProcessId()) ++count;
    CloseHandle(snapshot);
    return count;
}

Snapshot Take() {
    Snapshot s = {};
    PROCESS_MEMORY_COUNTERS_EX memory = {};
    memory.cb = sizeof(memory);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    s.privateMb = memory.PrivateUsage / 1048576.0;
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    s.handles = static_cast<long>(handles);
    if (g_adapter) {
        UINT64 gpu = 0;
        for (const auto segment : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL}) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
            if (SUCCEEDED(g_adapter->QueryVideoMemoryInfo(0, segment, &info))) gpu += info.CurrentUsage;
        }
        s.gpuMb = gpu / 1048576.0;
    }
    s.gdi = static_cast<long>(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS));
    s.user = static_cast<long>(GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS));
    s.threads = ThreadCount();
    WalkHeaps(s);
    return s;
}

void Print(const wchar_t* label, const Snapshot& s) {
    wprintf(L"  %-20s private %7.2f MB  gpu %6.2f MB  heap %6.2f MB in %6ld (%ld skipped)  handles %4ld  threads %3ld  gdi %2ld  user %2ld\n",
            label, s.privateMb, s.gpuMb, s.heapMb, s.heapBlocks, s.heapsSkipped, s.handles, s.threads, s.gdi, s.user);
    fflush(stdout);
}

// The lowest value of each measure over the samples of one half.
struct Floor {
    Snapshot low = {};
    bool any = false;
    double privates[128] = {};  // every sample's private MB; not a vector, which would be in the measured heaps
    int count = 0;

    double MedianPrivate() const {
        double sorted[ARRAYSIZE(privates)];
        std::copy(privates, privates + count, sorted);
        std::sort(sorted, sorted + count);
        return count ? (sorted[(count - 1) / 2] + sorted[count / 2]) / 2 : 0;
    }

    void Add(const Snapshot& s) {
        if (count < static_cast<int>(ARRAYSIZE(privates))) privates[count++] = s.privateMb;
        if (!any) {
            low = s;
            any = true;
            return;
        }
        low.privateMb = std::min(low.privateMb, s.privateMb);
        low.gpuMb = std::min(low.gpuMb, s.gpuMb);
        low.heapMb = std::min(low.heapMb, s.heapMb);
        low.heapBlocks = std::min(low.heapBlocks, s.heapBlocks);
        low.handles = std::min(low.handles, s.handles);
        low.threads = std::min(low.threads, s.threads);
        low.gdi = std::min(low.gdi, s.gdi);
        low.user = std::min(low.user, s.user);
    }
};

// `operations` is how many ran in the second half. `afterUnload` < 0: not measured.
//
// `privateByMedian`: compare the halves' median private memory, not their lowest. A load now and then
// reads about 6 MB low for one sample (a large block handed back to Windows and taken again): one
// such reading in the first half failed a flat run, and one in the second would hide real growth.
bool Judge(const Floor& first, const Floor& second, long operations, long sinceMarked, long ownBlocks, long afterUnload,
           bool privateByMedian = false) {
    const double privateGrowth = privateByMedian ? second.MedianPrivate() - first.MedianPrivate()
                                                 : second.low.privateMb - first.low.privateMb;
    const Snapshot& a = first.low;
    const Snapshot& b = second.low;
    struct Check {
        const wchar_t* name;
        double growth;
        double allowed;
    };
    std::vector<Check> checks = {
        // One block leaked per operation would be `operations` blocks: far above this.
        {L"heap blocks", static_cast<double>(b.heapBlocks - a.heapBlocks), 200 + 0.02 * operations},
        {L"blocks of one size", static_cast<double>(g_oneSize), static_cast<double>((std::max)(25L, sinceMarked / 4))},
        {L"heap MB", b.heapMb - a.heapMb, 1.0},
        {L"private MB", privateGrowth, 3.0},
        {L"GPU MB", b.gpuMb - a.gpuMb, 2.0},
        {L"handles", static_cast<double>(b.handles - a.handles), 8},
        {L"threads", static_cast<double>(b.threads - a.threads), 2},
        {L"GDI objects", static_cast<double>(b.gdi - a.gdi), 0},
        {L"USER objects", static_cast<double>(b.user - a.user), 2},
        {L"own C++ blocks (whole run)", static_cast<double>(ownBlocks), 0},
        {L"device references left", static_cast<double>(g_deviceReferences), 0},
        {L"window pictures left", static_cast<double>(g_thumbnails), 0},
    };
    if (ownBlocks > 0 || g_deviceReferences > 0 || g_thumbnails > 0) g_ownFailure = true;
    if (afterUnload >= 0)
        checks.push_back({L"blocks left after unloading", static_cast<double>(afterUnload), kAfterUnloadBlocks});
    bool passed = true;
    wprintf(L"  floor of the first half -> floor of the second (%ld operations)%s:\n", operations,
            privateByMedian ? L", private MB by median" : L"");
    for (const Check& check : checks) {
        const bool ok = check.growth <= check.allowed;
        wprintf(L"    %-28s %+10.2f  (limit %.2f)%s\n", check.name, check.growth, check.allowed, ok ? L"" : L"  <-- LEAK");
        passed = passed && ok;
    }
    return passed;
}

// ---- driving the panel ----------------------------------------------------------------

HWND FindPanel() {
    for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, tbf::kPanelClass, nullptr)) != nullptr;) {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process == GetCurrentProcessId()) return window;
    }
    return nullptr;
}

bool Load(const wchar_t* path, Panel& panel) {
    panel = {};
    panel.module = LoadLibraryW(path);
    if (!panel.module) {
        wprintf(L"  LoadLibrary failed (%lu)\n", GetLastError());
        return false;
    }
    panel.start = reinterpret_cast<BOOL (*)(const wchar_t*, BOOL, BOOL)>(GetProcAddress(panel.module, "TbfPanelStart"));
    panel.ready = reinterpret_cast<BOOL (*)()>(GetProcAddress(panel.module, "TbfPanelReady"));
    panel.stop = reinterpret_cast<void (*)()>(GetProcAddress(panel.module, "TbfPanelStop"));
    panel.references = reinterpret_cast<unsigned long (*)()>(GetProcAddress(panel.module, "TbfTestDeviceReferences"));
    panel.ownBlocks = reinterpret_cast<long (*)()>(GetProcAddress(panel.module, "TbfTestOwnBlocks"));
    panel.thumbnails = reinterpret_cast<long (*)()>(GetProcAddress(panel.module, "TbfTestThumbnails"));
    panel.recolours = reinterpret_cast<long (*)()>(GetProcAddress(panel.module, "TbfTestRecolours"));
    g_thumbnailsNow = panel.thumbnails;
    if (!panel.start || !panel.ready || !panel.stop || !panel.start(g_data.c_str(), FALSE, !g_launched || g_controlWake)) {
        wprintf(L"  the panel would not start\n");
        return false;
    }
    // Other tests may be running beside this one: allow for a busy machine.
    for (int i = 0; i < 15000 && !panel.ready(); ++i) Sleep(2);  // counted like Comes, for the same reason
    if (!panel.ready()) {
        wprintf(L"  the panel was not ready after 30 s\n");
        return false;
    }
    RememberModules();
    if (GetProcAddress(panel.module, "TbfTestIsControl")) return true;
    // Looking through the desktop's windows can come up empty while the panels of runs beside this
    // one are being destroyed, so look again before giving up.
    for (int i = 0; i < 100 && !(panel.window = FindPanel()); ++i) Sleep(10);
    if (!panel.window) wprintf(L"  the panel's window was not found\n");
    return panel.window != nullptr;
}

// Returns false if the DLL did not actually leave the process.
bool Unload(const wchar_t* path, Panel& panel, long& ownBlocks) {
    panel.stop();
    if (panel.ownBlocks) ownBlocks += panel.ownBlocks();
    if (panel.references) g_deviceReferences += panel.references();
    if (panel.thumbnails) g_thumbnails += panel.thumbnails();
    FreeLibrary(panel.module);
    const bool gone = GetModuleHandleW(path) == nullptr;
    if (!gone) g_ownFailure = true;
    return gone;
}

void Expect(bool ok, const wchar_t* what);

// The same while someone holds on to one of the objects for screen readers, and lets go of it only later: the DLL has
// to stay until then. That it leaves after that, by itself, is for Left to see.
bool UnloadHeld(const wchar_t* path, Panel& panel, long& ownBlocks, bool longer) {
    const auto take = reinterpret_cast<IRawElementProviderSimple* (*)()>(GetProcAddress(panel.module, "TbfTestKept"));
    if (!take) return wprintf(L"  only the test DLL can hold something back\n"), false;
    panel.stop();
    IRawElementProviderSimple* const kept = take();
    FreeLibrary(panel.module);
    if (longer) Sleep(4000);  // than it takes to leave
    HMODULE stays = nullptr;  // and with this it does until its blocks are counted
    if (!kept || !GetModuleHandleExW(0, path, &stays)) {
        Expect(false, L"the DLL stays while an object of its is held");
        return false;  // and the object cannot be touched
    }
    ComPtr<IRawElementProviderSimple> host;
    ComPtr<IRawElementProviderFragment> part;
    ComPtr<IRawElementProviderFragmentRoot> root;
    Expect(SUCCEEDED(kept->get_HostRawElementProvider(&host)) && !host, L"an object that is left over knows of no window");
    Expect(SUCCEEDED(kept->QueryInterface(IID_PPV_ARGS(&part))) && FAILED(part->get_FragmentRoot(&root)) && !root,
           L"an object that is left over gives out no others");
    part.Reset();
    Expect(kept->Release() == 0, L"nobody else has the object that is left over");
    long left = 0;
    for (int i = 0; i < 20 && (left = panel.ownBlocks()) > 0; ++i) Sleep(50);  // it may just be writing to its log
    ownBlocks += left;
    FreeLibrary(stays);
    return true;
}

// Whether a DLL that was let go of has left, or does within a while.
bool Left(const std::wstring& path) {
    for (int i = 0; i < 400; ++i, Sleep(50))
        if (!GetModuleHandleW(path.c_str())) return true;
    g_ownFailure = true;
    return false;
}

LRESULT Ask(HWND window, tbf::Query question, LPARAM extra = 0) {
    return SendMessageW(window, tbf::kQueryMessage, static_cast<WPARAM>(question), extra);
}

void Expect(bool ok, const wchar_t* what) {
    if (ok) return;
    if (++g_wrong > 10) return;
    wprintf(L"  NOT AS ASKED: %s\n", what);
    fflush(stdout);  // what is wrong may also make this slow, so it should be seen at once
}

// Whether nothing is to move: Windows' setting is asked each time, as the DLL does, since it may be
// switched while a run is under way.
bool Still() {
    BOOL moves = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &moves, 0);
    return g_stillRun || !moves;
}

// Just after asking for something that would move (at `asked`): with animation effects off nothing
// may be on its way; with them on something has to be, unless this came too late to see it.
void ExpectMotion(HWND window, ULONGLONG asked, const wchar_t* what) {
    const bool moving = Ask(window, tbf::Query::Moving) == 1;
    Expect(Still() ? !moving : moving || GetTickCount64() - asked > 100, what);
}

// Asks for a folder the way the pin stub does, then waits for the panel to reach that state.
void Toggle(HWND window, bool wantOpen, const wchar_t* appId = kFolderAppId, LONG anchorX = MINLONG) {
    tbf::OpenRequest request = {};
    request.anchorX = anchorX != MINLONG ? anchorX : GetSystemMetrics(SM_CXSCREEN) / 2;
    request.anchorY = GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) + 4000;
    wcscpy_s(request.appId, appId);
    COPYDATASTRUCT data = {tbf::kOpenRequest, sizeof(request), &request};
    SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data));
    for (int i = 0; i < 2000; ++i) {
        if ((Ask(window, tbf::Query::Open) != 0) == wantOpen) return;
        Sleep(i < 1000 ? 0 : 1);
    }
    Expect(false, wantOpen ? L"open" : L"close");
}

// Whether it is signalled before so many seconds of our own running are over. run-leaktests.ps1 pauses this process
// while the computer is crowded, and that time does not count.
bool Comes(HANDLE what, int seconds) {
    for (int i = 0; i < seconds * 20; ++i)
        if (WaitForSingleObject(what, 50) == WAIT_OBJECT_0) return true;
    return false;
}

// No key is held, as far as the panel's thread can tell. It hears of the real keyboard too, where anything can be down
// while someone is at work here: with their Ctrl, Enter would open everything in a folder instead of stepping into it.
void ReleaseKeys(HWND window) {
    const DWORD thread = GetWindowThreadProcessId(window, nullptr);
    BYTE keys[256] = {};
    AttachThreadInput(GetCurrentThreadId(), thread, TRUE);
    SetKeyboardState(keys);
    AttachThreadInput(GetCurrentThreadId(), thread, FALSE);
}

void Click(HWND window, LRESULT at) {
    if (at == -1) return Expect(false, L"nothing to click there");
    ReleaseKeys(window);
    SendMessageW(window, WM_MOUSEMOVE, 0, at);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, at);
    SendMessageW(window, WM_LBUTTONUP, 0, at);
}

void Key(HWND window, WPARAM key) {
    ReleaseKeys(window);
    SendMessageW(window, WM_KEYDOWN, key, 0);
}

// Our own menu, which Ctrl asks for where Windows' list would come.
void OpenMenu(HWND window, LRESULT at) {
    SendMessageW(window, WM_RBUTTONUP, MK_CONTROL, at);
    Expect(Ask(window, tbf::Query::Menu) > 1, L"a menu");
}

// One walk through everything a person can do with the panel, checking it happened.
// Keeps the configuration changing, as editing it does: the panel must read the new one, keep
// the last good one when the file is broken, and give the old one back.
void ChangeConfig(int cycle) {
    static std::string original;
    const std::wstring path = g_data + L"\\config.json";
    if (original.empty()) {
        std::ifstream in(path.c_str(), std::ios::binary);
        original.assign(std::istreambuf_iterator<char>(in), {});
        if (original.empty()) return Expect(false, L"read config.json");
    }
    const int phase = cycle % 120;
    if (phase != 0 && phase != 40 && phase != 80) return;
    std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
    if (phase == 0) out << original;
    if (phase == 40) out << original << std::string(1 + cycle % 7, ' ');  // another size: read again
    if (phase == 80) out << original.substr(0, original.size() / 2);      // broken: the last good one stays
}

// make-testdata.ps1: the root folder has 200 items; item 3 is a folder holding a folder as its
// item 0; item 4 is an empty folder called "Zebra".
void Navigate(HWND window, int cycle) {
    for (int i = 0; i < 6; ++i)
        SendMessageW(window, WM_MOUSEMOVE, 0, Ask(window, tbf::Query::Cell, i));
    SendMessageW(window, WM_MOUSELEAVE, 0, 0);

    for (int i = 0; i < 3; ++i) SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
    Expect(Ask(window, tbf::Query::Scroll) > 0, L"scroll with the wheel");
    Key(window, VK_HOME);
    Expect(Ask(window, tbf::Query::Scroll) == 0, L"back to the top with Home");

    const LRESULT thumb = Ask(window, tbf::Query::Thumb);
    Expect(thumb != -1, L"a scrollbar for 200 items");
    const LPARAM lower = MAKELPARAM(GET_X_LPARAM(thumb), GET_Y_LPARAM(thumb) + 180);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, thumb);
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, lower);
    SendMessageW(window, WM_LBUTTONUP, 0, lower);
    Expect(Ask(window, tbf::Query::Scroll) > 0, L"scroll by dragging the thumb");
    Expect(Ask(window, tbf::Query::Open) == 1, L"letting go of the thumb chooses nothing");
    Key(window, VK_END);
    Key(window, VK_HOME);

    ULONGLONG asked = GetTickCount64();
    Click(window, Ask(window, tbf::Query::Cell, 3));  // into "Sub"
    Expect(Ask(window, tbf::Query::Depth) == 1, L"step into a folder");
    ExpectMotion(window, asked, L"a step into a folder moves unless animations are off");
    Click(window, Ask(window, tbf::Query::Cell, 0));  // into "Deeper"
    Expect(Ask(window, tbf::Query::Depth) == 2, L"step into a folder inside it");
    ReleaseKeys(window);
    OpenMenu(window, Ask(window, tbf::Query::Cell, 0));
    Key(window, VK_ESCAPE);
    asked = GetTickCount64();
    Click(window, Ask(window, tbf::Query::Back));
    Expect(Ask(window, tbf::Query::Depth) == 1, L"back with the button");
    ExpectMotion(window, asked, L"a step back moves unless animations are off");
    Key(window, VK_BACK);
    Expect(Ask(window, tbf::Query::Depth) == 0, L"back with Backspace");

    SendMessageW(window, WM_CHAR, L'z', 0);
    SendMessageW(window, WM_CHAR, L'e', 0);
    Expect(Ask(window, tbf::Query::Kind) == 1 && Ask(window, tbf::Query::Items) == 1 && Ask(window, tbf::Query::Selected) == 0,
           L"type the start of a name");
    Key(window, VK_RETURN);
    Expect(Ask(window, tbf::Query::Depth) == 2 && Ask(window, tbf::Query::Items) == 0, L"open the empty folder");
    Key(window, VK_ESCAPE);
    Expect(Ask(window, tbf::Query::Kind) == 1 && Ask(window, tbf::Query::Items) == 1, L"Esc goes back to what was found");
    Key(window, VK_ESCAPE);
    Expect(Ask(window, tbf::Query::Depth) == 0 && Ask(window, tbf::Query::Open) == 1, L"then to the folder");
    Key(window, VK_RIGHT);
    Key(window, VK_DOWN);
    Key(window, VK_TAB);
    if (cycle % 2) {
        Click(window, Ask(window, tbf::Query::Cell, 1));  // starts nothing: a dry run
        Expect(Ask(window, tbf::Query::Open) == 0, L"choosing an item closes the panel");
    }
}

// make-testdata.ps1 -Program: two entries that start tests\noop.cpp, directly and through a shortcut.
void OpenAndStart(HWND window, int cycle) {
    Toggle(window, true, L"TaskbarFolders.Folder.launch");
    for (int i = 0; i <= (cycle & 1); ++i) Key(window, VK_RIGHT);
    Key(window, VK_RETURN);
    Expect(Ask(window, tbf::Query::Open) == 0, L"choosing an item closes the panel");
    if (g_controlWake) {
        g_controlIndex = cycle & 1;
        SetEvent(g_controlWake);
    }
    Expect(Comes(g_launched, 20), L"the program was started");
}

// Explorer's side of an item's right-click list: asked for (a dry run, so none is shown), then told
// what became of it, as TbfOpen.exe would. Returns false if that closed the panel.
bool RightClick(HWND window, int item, int cycle) {
    // A Shift-click asks for the plain menu and no list, and the panel may see the Shift key of
    // whoever is typing at this machine. So: with Shift up, and again if it went down meanwhile.
    LRESULT token = 0;
    for (bool held = true; held && token <= 0;) {
        while (GetAsyncKeyState(VK_SHIFT) < 0) Sleep(20);
        ReleaseKeys(window);
        SendMessageW(window, WM_RBUTTONUP, 0, Ask(window, tbf::Query::Cell, item));
        token = Ask(window, tbf::Query::List);
        held = GetAsyncKeyState(VK_SHIFT) < 0;
    }
    if (token <= 0 && g_wrong < 10)
        wprintf(L"  no list: open %lld, depth %lld, items %lld, cell %llx\n",
                static_cast<long long>(Ask(window, tbf::Query::Open)),
                static_cast<long long>(Ask(window, tbf::Query::Depth)),
                static_cast<long long>(Ask(window, tbf::Query::Items)),
                static_cast<unsigned long long>(Ask(window, tbf::Query::Cell, item)));
    Expect(token > 0, L"a right-click list is asked for");
    const auto say = [&](tbf::run::Jump what) {
        return SendMessageW(window, tbf::run::kJumpMessage, token, static_cast<LPARAM>(what));
    };
    const tbf::run::Jump ends[] = {tbf::run::Jump::Escaped, tbf::run::Jump::Failed, tbf::run::Jump::Chosen};
    const tbf::run::Jump end = ends[(cycle / 4) % 3];
    if (end != tbf::run::Jump::Failed) Expect(say(tbf::run::Jump::Shown) == 1, L"the list is wanted");
    Expect(say(end) == 1, L"its end is heard");
    Expect(say(end) == 0, L"and only once");
    Expect(Ask(window, tbf::Query::Open) == (end == tbf::run::Jump::Chosen ? 0 : 1), L"a chosen row closes the panel");
    return end != tbf::run::Jump::Chosen;
}

// A closed panel stays up for its closing animation, then a timer hides it and gives everything
// back. This runs what the timer would, now: the same code, without the wait.
void HideNow(HWND window) {
    if (!window) return;
    for (int i = 0; IsWindowVisible(window); ++i) {
        SendMessageW(window, WM_TIMER, tbf::kHideTimer, 0);
        if (!IsWindowVisible(window)) return;
        if (i > 330) return Expect(false, L"the panel hid");
        Sleep(15);  // a mouse button is held, so it put itself off
    }
}

// Shows the windows of a folder's programs: the ones this test made (SourceWindows below).
// make-testdata.ps1: folder "windows", items 0 and 1 stand for them (by identity, and through a
// shortcut that targets.tsv explains), item 2 for a program that is not open.
void OpenAndLook(HWND window, int cycle) {
    if (cycle % 50 == 0) {  // TbfOpen.exe writing the file again: the panel must read it again
        const std::wstring path = g_data + L"\\targets.tsv";
        std::ifstream in(path.c_str(), std::ios::binary);
        const std::string content((std::istreambuf_iterator<char>(in)), {});
        in.close();
        std::ofstream(path.c_str(), std::ios::binary | std::ios::trunc) << content;
    }
    Toggle(window, true, L"TaskbarFolders.Folder.windows");
    const int item = cycle & 1;
    const ULONGLONG shown = GetTickCount64();
    Expect(Ask(window, tbf::Query::Preview, item) == 3, L"the item's windows are shown");
    ExpectMotion(window, shown, L"the pictures fade in unless animations are off");
    if (g_thumbnailsNow) Expect(g_thumbnailsNow() >= 3, L"window pictures registered");
    HWND preview = nullptr;
    for (DWORD process = 0; (preview = FindWindowExW(nullptr, preview, L"TaskbarFolders.Preview", nullptr)) != nullptr;) {
        GetWindowThreadProcessId(preview, &process);
        if (process == GetCurrentProcessId()) break;
    }
    Expect(preview != nullptr, L"a window for the pictures");
    if (preview) {  // over the first card: it is drawn again, with its close button
        SendMessageW(preview, WM_MOUSEMOVE, 0, MAKELPARAM(60, 60));
        SendMessageW(preview, WM_MOUSELEAVE, 0, 0);
    }
    if (cycle % 3 == 0) Expect(Ask(window, tbf::Query::Preview, item ^ 1) == 3, L"another item while one is shown");
    if (cycle % 5 == 0) Expect(Ask(window, tbf::Query::Preview, 2) == 0, L"nothing for a program that is not open");
    if (cycle % 4 == 1 && !RightClick(window, item, cycle)) return;
    Toggle(window, false, L"TaskbarFolders.Folder.windows");  // the same folder again closes it
}

// Runs a slide to its end at once, with the messages its timer would send.
void SlideOver(HWND window) {
    for (int i = 0; i < 100 && Ask(window, tbf::Query::Sliding) == 1; ++i)
        SendMessageW(window, WM_TIMER, tbf::kSlideTimer, 0);
}

void Wheel(HWND window, UINT message, int delta) {
    SendMessageW(window, message, MAKEWPARAM(0, delta), 0);
}

// make-testdata.ps1: folder "paged", four columns by two rows of thirty items, the first a folder.
// Every way there is of getting from one page to another, checking it got there.
void OpenAndFlip(HWND window, int cycle) {
    Toggle(window, true, L"TaskbarFolders.Folder.paged");
    const auto page = [&] { return Ask(window, tbf::Query::Page); };
    // In a language written right to left the pages go on to the left: the second item is left of the first.
    const bool mirrored = GET_X_LPARAM(Ask(window, tbf::Query::Cell, 1)) < GET_X_LPARAM(Ask(window, tbf::Query::Cell, 0));
    const int on = mirrored ? -1 : 1;
    Expect(Ask(window, tbf::Query::Pages) == 4 && page() == 0, L"four pages, starting on the first");

    const ULONGLONG turned = GetTickCount64();
    Wheel(window, WM_MOUSEWHEEL, -WHEEL_DELTA);
    Expect(page() == 1, L"the wheel turns a page");
    ExpectMotion(window, turned, L"a page slides unless animations are off");
    SlideOver(window);
    Expect(Ask(window, tbf::Query::Scroll) > 0, L"and it slides there");

    Click(window, Ask(window, tbf::Query::Dot, 2));
    SlideOver(window);
    Expect(page() == 2, L"a dot goes to its page");

    const LRESULT from = Ask(window, tbf::Query::Cell, 17);
    const LPARAM to = MAKELPARAM(GET_X_LPARAM(from) + 300 * on, GET_Y_LPARAM(from));
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, from);
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, to);
    SendMessageW(window, WM_LBUTTONUP, 0, to);
    SlideOver(window);
    Expect(page() == 1 && Ask(window, tbf::Query::Open) == 1, L"dragging turns back a page and chooses nothing");

    // A swipe as a touchpad sends one: many small steps, and more dying away once the fingers leave.
    for (int i = 0; i < 40; ++i) Wheel(window, WM_MOUSEHWHEEL, on * (i < 20 ? 40 : (i < 30 ? 10 : 3)));
    SendMessageW(window, WM_TIMER, tbf::kSnapTimer, 0);
    SlideOver(window);
    Expect(page() == 2, L"a sideways swipe turns one page, however long it goes on");
    Wheel(window, WM_MOUSEHWHEEL, -WHEEL_DELTA * on);  // one notch of a tilting wheel
    SendMessageW(window, WM_TIMER, tbf::kSnapTimer, 0);
    SlideOver(window);
    Expect(page() == 1, L"a sideways notch turns a page");
    Wheel(window, WM_MOUSEWHEEL, -WHEEL_DELTA);
    SlideOver(window);

    Key(window, VK_HOME);
    for (int i = 0; i < 9; ++i) Key(window, mirrored ? VK_LEFT : VK_RIGHT);
    SlideOver(window);
    Expect(page() == 1, L"the arrows cross from one page to the next");
    Key(window, VK_NEXT);
    SlideOver(window);
    Expect(page() == 2, L"Page Down is a page");

    Key(window, VK_HOME);
    SlideOver(window);
    Click(window, Ask(window, tbf::Query::Cell, 0));
    Expect(Ask(window, tbf::Query::Depth) == 1 && Ask(window, tbf::Query::Pages) > 1, L"the folder inside is paged too");
    Wheel(window, WM_MOUSEWHEEL, -WHEEL_DELTA);
    SlideOver(window);
    Key(window, VK_BACK);
    Expect(Ask(window, tbf::Query::Depth) == 0 && page() == 0, L"back where we were");

    if (cycle % 2) Wheel(window, WM_MOUSEWHEEL, -WHEEL_DELTA);  // and closed in mid-slide
    Toggle(window, false, L"TaskbarFolders.Folder.paged");
    Expect(Ask(window, tbf::Query::Sliding) == 0, L"nothing slides once closed");
    if (cycle % 41 == 1) {  // a timer left running would draw on with nobody looking
        HideNow(window);
        const LRESULT drawn = Ask(window, tbf::Query::Paints);
        for (const ULONGLONG since = GetTickCount64(); GetTickCount64() - since < 60;) {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
            Sleep(5);
        }
        Expect(Ask(window, tbf::Query::Paints) == drawn, L"and nothing is drawn");
    }
}

// make-testdata.ps1: folder "pinned" claims the first test pin's identity, so that where that is on
// the taskbar the pin asked for takes the place of one.
constexpr wchar_t kPinnedAppId[] = L"TaskbarFolders.SpikeTest";
// And one of the identities a folder's pin takes as its name or picture changes.
constexpr wchar_t kLaterAppId[] = L"TaskbarFolders.Folder.pinned.0badc0de";
std::wstring g_pinShortcut, g_oldShortcut, g_strangeShortcut, g_otherShortcut, g_laterShortcut, g_neighbourShortcut, g_runShortcut, g_linkedShortcut;

// Its arguments are those a folder's pin has, unless other ones are given.
bool MakeShortcut(const std::wstring& path, const std::wstring& target, const wchar_t* appId,
                  const wchar_t* arguments = nullptr) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPropertyStore> properties;
    ComPtr<IPersistFile> file;
    PROPVARIANT value;
    const std::wstring line = arguments ? std::wstring(arguments) : L"--appid " + std::wstring(appId);
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link->SetPath(target.c_str())) || FAILED(link->SetArguments(line.c_str())) ||
        FAILED(link.As(&properties)) || FAILED(link.As(&file)) ||
        FAILED(InitPropVariantFromString(appId, &value)))
        return false;
    const bool named = SUCCEEDED(properties->SetValue(PKEY_AppUserModel_ID, value)) && SUCCEEDED(properties->Commit());
    PropVariantClear(&value);
    return named && SUCCEEDED(file->Save(path.c_str(), TRUE));
}

void AskForPin(HWND window, const wchar_t* appId, const std::wstring& shortcut, const std::wstring& replaces = L"") {
    tbf::PinRequest request = {};
    wcscpy_s(request.appId, appId);
    wcscpy_s(request.shortcut, shortcut.c_str());
    wcscpy_s(request.replaces, replaces.c_str());
    COPYDATASTRUCT data = {tbf::kPinRequest, sizeof(request), &request};
    Expect(SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) != 0, L"a pin request is taken");
}

// What has come of the pin asked for that folder last, once it is decided.
tbf::PinOutcome OutcomeOf(HWND window, const wchar_t* appId) {
    for (int i = 0; i < 4000; ++i) {
        const auto outcome = static_cast<tbf::PinOutcome>(static_cast<ULONGLONG>(SendMessageW(window, tbf::kPinOutcome, 0, tbf::NumberOf(appId))) >> 32);
        if (outcome != tbf::PinOutcome::Waiting) return outcome;
        Sleep(1);  // the panel answers first and does it after
    }
    return tbf::PinOutcome::Waiting;
}

// Pins that are made: a new one, one in the place of an old one, one under a later identity, and one whose shortcut names
// our program by another path. Pins that are not, each for the reason it is told: for a shortcut that is not ours, for our
// program doing something else, in the place of another program's pin or another folder's, for a folder there is not.
// Now and then the folders are held by another program at first, as one against viruses does: that pin is made a little later.
void AskForPins(HWND window) {
    using Outcome = tbf::PinOutcome;
    static int round = 0;
    const struct {
        const wchar_t* appId;
        const std::wstring &shortcut, replaces;
        Outcome outcome;
    } asked[] = {{kPinnedAppId, g_pinShortcut, L"", Outcome::Done},
                 {kPinnedAppId, g_pinShortcut, g_oldShortcut, Outcome::Done},
                 {kPinnedAppId, g_linkedShortcut, L"", Outcome::Done},
                 {kPinnedAppId, g_strangeShortcut, L"", Outcome::OtherProgram},
                 {kPinnedAppId, g_runShortcut, L"", Outcome::OtherArguments},
                 {kPinnedAppId, g_laterShortcut, L"", Outcome::OtherIdentity},
                 {kPinnedAppId, g_pinShortcut, g_otherShortcut, Outcome::NotItsPin},
                 {kPinnedAppId, g_pinShortcut, g_neighbourShortcut, Outcome::NotItsPin},
                 {L"TaskbarFolders.Folder.nothing", g_pinShortcut, L"", Outcome::NoFolder},
                 {kLaterAppId, g_laterShortcut, g_pinShortcut, Outcome::Done}};
    const LRESULT before = Ask(window, tbf::Query::Pins);
    for (const auto& pin : asked) {
        AskForPin(window, pin.appId, pin.shortcut, pin.replaces);
        const Outcome outcome = OutcomeOf(window, pin.appId);
        wchar_t what[96];
        swprintf_s(what, L"pin %d comes out as %lu, not %lu", static_cast<int>(&pin - asked), static_cast<DWORD>(pin.outcome),
                   static_cast<DWORD>(outcome));
        Expect(outcome == pin.outcome, what);
    }
    int made = 4;
    if (round++ % 20 == 0) {
        {
            const tbf::Handle held(CreateFileW((g_data + L"\\config.json").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
            Expect(static_cast<bool>(held), L"the folders are held");
            AskForPin(window, kPinnedAppId, g_pinShortcut);
            Sleep(60);
        }
        Expect(OutcomeOf(window, kPinnedAppId) == Outcome::Done, L"a pin is made once the folders are let go");
        ++made;
    }
    const LRESULT now = Ask(window, tbf::Query::Pins);
    Expect(LOWORD(now) == LOWORD(before) + made && HIWORD(now) == HIWORD(before) + 6, L"as many pins are made and turned down");
}

// The panel stays put and its callout goes after the button, to the panel's edge and no further;
// what is heard during a step into a folder is shown once the step is over. The reports are the ones
// TbfOpen.exe would make, here told of a button that wanders.
void OpenAndFollow(HWND window, int cycle) {
    // The monitor the panel takes a button below the screens to be on, and a button in its middle:
    // a report from another monitor is not followed.
    const LONG top = GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) + 4000;
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint({GetSystemMetrics(SM_CXSCREEN) / 2, top}, MONITOR_DEFAULTTONEAREST), &monitor);
    const LONG anchorX = (monitor.rcMonitor.left + monitor.rcMonitor.right) / 2;
    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(MonitorFromPoint({anchorX, monitor.rcMonitor.bottom - 1}, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    const LONG middle = top + MulDiv(24, dpiY, 96);  // of a button 48 tall
    // Counted before opening: on a busy machine the panel's own timer can beat the one sent below.
    const LRESULT watchers = Ask(window, tbf::Query::Follows);
    Toggle(window, true, kFolderAppId, anchorX);
    const WPARAM token = static_cast<WPARAM>(Ask(window, tbf::Query::Follow));
    const auto say = [&](LONG x) {
        return SendMessageW(window, tbf::run::kFollowMessage, token, MAKELPARAM(x, middle));
    };
    const auto callout = [&] { return static_cast<int>(LOWORD(Ask(window, tbf::Query::Callout))); };
    const auto width = [&] { return static_cast<int>(HIWORD(Ask(window, tbf::Query::Callout))); };
    const auto about = [](int a, int b) { return abs(a - b) <= 1; };  // half pixels, on a scaled monitor
    SendMessageW(window, WM_TIMER, tbf::kFollowTimer, 0);  // starts the watching: dry, in this test
    SendMessageW(window, WM_TIMER, tbf::kFollowTimer, 0);
    Expect(Ask(window, tbf::Query::Follows) == watchers + 1, L"one watcher is started to an opening");

    Expect(say(anchorX + 40) == 1, L"a report is taken while the folder is shown");
    const int home = callout();
    say(anchorX + 70);
    Expect(about(callout(), home + 30), L"the callout goes after the button");
    say(monitor.rcMonitor.left + 1);
    const int least = callout();
    say(monitor.rcMonitor.left + 40);
    Expect(least > 0 && least < home && about(callout(), least), L"and stops at the panel's edge");
    say(monitor.rcMonitor.right - 2);
    Expect(about(callout(), width() - least), L"at either edge");
    say(anchorX + 40);
    Expect(about(callout(), home), L"and comes back with it");
    say(tbf::run::kNowhere);
    Expect(about(callout(), home), L"a button that cannot be seen leaves it where it was");
    Expect(SendMessageW(window, tbf::run::kFollowMessage, token - 1, MAKELPARAM(anchorX, top)) == 0 &&
               about(callout(), home),
           L"a report meant for an earlier opening is turned away");

    say(anchorX + 80);
    const int off = callout() - width() / 2;
    Click(window, Ask(window, tbf::Query::Cell, 3));  // into "Sub"
    SendMessageW(window, WM_TIMER, tbf::kSettleTimer, 0);
    Expect(about(callout() - width() / 2, off), L"a folder stepped into later opens where the panel is");
    Key(window, VK_BACK);
    SendMessageW(window, WM_TIMER, tbf::kSettleTimer, 0);
    say(anchorX + 40);

    Click(window, Ask(window, tbf::Query::Cell, 3));
    say(monitor.rcMonitor.left + 1);
    SendMessageW(window, WM_TIMER, tbf::kSettleTimer, 0);
    Expect(about(callout(), least), L"what was said during a step is shown after it");
    Key(window, VK_BACK);
    SendMessageW(window, WM_TIMER, tbf::kSettleTimer, 0);
    Expect(about(callout(), least), L"and the folder behind points the same way");
    if (cycle % 2) say(anchorX + 40);
    Toggle(window, false, kFolderAppId, anchorX);
    Expect(say(anchorX) == 0, L"a report after closing is turned away");
}

bool AskFromDock(HWND window, const tbf::DockRequest& request) {
    COPYDATASTRUCT data = {tbf::kDockRequest, sizeof(request), const_cast<tbf::DockRequest*>(&request)};
    return SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) != 0;
}

void AwaitOpen(HWND window, bool open, const wchar_t* what) {
    for (int i = 0; i < 2000; ++i) {
        if ((Ask(window, tbf::Query::Open) != 0) == open) return;
        Sleep(i < 1000 ? 0 : 1);
    }
    Expect(false, what);
}

// Opened from the Dock: on any side of the screen, in its colours, which are others every time, and with a window
// that stands in for the folder. TbfLoader.exe has that; here it is this thread's. It goes in every way there is.
void OpenAndDock(HWND window, int cycle) {
    static const ATOM type = [] {
        WNDCLASSEXW about = {sizeof(about)};
        about.lpfnWndProc = [](HWND at, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
            if (message == tbf::kStandInOver) return DestroyWindow(at), 0;
            return DefWindowProcW(at, message, wParam, lParam);
        };
        about.hInstance = GetModuleHandleW(nullptr);
        about.lpszClassName = tbf::kStandInClass;
        return RegisterClassExW(&about);
    }();
    Expect(type != 0, L"a class for the window that stands in");
    const LONG x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const LONG right = x + GetSystemMetrics(SM_CXVIRTUALSCREEN), bottom = y + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    const LONG middle = GetSystemMetrics(SM_CXSCREEN) / 2, centre = GetSystemMetrics(SM_CYSCREEN) / 2;
    const RECT places[] = {{middle, bottom + 4000, middle + 44, bottom + 4048}, {middle, y - 4048, middle + 44, y - 4000},
                           {x - 4048, centre, x - 4000, centre + 44}, {right + 4000, centre, right + 4048, centre + 44}};
    tbf::DockRequest request = {};
    request.side = cycle & 3;
    request.icon = places[request.side];
    request.token = cycle + 100000;
    request.light = cycle & 1;
    request.body = request.light ? 0xF5F5F7 : 0x1C1C1E + (cycle & 7);
    request.ink = request.light ? 0x1A1A1A : 0xFFFFFF;
    request.accent = cycle % 3 ? tbf::kNoColour : 0x29F7FF;
    wcscpy_s(request.appId, kFolderAppId);

    tbf::DockRequest wrong = request;
    wrong.token = 0;
    Expect(!AskFromDock(window, wrong), L"a request without a token is turned down");
    wrong = request;
    wrong.side = 4;
    Expect(!AskFromDock(window, wrong), L"and one for a side there is not");
    wrong = request;
    wrong.icon.right = wrong.icon.left;
    Expect(!AskFromDock(window, wrong), L"and one for no icon");

    const auto standIn = [] {
        return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, tbf::kStandInClass, L"stand-in", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    };
    const auto offer = [window](HWND who, DWORD token) {
        return SendMessageW(window, tbf::kStandInMessage, reinterpret_cast<WPARAM>(who), token);
    };
    const auto gone = [](HWND who) {  // told to go, by a message that is posted
        for (int i = 0; i < 1000 && IsWindow(who); ++i) {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
            if (IsWindow(who)) Sleep(1);
        }
        return !IsWindow(who);
    };
    const HWND stranger = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    const HWND first = standIn(), second = standIn();
    Expect(offer(first, request.token) == 0, L"a window is not taken before the folder is open");
    Expect(AskFromDock(window, request), L"a request from the Dock is taken");
    AwaitOpen(window, true, L"open from the Dock");
    Expect(offer(first, request.token + 1) == 0 && offer(stranger, request.token) == 0, L"nor for another opening, nor any window");
    Expect(offer(first, request.token) == 1 && GetWindow(window, GW_OWNER) == first, L"then it is, and the panel is its");
    Expect(offer(second, request.token) == 0, L"one is enough");
    DestroyWindow(stranger);
    switch (cycle % 5) {
        case 0:  // the icon pressed again
            offer(nullptr, request.token + 1);
            Expect(Ask(window, tbf::Query::Open) == 1, L"a press meant for an earlier opening does nothing");
            offer(nullptr, request.token);
            break;
        case 1:  // the shortcut started again, as a middle click does
            ++request.token;
            AskFromDock(window, request);
            break;
        case 2:  // its process ended
            DestroyWindow(first);
            Expect(IsWindow(window) && Ask(window, tbf::Query::Open) == 1, L"the panel outlives the window it was given to");
            SendMessageW(window, WM_CLOSE, 0, 0);
            break;
        case 3:  // another folder's icon: it takes the place of this one
            ++request.token;
            wcscpy_s(request.appId, L"TaskbarFolders.Folder.windows");
            AskFromDock(window, request);
            Expect(gone(first), L"the window of the folder before goes");
            AwaitOpen(window, true, L"another folder opens instead");
            for (int i = 0; i < 1000 && !offer(second, request.token); ++i) Sleep(1);
            Expect(GetWindow(window, GW_OWNER) == second, L"and has its own");
            offer(nullptr, request.token);
            break;
        default: SendMessageW(window, WM_CLOSE, 0, 0);
    }
    AwaitOpen(window, false, L"closed");
    Expect(gone(first), L"the window that stood in is told to go");
    if (cycle % 5 == 3) Expect(gone(second), L"the other too");
    if (IsWindow(second)) DestroyWindow(second);
}

// The panel's own menu or pictures of windows, while they are shown.
HWND Shown(const wchar_t* type) {
    for (HWND found = nullptr; (found = FindWindowExW(nullptr, found, type, nullptr)) != nullptr;) {
        DWORD process = 0;
        GetWindowThreadProcessId(found, &process);
        if (process == GetCurrentProcessId() && IsWindowVisible(found)) return found;
    }
    return nullptr;
}

// The same folder from the Dock of RustyFiles and from Windows' taskbar by turns: each has its own look, menu and
// pictures of windows, and nothing of one is left when it opens from the other.
void OpenBothWays(HWND window, int cycle) {
    using namespace tbf::panel;
    static const wchar_t kWindows[] = L"TaskbarFolders.Folder.windows";
    const auto has = [&](int command) {
        for (LRESULT i = 1; i <= Ask(window, tbf::Query::Menu); ++i)
            if (Ask(window, tbf::Query::Menu, i) == command) return true;
        return false;
    };
    const auto pick = [&](int command) {  // with the arrows, from the top
        Key(window, VK_HOME);
        for (LRESULT i = 1; i <= Ask(window, tbf::Query::Menu); ++i) {
            const LRESULT row = Ask(window, tbf::Query::Menu, i);
            if (row == command) return Key(window, VK_RETURN);
            if (row > 0) Key(window, VK_DOWN);
        }
        Expect(false, L"a row to pick");
    };
    const auto pictures = [&](int item) {
        Expect(Ask(window, tbf::Query::Preview, item) == 3, L"the item's windows are shown");
        RECT area = {};
        const HWND preview = Shown(L"TaskbarFolders.Preview");
        Expect(preview && GetWindowRect(preview, &area), L"a window for the pictures");
        return SIZE{area.right - area.left, area.bottom - area.top};
    };
    const auto point = [&] {  // the pointer over its rows, which picks them
        const HWND menu = Shown(L"TaskbarFolders.Menu");
        Expect(menu != nullptr, L"a window for the menu");
        RECT area = {};
        GetClientRect(menu, &area);
        for (int y = area.bottom / 6; y < area.bottom; y += area.bottom / 6) SendMessageW(menu, WM_MOUSEMOVE, 0, MAKELPARAM(area.right / 2, y));
        SendMessageW(menu, WM_MOUSELEAVE, 0, 0);
    };
    const int item = cycle & 1;
    static SIZE ours, theirs;
    static LRESULT rows[2];  // the second item is a file, which has more to it

    const auto fromTaskbar = [&] {
        Toggle(window, true, kWindows);
        const SIZE size = pictures(item);
        if (!ours.cx) ours = size;
        Expect(size.cx == ours.cx && size.cy == ours.cy, L"from the taskbar: our pictures of windows");
        OpenMenu(window, Ask(window, tbf::Query::Cell, item));
        Expect(!Shown(L"TaskbarFolders.Preview"), L"the menu comes in place of the pictures");
        if (!rows[item]) rows[item] = Ask(window, tbf::Query::Menu);
        Expect(Ask(window, tbf::Query::Menu) == rows[item] && has(kMenuShow) == (item == 1) && has(kMenuOpen) && has(kMenuRename) && has(kMenuEdit), L"our menu");
        Expect(!has(kMenuProperties) && !has(kMenuClose) && !has(kMenuEnd), L"with nothing of the Dock's in it");
    };
    fromTaskbar();
    switch (cycle % 4) {
        case 0:
            point();
            pick(kMenuEdit);
            AwaitOpen(window, false, L"editing closes the panel");
            break;
        case 1:
            pick(kMenuRename);
            for (int i = 0; i < 2000 && Ask(window, tbf::Query::Renaming) != item; ++i) Sleep(i < 1000 ? 0 : 1);
            Expect(Ask(window, tbf::Query::Renaming) == item, L"renaming from the menu");
            Key(window, VK_ESCAPE);
            Toggle(window, false, kWindows);
            break;
        case 2:
            OpenMenu(window, Ask(window, tbf::Query::Cell, 2));  // another in its place
            Toggle(window, false, kWindows);                     // and the panel closes with the menu up
            break;
        default:
            Key(window, VK_ESCAPE);
            Expect(SendMessageW(window, WM_RBUTTONUP, 0, Ask(window, tbf::Query::Cell, item)) == 0 && Ask(window, tbf::Query::List) > 0 &&
                       !Ask(window, tbf::Query::Menu),
                   L"without Ctrl, Windows' own list is asked for");
            Toggle(window, false, kWindows);
    }
    Expect(!Shown(L"TaskbarFolders.Menu") && !Ask(window, tbf::Query::Menu), L"no menu is left");

    tbf::DockRequest request = {};
    const LONG bottom = GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN), middle = GetSystemMetrics(SM_CXSCREEN) / 2;
    request.icon = {middle, bottom + 4000, middle + 44, bottom + 4048};
    request.token = cycle + 100000;
    request.body = 0x1C1C1E;
    request.ink = 0xFFFFFF;
    request.accent = tbf::kNoColour;
    request.cards = 100;
    wcscpy_s(request.appId, kWindows);
    Expect(AskFromDock(window, request), L"a request from the Dock is taken");
    AwaitOpen(window, true, L"open from the Dock");
    const SIZE size = pictures(item);
    if (!theirs.cx) theirs = size;
    Expect(size.cx == theirs.cx && size.cy == theirs.cy && (size.cx != ours.cx || size.cy != ours.cy), L"from the Dock: its cards");
    SendMessageW(window, WM_RBUTTONUP, 0, Ask(window, tbf::Query::Cell, item));
    Expect(!Ask(window, tbf::Query::List) && has(kMenuOpen) && has(kMenuClose) && has(kMenuEnd) && has(kMenuRename), L"the menu of the Dock, not Windows' list");

    const auto tell = [&](DWORD token, const std::wstring& text) {
        std::string bytes(reinterpret_cast<const char*>(&token), sizeof(token));
        bytes.append(reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t));
        COPYDATASTRUCT data = {tbf::kEntriesFound, static_cast<DWORD>(bytes.size()), bytes.data()};
        return SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data));
    };
    const DWORD token = static_cast<DWORD>(Ask(window, tbf::Query::Menu, -1));
    const LRESULT before = Ask(window, tbf::Query::Menu);
    std::wstring text = L"Tasks\nNew window\t\tC:\\a program.exe\t--new\t\nNo target\t\t\t\t\nRecent";
    for (int i = 0; i < 3 + cycle % 5; ++i) text += L"\nFile " + std::to_wstring(i) + L"\t" + g_data + L"\\icons\\test3.png\tC:\\a program.exe\t\"C:\\a.txt\"\t";
    Expect(tell(token + 1, text) == 0 && Ask(window, tbf::Query::Menu) == before, L"entries for another menu are turned away");
    Expect(tell(token, text) == 1 && Ask(window, tbf::Query::Menu) == before + 2 + 1 + 1 + 3 + cycle % 5 + 1, L"a program's own list is shown above");
    Expect(tell(token, L"") == 1 && Ask(window, tbf::Query::Menu) == before && tell(token, text) == 1, L"and can be told anew");
    point();
    switch (cycle % 5) {
        case 0: pick(kMenuEntries + 1); break;
        case 1: pick(kMenuEnd); break;  // a dry run: nothing is ended
        case 2: Key(window, VK_END), Key(window, VK_UP), Key(window, VK_ESCAPE), SendMessageW(window, WM_CLOSE, 0, 0); break;
        case 3: pick(kMenuEntries); break;
        default: SendMessageW(window, WM_CLOSE, 0, 0);  // with the menu up
    }
    AwaitOpen(window, false, L"closed");
    Expect(tell(token, text) == 0, L"entries that come too late are turned away");

    if (cycle % 3 == 0) {
        fromTaskbar();
        Toggle(window, false, kWindows);
    }
}

// With the Ctrl key held, and no other.
void WithControl(HWND window, WPARAM key) {
    const DWORD thread = GetWindowThreadProcessId(window, nullptr);
    BYTE keys[256] = {};
    AttachThreadInput(GetCurrentThreadId(), thread, TRUE);
    keys[VK_CONTROL] = 0x80;
    SetKeyboardState(keys);
    SendMessageW(window, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(window, WM_KEYDOWN, key, 0);
    keys[VK_CONTROL] = 0;
    SetKeyboardState(keys);
    SendMessageW(window, WM_KEYUP, VK_CONTROL, 0);
    AttachThreadInput(GetCurrentThreadId(), thread, FALSE);
}

void Type(HWND window, const wchar_t* text) {
    for (; *text; ++text) SendMessageW(window, WM_CHAR, *text, 0);
}

LPARAM Beside(LRESULT cell, int by) {
    return MAKELPARAM(GET_X_LPARAM(cell) + by, GET_Y_LPARAM(cell));
}

// Everything that changes, finds or starts things from the panel. What is moved goes back and forth, what is
// renamed has two names, and what is removed is put back, so that the folder stays as large as it was.
void OpenAndWork(HWND window, int cycle) {
    const auto depth = [&] { return Ask(window, tbf::Query::Depth); };
    const auto kind = [&] { return Ask(window, tbf::Query::Kind); };
    const auto part = [&](int which) { return Ask(window, tbf::Query::Part, which); };
    constexpr int kSearch = 2, kAction = 3, kCheck = 4, kOpen = 5, kCancel = 6, kSettings = 7;  // shell\draw.h, Part
    // A folder of eight, the fifth a folder: all of it is drawn anew some sixty times in an opening, and the
    // rows that run beside this one wait for the same compositor.
    constexpr wchar_t kEight[] = L"TaskbarFolders.Folder.eight";
    constexpr int kInner = 4;
    // By turns as a click on its pin opens it, and as "Open everything in it" in the pin's own list does.
    if (cycle % 2) SendMessageW(window, tbf::kAskAll, 0, tbf::NumberOf(kEight));
    Toggle(window, true, kEight);
    if (cycle % 2) {
        Expect(kind() == 2, L"from the pin's own list it opens with the question");
        Click(window, part(kCancel));
        Expect(kind() == 0 && depth() == 0 && Ask(window, tbf::Query::Open) == 1, L"and turned down, the folder is there");
    }

    Type(window, L"mo");
    const LRESULT found = Ask(window, tbf::Query::Items);
    Expect(kind() == 1 && found == 7, L"typing finds things in the folder, at any depth");
    Type(window, L"tion");
    Expect(Ask(window, tbf::Query::Items) > 0 && Ask(window, tbf::Query::Items) < found, L"more letters find fewer");
    for (int i = 0; i < 4; ++i) SendMessageW(window, WM_CHAR, 8, 0);
    Expect(Ask(window, tbf::Query::Items) == found, L"and taking them away finds the first again");
    Key(window, VK_RIGHT);
    Expect(Ask(window, tbf::Query::Selected) == 1, L"the arrows go through what was found");
    Type(window, L"qqq");
    Expect(kind() == 1 && Ask(window, tbf::Query::Items) == 0, L"or nothing is");
    Key(window, VK_ESCAPE);
    Expect(depth() == 0 && Ask(window, tbf::Query::Items) == 8, L"Esc ends the search");
    Type(window, L"sub");
    Key(window, VK_RETURN);
    Expect(depth() == 2 && kind() == 0, L"into a folder that was found");
    Key(window, VK_BACK);
    SendMessageW(window, WM_CHAR, 8, 0);  // the letter that comes with the key
    Expect(kind() == 1 && Ask(window, tbf::Query::Selected) == 0, L"Backspace goes back to what was found, and leaves it");
    Key(window, VK_ESCAPE);
    Click(window, part(kSearch));
    Expect(kind() == 1 && Ask(window, tbf::Query::Items) == 0, L"the button starts one too");
    SendMessageW(window, WM_CHAR, 8, 0);
    Expect(depth() == 0, L"with nothing typed, Backspace ends it");

    // Moving things over it would put them in, so what is moved stays clear of its middle.
    SendMessageW(window, WM_MBUTTONUP, 0, Ask(window, tbf::Query::Cell, kInner));
    Expect(kind() == 2, L"a question before everything is opened");
    Click(window, part(kCheck));
    Click(window, part(kCancel));
    Expect(depth() == 0 && Ask(window, tbf::Query::Open) == 1, L"which can be turned down");

    const LRESULT from = Ask(window, tbf::Query::Cell, cycle % 2 ? 7 : 5), to = Ask(window, tbf::Query::Cell, cycle % 2 ? 5 : 7);
    const int side = cycle % 2 ? -40 : 40;
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON | MK_CONTROL, from);
    for (int i = 1; i <= 4; ++i) SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(GET_X_LPARAM(from) + (GET_X_LPARAM(to) + side - GET_X_LPARAM(from)) * i / 4, GET_Y_LPARAM(from) + (GET_Y_LPARAM(to) - GET_Y_LPARAM(from)) * i / 4));
    Expect(Ask(window, tbf::Query::Lifted) == (cycle % 2 ? 7 : 5), L"with Ctrl an item is moved");
    SendMessageW(window, WM_LBUTTONUP, 0, Beside(to, side));
    Expect(Ask(window, tbf::Query::Lifted) == -1 && Ask(window, tbf::Query::Selected) == (cycle % 2 ? 5 : 7), L"to where it is let go");
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON | MK_CONTROL, from);
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, Beside(from, 60));
    Key(window, VK_ESCAPE);
    Expect(Ask(window, tbf::Query::Lifted) == -1 && Ask(window, tbf::Query::Open) == 1, L"Esc leaves it where it was");
    SendMessageW(window, WM_LBUTTONUP, 0, Beside(from, 60));
    Expect(Ask(window, tbf::Query::Open) == 1, L"and letting go then opens nothing");

    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON | MK_CONTROL, from);
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, Beside(from, 60));
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, Beside(from, -3000));
    SendMessageW(window, WM_LBUTTONUP, 0, Beside(from, -3000));
    Expect(Ask(window, tbf::Query::Items) == 7 && Ask(window, tbf::Query::Open) == 1, L"dragged out it is removed");
    WithControl(window, 'Z');
    Expect(Ask(window, tbf::Query::Items) == 8, L"and Ctrl+Z puts it back");

    Key(window, VK_HOME);
    WithControl(window, VK_RIGHT);
    Expect(Ask(window, tbf::Query::Selected) == 1, L"with Ctrl the arrows move it");
    WithControl(window, VK_LEFT);
    Expect(Ask(window, tbf::Query::Selected) == 0, L"and back");
    Key(window, VK_F2);
    Expect(Ask(window, tbf::Query::Renaming) == 0, L"F2 renames");
    Type(window, cycle % 2 ? L"An \x0627\x0633\x0645" : L"A name");
    Key(window, VK_LEFT);
    Key(window, VK_DELETE);
    Key(window, VK_RETURN);
    Expect(Ask(window, tbf::Query::Renaming) == -1 && Ask(window, tbf::Query::Items) == 8, L"Enter keeps the name");
    Key(window, VK_F2);
    Type(window, L"not this");
    Key(window, VK_ESCAPE);
    Expect(Ask(window, tbf::Query::Renaming) == -1 && Ask(window, tbf::Query::Open) == 1, L"Esc does not");
    WithControl(window, VK_DELETE);
    Expect(Ask(window, tbf::Query::Items) == 7 && part(kAction) != -1, L"removed, and it can be undone");
    if (cycle % 3) Click(window, part(kAction));
    else WithControl(window, 'Z');
    Expect(Ask(window, tbf::Query::Items) == 8 && part(kAction) == -1, L"put back");
    OpenMenu(window, Ask(window, tbf::Query::Cell, 0));
    Key(window, VK_DOWN);
    Key(window, VK_UP);
    Key(window, VK_ESCAPE);
    Expect(!Ask(window, tbf::Query::Menu) && Ask(window, tbf::Query::Open) == 1, L"Esc puts away the menu and nothing else");

    if (cycle % 2) {
        SendMessageW(window, WM_MBUTTONUP, 0, Ask(window, tbf::Query::Cell, kInner));
        SendMessageW(window, WM_KEYDOWN, VK_RETURN, 1 << 30);  // still held down from before
        Expect(kind() == 2, L"a key held down does not answer");
        if (cycle % 4 == 1) Click(window, part(kOpen));
        else Key(window, VK_RETURN);
        Expect(Ask(window, tbf::Query::Open) == 0, L"everything opened, and the panel closes");
    } else {
        Click(window, part(kSettings));  // a dry run: nothing is started
        Expect(Ask(window, tbf::Query::Open) == 0, L"the cog goes to the settings, and the panel closes");
    }
}

// make-testdata.ps1: folder "ordered", always four by two and filled from the bottom left up, with fourteen items. The first
// is a folder that has the same, the second one of seven by four that is filled down the columns from the right, every other
// one back up, and the third as large as the screen allows.
void OpenInOrder(HWND window, int cycle) {
    constexpr wchar_t kOrdered[] = L"TaskbarFolders.Folder.ordered";
    Toggle(window, true, kOrdered);
    const auto seen = [&](int item) { return Ask(window, tbf::Query::Cell, item) != -1; };
    const auto x = [&](int item) { return GET_X_LPARAM(Ask(window, tbf::Query::Cell, item)); };
    const auto y = [&](int item) { return GET_Y_LPARAM(Ask(window, tbf::Query::Cell, item)); };
    const auto scroll = [&] { return Ask(window, tbf::Query::Scroll); };
    const auto selected = [&] { return Ask(window, tbf::Query::Selected); };
    const auto press = [&](WPARAM key, int item, const wchar_t* what) {
        Key(window, key);
        Expect(selected() == item, what);
    };
    const LRESULT most = Ask(window, tbf::Query::MaxScroll);
    Expect(Ask(window, tbf::Query::Items) == 14 && scroll() == 0 && most > 0 && seen(0) && seen(7) && !seen(8), L"it opens where the first item is");
    Expect(x(1) > x(0) && y(1) == y(0) && x(4) == x(0) && y(4) < y(0), L"to the right, and then up");
    const LRESULT thumb = Ask(window, tbf::Query::Thumb);
    Wheel(window, WM_MOUSEWHEEL, -WHEEL_DELTA);
    Expect(scroll() == 0, L"below the first there is nothing");
    Wheel(window, WM_MOUSEWHEEL, WHEEL_DELTA);
    Expect(scroll() > 0 && seen(8) && !seen(0) && GET_Y_LPARAM(Ask(window, tbf::Query::Thumb)) < GET_Y_LPARAM(thumb), L"the wheel goes up to the others");
    Wheel(window, WM_MOUSEWHEEL, -WHEEL_DELTA);
    Expect(scroll() == 0 && Ask(window, tbf::Query::Thumb) == thumb, L"and down again");
    const LPARAM above = MAKELPARAM(GET_X_LPARAM(thumb), GET_Y_LPARAM(thumb) - 2000);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, thumb);
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, above);
    SendMessageW(window, WM_LBUTTONUP, 0, above);
    Expect(scroll() == most && seen(13) && y(13) < y(8), L"the scrollbar goes to the last");
    Click(window, MAKELPARAM(x(13) + (x(13) - x(12)), y(13)));
    Expect(Ask(window, tbf::Query::Open) == 1 && Ask(window, tbf::Query::Depth) == 0, L"an empty place is nothing to click");

    press(VK_HOME, 0, L"Home is the first, wherever that is");
    Expect(scroll() == 0, L"and it is in view");
    press(VK_UP, 4, L"up to the next row");
    press(VK_UP, 8, L"and the one after");
    Expect(scroll() > 0 && seen(8), L"which comes into view");
    press(VK_RIGHT, 9, L"to the right");
    press(VK_DOWN, 5, L"down");
    press(VK_LEFT, 4, L"to the left");
    press(VK_PRIOR, 12, L"Page Up is a page up");
    press(VK_NEXT, 4, L"and Page Down one down");
    press(VK_END, 13, L"End is the last");
    press(VK_UP, 13, L"with nothing above it");

    // Moved by keys, by hand to an empty place, which is the end, and back in front of another.
    press(VK_HOME, 0, L"the first again");
    press(VK_RIGHT, 1, L"and the second");
    WithControl(window, VK_UP);
    Expect(selected() == 5, L"with Ctrl it is moved up");
    WithControl(window, VK_DOWN);
    Expect(selected() == 1, L"and down");
    Key(window, VK_END);
    const auto move = [&](int item, LPARAM to) {
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON | MK_CONTROL, Ask(window, tbf::Query::Cell, item));
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, Beside(Ask(window, tbf::Query::Cell, item), 12));
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, to);
        SendMessageW(window, WM_LBUTTONUP, 0, to);
    };
    const int step = x(13) - x(12);
    move(9, MAKELPARAM(x(13) + 2 * step, y(13)));
    Expect(selected() == 13, L"let go over an empty place it is the last");
    move(13, Beside(Ask(window, tbf::Query::Cell, 9), -step * 2 / 5));
    Expect(selected() == 9, L"and between two it is there");

    // The folders inside.
    Key(window, VK_HOME);
    const LRESULT first = Ask(window, tbf::Query::Cell, 0);
    Click(window, first);
    Expect(Ask(window, tbf::Query::Depth) == 1 && Ask(window, tbf::Query::Items) == 3 && Ask(window, tbf::Query::Cell, 0) == first && x(1) > x(0),
           L"the one inside is as large, though there is little in it, and in the same order");
    Key(window, VK_BACK);
    Click(window, Ask(window, tbf::Query::Cell, 1));
    RECT whole = {};
    GetClientRect(window, &whole);
    bool all = Ask(window, tbf::Query::Items) == 30;
    for (int i = 0; i < 28; ++i) {
        const POINT at = {x(i), y(i)};
        all = all && seen(i) && PtInRect(&whole, at);
    }
    Expect(all && !seen(28), L"one of its own size shows all of that, within the window");
    Expect(x(0) == x(3) && y(3) > y(0) && x(4) < x(3) && y(4) == y(3) && y(5) < y(4) && x(7) == x(4) && y(7) == y(0) && x(8) < x(7), L"in its own order");
    press(VK_HOME, 0, L"its first");
    press(VK_DOWN, 1, L"down the column");
    press(VK_LEFT, 6, L"across to the next one, which goes up");
    press(VK_UP, 7, L"and on in that");
    press(VK_UP, 8, L"then into the third");
    press(VK_RIGHT, 7, L"and back");
    press(VK_END, 29, L"the last");
    Expect(scroll() > 0 && seen(29), L"which is further down");
    Key(window, VK_BACK);
    Click(window, Ask(window, tbf::Query::Cell, 2));
    Expect(Ask(window, tbf::Query::Items) == 9 && seen(8) && y(4) > y(0), L"one that is as large as the screen allows, filled down");
    if (cycle % 2) Key(window, VK_BACK);
    Toggle(window, false, kOrdered);
}

// The list as TbfOpen.exe writes it (shell\live.h), for the folder make-testdata.ps1 calls "Files".
// With `typed`, what a search for that has found.
void WriteFiles(const std::wstring& directory, int count, int from, const wchar_t* typed = nullptr) {
    std::wstring text = L"ok\t" + std::to_wstring(count + 12) + L"\t" + (typed ? typed : L"C:\\TbfTest") + L"\n";
    if (from % 2) text += L"m\tAnother file manager\t\t\t\n";  // what Windows opens directories with
    for (int i = 0; i < count; ++i) {
        const std::wstring name = L"File number " + std::to_wstring(from + i);
        text += i == 1 ? L"d\tInside\tC:\\TbfTest\\Inside\tTue\t\n"
                       : L"f\t" + name + L"\tC:\\TbfTest\\" + name + L".txt\t9:4" + std::to_wstring(i % 10) + L"\t" +
                             (i % 3 ? L"..\\..\\icons\\test" + std::to_wstring(i % 12) + L".png" : L"") + L"\n";
    }
    const HANDLE file = CreateFileW((directory + (typed ? L"\\found.tsv" : L"\\list.tsv")).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    CREATE_ALWAYS, 0, nullptr);
    DWORD written = 0;
    if (file == INVALID_HANDLE_VALUE) return Expect(false, L"write the list of files");
    WriteFile(file, text.data(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);
}

// Hears what is typed in a search for files, as TbfOpen.exe --find does.
std::wstring g_typed;
HWND Finder() {
    static const HWND finder = [] {
        WNDCLASSW type = {};
        type.lpfnWndProc = [](HWND window, UINT message, WPARAM wParam, LPARAM lParam) -> LRESULT {
            const auto* const data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            if (message != WM_COPYDATA || data->dwData != tbf::kFindRequest) return DefWindowProcW(window, message, wParam, lParam);
            g_typed.assign(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
            return TRUE;
        };
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"TbfTest.Finder";
        RegisterClassW(&type);
        return CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, nullptr);
    }();
    return finder;
}

bool Hears(const wchar_t* typed) {
    for (int i = 0; i < 400 && g_typed != typed; ++i) {
        for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&message);
        Sleep(5);
    }
    return g_typed == typed;
}

void OpenAndList(HWND window, int cycle) {
    static std::wstring directory, inside;
    if (directory.empty()) {  // make-testdata.ps1 leaves their names, which take working out
        std::wifstream in((g_data + L"\\files.txt").c_str());
        std::getline(in, directory);
        std::getline(in, inside);
        if (inside.empty()) return Expect(false, L"read where the lists go");
    }
    WriteFiles(directory, 8, cycle % 7);
    WriteFiles(inside, 3, 0);
    Toggle(window, true, L"TaskbarFolders.Folder.files");
    Expect(Ask(window, tbf::Query::Items) == 9, L"what was there the last time is shown at once");
    const LRESULT token = Ask(window, tbf::Query::Look);
    WriteFiles(directory, 14, cycle % 5);
    Expect(SendMessageW(window, tbf::run::kListMessage, token, 0) == 1 && Ask(window, tbf::Query::Items) == 15, L"then what is there now");
    Expect(SendMessageW(window, tbf::run::kListMessage, token + 100, 0) == 0, L"an answer to something else is turned away");
    Key(window, VK_RIGHT);
    Key(window, VK_RIGHT);
    Key(window, VK_RETURN);
    const LRESULT deep = Ask(window, tbf::Query::Depth), here = Ask(window, tbf::Query::Items);
    if (deep != 1 || here != 4) wprintf(L"  depth %lld, items %lld\n", static_cast<long long>(deep), static_cast<long long>(here));
    Expect(deep == 1 && here == 4, L"into a directory");
    WriteFiles(directory, 14, 3 + cycle % 5);
    SendMessageW(window, tbf::run::kListMessage, token, 0);
    Key(window, VK_BACK);
    Expect(Ask(window, tbf::Query::Depth) == 0 && Ask(window, tbf::Query::Selected) == 1, L"back to it, though the files are others");
    OpenMenu(window, Ask(window, tbf::Query::Cell, 0));
    Click(window, Ask(window, tbf::Query::Cell, 1));
    Expect(!Ask(window, tbf::Query::Menu) && Ask(window, tbf::Query::Open) == 1, L"a click elsewhere puts away the menu and does nothing else");
    WithControl(window, VK_DELETE);
    Expect(Ask(window, tbf::Query::Items) == 15, L"files are not removed from here");

    // Looking for a file: among those shown at once, then in all of the directory, as TbfOpen.exe finds them.
    DeleteFileW((directory + L"\\found.tsv").c_str());
    Type(window, L"number");
    Expect(Ask(window, tbf::Query::Kind) == 1 && Ask(window, tbf::Query::Items) == 13, L"typing finds the files that are shown");
    Type(window, L" zz");
    Expect(Ask(window, tbf::Query::Kind) == 1 && Ask(window, tbf::Query::Items) == 0, L"and nothing of the other folders");
    for (int i = 0; i < 3; ++i) SendMessageW(window, WM_CHAR, 8, 0);
    const LRESULT looked = Ask(window, tbf::Query::Look);
    Expect(looked > token, L"all of the directory is asked for");
    g_typed = L"-";
    Expect(SendMessageW(window, tbf::run::kListMessage, looked, reinterpret_cast<LPARAM>(Finder())) == 1 && Hears(L"number"),
           L"what has been typed since is said to what looks through it");
    Type(window, L" 1");
    Expect(Hears(L"number 1"), L"and what is typed next");
    for (int i = 0; i < 2; ++i) SendMessageW(window, WM_CHAR, 8, 0);
    Expect(Hears(L"number"), L"or taken away");
    WriteFiles(directory, 30, cycle % 5, L"number");
    Expect(SendMessageW(window, tbf::run::kListMessage, looked, 1) == 1 && Ask(window, tbf::Query::Items) == 13, L"it is still wanted");
    Expect(SendMessageW(window, tbf::run::kListMessage, looked, 0) == 1 && Ask(window, tbf::Query::Items) == 30, L"and then all there is");
    WriteFiles(directory, 5, 0, L"something else");
    SendMessageW(window, tbf::run::kListMessage, looked, 0);
    Expect(Ask(window, tbf::Query::Items) == 30, L"but not what was found for something else");
    Key(window, VK_HOME);  // what was selected has stayed so, wherever it is now
    Key(window, VK_RIGHT);
    Key(window, VK_RETURN);
    Expect(Ask(window, tbf::Query::Depth) == 2 && Ask(window, tbf::Query::Items) == 4, L"into a directory that was found");
    Key(window, VK_ESCAPE);
    Expect(Ask(window, tbf::Query::Depth) == 1 && Ask(window, tbf::Query::Kind) == 1, L"and back to what was found");
    Key(window, VK_ESCAPE);
    Expect(Ask(window, tbf::Query::Depth) == 0 && Ask(window, tbf::Query::Items) == 15, L"and to the files");
    const LRESULT file = Ask(window, tbf::Query::Cell, 2);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, file);
    SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, Beside(file, 30));  // dragged out, and let go of at once
    SendMessageW(window, WM_LBUTTONUP, 0, Beside(file, 30));
    Expect(Ask(window, tbf::Query::Open) == 1, L"a file dragged and let go of again opens nothing");
    Click(window, file);
    Expect(Ask(window, tbf::Query::Open) == 0, L"choosing a file closes the panel");
}

// The bars on the taskbar: windows of the test's own stand for an open program, a stand-in for the bar.
void OpenAndMark(HWND window, int cycle) {
    const HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr);
    HWND own = nullptr;
    for (HWND at = nullptr; (at = FindWindowExW(nullptr, at, L"Shell_TrayWnd", nullptr)) != nullptr;) {
        DWORD process = 0;
        GetWindowThreadProcessId(at, &process);
        if (process == GetCurrentProcessId()) own = at;
    }
    static_cast<void>(bar);
    const auto spots = [&](int count, int by) {
        BYTE bytes[sizeof(tbf::Spots) + 4 * sizeof(tbf::Spot)] = {};
        auto* const say = reinterpret_cast<tbf::Spots*>(bytes);
        say->token = HIWORD(Ask(window, tbf::Query::Marks));
        say->count = count;
        const wchar_t* const names[] = {L"TaskbarFolders.Folder.windows.0badc0de", L"TaskbarFolders.Folder.eight", L"TaskbarFolders.Folder.empty"};
        for (int i = 0; i < count; ++i) {
            say->spots[i].bar = own;
            say->spots[i].at = {10 + by + i * 44, 0, 54 + by + i * 44, 48};
            wcscpy_s(say->spots[i].appId, names[i]);
        }
        COPYDATASTRUCT data = {tbf::kSpots, static_cast<DWORD>(offsetof(tbf::Spots, spots) + count * sizeof(tbf::Spot)), bytes};
        return SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data));
    };
    const auto shown = [&] { return LOWORD(Ask(window, tbf::Query::Marks)); };
    const auto tick = [&] {
        SendMessageW(window, WM_TIMER, 14, 0);  // Marks::kTimer
    };
    // The shell's notice that a window has come or gone, as the panel hears it.
    static const UINT heard = RegisterWindowMessageW(L"SHELLHOOK");
    SendMessageW(window, heard, cycle % 2 ? 1 : 2, 0);
    Sleep(125);
    tick();
    Expect(spots(3, cycle % 9) == 1, L"where the buttons are");
    Expect(shown() == 1, L"a bar under the folder with an open program, and no other");
    for (int i = 0; i < 12; ++i) tick();
    Expect(spots(0, 0) == 1 && shown() == 1, L"a taskbar that is away says nothing: the bar stays");
    const bool other = cycle % 25 == 0;
    if (other) Expect(spots(1, 400) == 1 && shown() == 1, L"moved a long way");
    if (cycle % 3 == 0) {
        BYTE lie[16] = {};
        COPYDATASTRUCT data = {tbf::kSpots, sizeof(lie), lie};
        *reinterpret_cast<DWORD*>(lie + 4) = 60;
        Expect(SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) == 0, L"a message that is too short is turned away");
    }
    if (cycle % 10 == 0) {
        Toggle(window, true, L"TaskbarFolders.Folder.windows");
        Expect(Ask(window, tbf::Query::Running, 0) == 1 && Ask(window, tbf::Query::Running, 2) == 0, L"the same in the panel");
        Toggle(window, false, L"TaskbarFolders.Folder.windows");
    }
}

// Programs that change how windows are clicked put a hook into every process and ask, on
// the thread of the window that was clicked, what is at the pointer. That thread then reads its own window.
UINT g_askOnThread;
long g_askedOnThread, g_askedPanel;
HANDLE g_askedEvent;

LRESULT CALLBACK OnClickedThread(int code, WPARAM wParam, LPARAM lParam) {
    const auto* const fetched = reinterpret_cast<const MSG*>(lParam);
    if (code == HC_ACTION && wParam == PM_REMOVE && fetched->message == g_askOnThread) {
        RECT at = {};
        GetWindowRect(fetched->hwnd, &at);
        ComPtr<IAccessible> found;
        VARIANT child;
        VariantInit(&child);
        if (SUCCEEDED(AccessibleObjectFromPoint({(at.left + at.right) / 2, (at.top + at.bottom) / 2}, &found, &child)) && found) {
            ++g_askedOnThread;
            HWND whose = nullptr;
            if (SUCCEEDED(WindowFromAccessibleObject(found.Get(), &whose)) && whose == fetched->hwnd) ++g_askedPanel;
            VARIANT role;
            VariantInit(&role);
            found->get_accRole(child, &role);
            VariantClear(&role);
            BSTR name = nullptr;
            found->get_accName(child, &name);
            SysFreeString(name);
            ComPtr<IDispatch> parent;
            found->get_accParent(&parent);
        }
        VariantClear(&child);
        SetEvent(g_askedEvent);
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

void AskOnClickedThread(HWND window) {
    if (!g_askOnThread) g_askOnThread = RegisterWindowMessageW(L"TaskbarFolders.Test.AskOnThread");
    if (!g_askedEvent) g_askedEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const HHOOK hook = SetWindowsHookExW(WH_GETMESSAGE, OnClickedThread, nullptr, GetWindowThreadProcessId(window, nullptr));
    PostMessageW(window, g_askOnThread, 0, 0);
    Expect(Comes(g_askedEvent, 60), L"a question on the panel's own thread comes to an end");
    if (hook) UnhookWindowsHookEx(hook);
}

// COM brings calls to a thread as messages for a window of its own there. Hooks of other programs see those too, and
// when one is lost COM never sends another: all who read the panel would wait for ever. So readers must do without
// them, and this counts them. With TBF_TEST_SWALLOW set it also loses one; not for every day, since a program of the
// user's that happens to ask the test's window something would wait too.
long g_swallowed, g_comMessages;
bool g_swallowNow;

LRESULT CALLBACK SwallowForCom(int code, WPARAM wParam, LPARAM lParam) {
    auto* const fetched = reinterpret_cast<MSG*>(lParam);
    wchar_t name[32] = L"";
    if (code == HC_ACTION && wParam == PM_REMOVE && fetched->hwnd && GetClassNameW(fetched->hwnd, name, ARRAYSIZE(name)) &&
        wcsncmp(name, L"OleMainThreadWnd", 16) == 0) {
        ++g_comMessages;
        if (g_swallowNow) {
            g_swallowNow = false;
            ++g_swallowed;
            fetched->message = WM_NULL;
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

// Another program that reads the panel for as long as there is one, as a screen reader would. Or only until it has read
// something, but not for longer than `most` milliseconds.
int ReadPanel(HWND window, DWORD most = 0) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IUIAutomation> automation;
    ComPtr<IUIAutomationTreeWalker> walker;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation))) ||
        FAILED(automation->get_ControlViewWalker(&walker)))
        return -1;
    // Asked for what comes next just as the panel closes, UI Automation goes on to the desktop's other windows, and waits
    // two seconds for each that does not answer: programs that are paused or hang. That is not about the panel.
    ComPtr<IUIAutomation2> patience;
    if (SUCCEEDED(automation.As(&patience))) patience->put_ConnectionTimeout(200);
    long read = 0;
    for (const ULONGLONG since = GetTickCount64(); IsWindow(window) && !(most && (read > 20 || GetTickCount64() - since > most)); Sleep(15)) {
        ComPtr<IUIAutomationElement> whole, child, focused;
        if (FAILED(automation->ElementFromHandle(window, &whole)) || !whole) continue;
        if (FAILED(walker->GetFirstChildElement(whole.Get(), &child))) continue;
        for (int i = 0; child && i < 30; ++i) {
            BSTR name = nullptr;
            RECT at = {};
            if (SUCCEEDED(child->get_CurrentName(&name)) && name) ++read;
            SysFreeString(name);
            child->get_CurrentBoundingRectangle(&at);
            ComPtr<IUIAutomationSelectionItemPattern> selection;
            BOOL selected = FALSE;
            if (SUCCEEDED(child->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&selection))) && selection)
                selection->get_CurrentIsSelected(&selected);
            ComPtr<IUIAutomationElement> next;
            if (FAILED(walker->GetNextSiblingElement(child.Get(), &next))) break;
            child = next;
        }
    }
    return read;
}

// This program once more, as one that reads the panel. Null if it did not start.
HANDLE StartReader(HWND window, const wchar_t* how) {
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    std::wstring line = L"\"" + std::wstring(self) + L"\" " + how + L" " + std::to_wstring(reinterpret_cast<INT_PTR>(window));
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(self, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
}

// The two styled taskbars by turns, read at every opening; and what was read is what is there.
void OpenOnStyled(HWND window, int cycle) {
    const auto look = reinterpret_cast<void (*)(unsigned long*, unsigned long*, unsigned long*, float*, float*, float*, float*, float*, long*)>(
        GetProcAddress(reinterpret_cast<HMODULE>(GetWindowLongPtrW(window, GWLP_HINSTANCE)), "TbfTestLook"));
    if (!look) return Expect(false, L"only the test DLL can tell what it has read");
    SetPropW(g_tray, L"TaskbarFolders.TestFrame", g_trayFrames[cycle % 2]);
    static long before = 0;
    long looked = 0;
    Toggle(window, true);
    unsigned long body = 0, line = 0, mark = 0;
    float corner = 0, plate = 0, wide = 0, tall = 0, down = 0;
    look(&body, &line, &mark, &corner, &plate, &wide, &tall, &down, &looked);
    const bool right = cycle % 2 ? body >> 24 == 0xC0 && line == 0x30FFFFFF && mark == 0xFF8BE9FD && corner == 16 && plate == 0 && wide == 6 && tall == 3
                                 : body == 0xFF302D47 && line == 0x40FF8000 && mark == 0xFFEBBCBA && corner == 7 && plate == 6 && wide == 10 && tall == 4 && down == 18;
    if (!right)
        wprintf(L"  %d: body %08lX line %08lX mark %08lX corner %g plate %g mark %g x %g at %g\n", cycle % 2, body, line, mark, corner, plate, wide, tall, down);
    Expect(right, L"what was read of the taskbar's look is what it is");
    // Of the second the colour alone does not say what it looks like: two rows of its pixels are looked at, every time.
    Expect(looked - before == cycle % 2, L"the pixels are looked at where the taskbar is see-through, and only there");
    before = looked;
    Sleep(30);
    Toggle(window, false);
}

// The mark on the icons themselves: on the button that is the folder's, in the look of the taskbar it is on, and off the one
// that no longer is.
void OpenOnIcons(HWND window, int cycle) {
    static const wchar_t* const kPins[] = {L"TaskbarFolders.Folder.windows.0badc0de", L"TaskbarFolders.Folder.eight"};
    static const UINT heard = RegisterWindowMessageW(L"SHELLHOOK");
    Buttons buttons;
    buttons.frame = cycle % 2;
    const int first = cycle / 2 % 2;
    buttons.pins[0] = kPins[first];
    buttons.pins[1] = kPins[1 - first];
    SetPropW(g_tray, L"TaskbarFolders.TestFrame", g_trayFrames[buttons.frame]);
    SendMessageW(g_tray, kNameButtons, 0, reinterpret_cast<LPARAM>(&buttons));
    if (cycle % 5 == 0) {
        SendMessageW(window, heard, cycle % 2 ? 1 : 2, 0);
        Sleep(125);
    }
    const int wanted = buttons.frame ? !first : 1 << first;  // the second taskbar has one button
    const bool wantsEight = !buttons.frame || first;
    const wchar_t* const colour = buttons.frame ? L"TaskbarFolders.Mark FF8BE9FD " : L"TaskbarFolders.Mark FFEBBCBA ";
    // For a moment after any window has come up, here or in a run beside this one, the DLL waits for its name before it
    // looks again (Marks::Heard). So a second look, and a third.
    bool right = false;
    for (int look = 0; look < 3 && !right; ++look) {
        if (look) Sleep(130);
        for (int i = 0; i < 11; ++i) SendMessageW(window, WM_TIMER, 14, 0);  // Marks::kTimer
        SendMessageW(g_tray, kLookAtButtons, 0, reinterpret_cast<LPARAM>(&buttons));
        right = g_trayButtons ? buttons.running == wanted && !buttons.marked  // Windows draws it, and nothing is put there
                              : buttons.marked == wanted && (!wanted || wcsncmp(buttons.layer, colour, wcslen(colour)) == 0);
    }
    if (!right) wprintf(L"  %d: marked %d, running %d, wanted %d: %s\n", cycle, buttons.marked, buttons.running, wanted, buttons.layer);
    Expect(right, L"the mark is on the folder's icon, as the taskbar has its own, and on no other");
    if (const auto found = reinterpret_cast<void (*)(RECT*)>(GetProcAddress(
            reinterpret_cast<HMODULE>(GetWindowLongPtrW(window, GWLP_HINSTANCE)), "TbfTestFound"))) {
        RECT place = {};
        found(&place);
        const bool there = !IsRectEmpty(&place);
        if (there != wantsEight) wprintf(L"  %d: eight at %ld,%ld to %ld,%ld\n", cycle, place.left, place.top, place.right, place.bottom);
        Expect(there == wantsEight, L"the folder's button is found, and only if it is there");
    }
    Expect(LOWORD(Ask(window, tbf::Query::Marks)) == (wanted ? 1 : 0), L"and there is no window for it besides");
    if (cycle % 10 == 0) {
        Toggle(window, true, L"TaskbarFolders.Folder.windows");
        Sleep(30);
        Toggle(window, false, L"TaskbarFolders.Folder.windows");
    }
}

// Things dragged in from outside. This process is TbfOpen.exe here: it has the window they are dropped on, says where the
// pointer is, and writes what was dropped into the file.
tbf::DropInto g_dropInto;

LRESULT CALLBACK HearDrop(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_COPYDATA) {
        const auto* const data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
        if (data->dwData != tbf::kDropInto || data->cbData != sizeof(g_dropInto)) return 0;
        g_dropInto = *static_cast<const tbf::DropInto*>(data->lpData);
        return 1;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void OpenAndDrop(HWND window, int cycle) {
    constexpr int kAction = 3, kKeep = 8;  // shell\draw.h, Part
    constexpr wchar_t kEight[] = L"TaskbarFolders.Folder.eight", kFiles[] = L"TaskbarFolders.Folder.files";
    static DWORD token = 0;
    static HWND target = nullptr;
    static std::string original, added;
    const std::wstring path = g_data + L"\\config.json";
    const auto write = [&path](const std::string& text) { std::ofstream(path.c_str(), std::ios::binary | std::ios::trunc) << text; };
    if (!target) {
        WNDCLASSW windowClass = {};
        windowClass.lpfnWndProc = HearDrop;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = tbf::kDropClass;
        RegisterClassW(&windowClass);
        target = CreateWindowExW(WS_EX_TOOLWINDOW, tbf::kDropClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, windowClass.hInstance, nullptr);
        std::ifstream in(path.c_str(), std::ios::binary);
        original.assign(std::istreambuf_iterator<char>(in), {});
        const size_t folder = original.find("\"eight\""), items = folder == std::string::npos ? folder : original.find('[', folder);
        if (!target || items == std::string::npos) return Expect(false, L"get ready to drop things");
        added = original;
        added.insert(items + 1, R"({"kind":"app","name":"Dropped","target":"C:\\dropped.txt","args":"","icon":""},)");
    }
    const auto send = [window](HWND from, ULONG_PTR id, void* what, DWORD size) {
        COPYDATASTRUCT data = {id, size, what};
        return SendMessageW(window, WM_COPYDATA, reinterpret_cast<WPARAM>(from), reinterpret_cast<LPARAM>(&data));
    };
    const auto rest = [&](HWND from, DWORD number, const wchar_t* pin) {
        tbf::DragRequest request = {from, number, GetSystemMetrics(SM_CXSCREEN) / 2, GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) + 4000};
        wcscpy_s(request.appId, pin);
        return send(from, tbf::kDragRequest, &request, sizeof(request));
    };
    const auto over = [&](LRESULT cell, int dx = 0) {
        POINT at = {GET_X_LPARAM(cell) + dx, GET_Y_LPARAM(cell)};
        ClientToScreen(window, &at);
        return SendMessageW(window, tbf::kDragMessage, token, MAKELPARAM(at.x, at.y));
    };
    const auto on = [](LRESULT answer) { return static_cast<tbf::DropOn>(answer & 0xFF); };
    const auto dragging = [&] { return LOWORD(Ask(window, tbf::Query::Dragging)) != 0; };
    const auto kept = [&] { return HIWORD(Ask(window, tbf::Query::Dragging)) != 0; };

    if (cycle % 2) {  // one that is open already, and stays so
        Toggle(window, true, kEight);
        Click(window, Ask(window, tbf::Query::Part, kKeep));
        Expect(kept(), L"the button keeps it open");
        Key(window, VK_RIGHT);
        Key(window, VK_RETURN);
        Expect(Ask(window, tbf::Query::Open) == 1, L"also when something in it has been opened");
    }
    ++token;
    Expect(rest(window, token, L"") == 0 && !dragging(), L"a window of another kind is not listened to");
    Expect(rest(target, token, L"") == 1 && dragging(), L"something is dragged");
    Expect(rest(target, token + 1, kEight) == 0, L"by one at a time");
    Expect(rest(target, token, kEight) == 1, L"and its pointer rests on a pin");
    for (int i = 0; i < 2000 && !Ask(window, tbf::Query::Open); ++i) Sleep(i < 1000 ? 0 : 1);
    Expect(Ask(window, tbf::Query::Open) == 1, L"which opens the folder");

    Expect(on(over(Ask(window, tbf::Query::Cell, 4))) == tbf::DropOn::Folder, L"over a folder in it");
    for (int i = 0; i < 200 && !Ask(window, tbf::Query::Depth); ++i) Sleep(10);
    Expect(Ask(window, tbf::Query::Depth) == 1, L"which opens when the pointer rests on it");
    if (cycle % 2) {  // let go somewhere else, in the folder further in: it is as large as the first until then
        SendMessageW(window, tbf::kDragMessage, token, tbf::kDragOver);
        Expect(!dragging() && Ask(window, tbf::Query::Open) == 1 && Ask(window, tbf::Query::Depth) == 1, L"one that is kept open stays where it is");
        ++token;
        Expect(rest(target, token, L"") == 1 && rest(target, token, kEight) == 1, L"and is there for the next");
    }
    Expect(on(over(Ask(window, tbf::Query::Back))) == tbf::DropOn::Folder, L"the way back takes things for the one above");
    for (int i = 0; i < 200 && Ask(window, tbf::Query::Depth); ++i) Sleep(10);
    Expect(Ask(window, tbf::Query::Depth) == 0, L"and leads to it");
    SendMessageW(window, tbf::kDragMessage, token, tbf::kDragAway);
    Expect(SendMessageW(window, tbf::kDropAsk, token, 0) == 0, L"nothing is dropped beside it");

    if (cycle % 4 == 2) {  // let go somewhere else
        SendMessageW(window, tbf::kDragMessage, token, tbf::kDragOver);
        Expect(!dragging() && !Ask(window, tbf::Query::Open), L"then it closes, as it came for this");
        return;
    }
    over(Ask(window, tbf::Query::Cell, 0), -36);
    g_dropInto = {};
    Expect(SendMessageW(window, tbf::kDropAsk, token, 0) == 1 && g_dropInto.on == tbf::DropOn::Folder && g_dropInto.index == 0 &&
               wcscmp(g_dropInto.text, kEight) == 0,
           L"in front of the first");
    SendMessageW(window, tbf::kDragMessage, token, tbf::kDragDropped);
    Expect(!dragging() && Ask(window, tbf::Query::Open) == 1, L"dropped, and it stays open");
    write(added);
    tbf::Dropped dropped = {token, tbf::DropOn::Folder, 1, L"Dropped"};
    Expect(send(target, tbf::kDropped, &dropped, sizeof(dropped)) == 1, L"it is in the file");
    Expect(Ask(window, tbf::Query::Items) == 9 && Ask(window, tbf::Query::Selected) == 0, L"and shown");
    if (cycle % 3) Click(window, Ask(window, tbf::Query::Part, kAction));
    else WithControl(window, 'Z');
    Expect(Ask(window, tbf::Query::Items) == 8, L"taken out again");
    write(original);
    Expect(send(target, tbf::kDropped, &dropped, sizeof(dropped) - 1) == 0, L"half a message is no message");

    // And into a directory, whose own business it is what becomes of it.
    ++token;
    rest(target, token, L"");
    Expect(rest(target, token, kFiles) == 1, L"another folder's pin");
    for (int i = 0; i < 2000 && Ask(window, tbf::Query::Items) == 8; ++i) Sleep(i < 1000 ? 0 : 1);
    Expect(on(over(Ask(window, tbf::Query::Cell, 0), -36)) == tbf::DropOn::Directory, L"a live one");
    Expect(SendMessageW(window, tbf::kDropAsk, token, 0) == 1 && g_dropInto.on == tbf::DropOn::Directory, L"says which directory it is");
    if (cycle % 4 < 2) {  // with the right button
        SendMessageW(window, tbf::kDragMessage, token, tbf::kDragAsking);
        Expect(dragging() && Ask(window, tbf::Query::Open) == 1, L"while it is asked what to do, the panel waits");
    }
    SendMessageW(window, tbf::kDragMessage, token, tbf::kDragDropped);
    dropped = {token, tbf::DropOn::Directory, cycle % 3, L"found.tsv"};
    send(target, tbf::kDropped, &dropped, sizeof(dropped));
    Expect(kept() == (cycle % 2 != 0), L"kept open with another folder in it, too");
    Key(window, VK_ESCAPE);
    Expect(!Ask(window, tbf::Query::Open) && !kept(), L"Esc closes it all the same");
}

void OpenAndClose(HWND window, const Options& options, int cycle) {
    if (!window) return;
    if (options.icons) {
        OpenOnIcons(window, cycle);
        if (options.paced) HideNow(window);
        return;
    }
    if (options.work || options.files || options.marks) {
        if (options.reader) {
            static const HHOOK counting = SetWindowsHookExW(WH_GETMESSAGE, SwallowForCom, nullptr, GetWindowThreadProcessId(window, nullptr));
            if (counting && cycle == 12) g_swallowNow = GetEnvironmentVariableW(L"TBF_TEST_SWALLOW", nullptr, 0) != 0;
        }
        if (options.reader && cycle % 3 == 1) {
            Toggle(window, true);
            AskOnClickedThread(window);
            Toggle(window, false);
        }
        options.work ? OpenAndWork(window, cycle) : options.files ? OpenAndList(window, cycle) : OpenAndMark(window, cycle);
        if (options.paced) HideNow(window);
        return;
    }
    if (options.pins) return AskForPins(window);
    if (options.drop) return OpenAndDrop(window, cycle);
    if (options.styled) {
        OpenOnStyled(window, cycle);
        if (options.paced) HideNow(window);
        return;
    }
    if (options.dock) {
        OpenAndDock(window, cycle);
        if (options.paced) HideNow(window);
        return;
    }
    if (options.menus) return OpenBothWays(window, cycle);
    if (options.follow) {
        OpenAndFollow(window, cycle);
        if (options.paced) HideNow(window);
        return;
    }
    if (options.pages) {
        OpenAndFlip(window, cycle);
        if (options.paced) HideNow(window);
        return;
    }
    if (options.orders) {
        OpenInOrder(window, cycle);
        if (options.paced) HideNow(window);
        return;
    }
    if (options.preview) return OpenAndLook(window, cycle);
    if (options.launch) return OpenAndStart(window, cycle);
    if (options.nav) ChangeConfig(cycle);
    // Every other time as from a pin that has been renamed: the folder's identity and something after it.
    const wchar_t* identity = cycle % 2 ? L"TaskbarFolders.Folder.test.0badc0de" : kFolderAppId;
    Toggle(window, true, identity);
    if (options.nav) Expect(Ask(window, tbf::Query::Items) == 200, L"the folder has its 200 items");
    if (options.nav) Navigate(window, cycle);
    if (options.paced) Sleep(30);
    if (Ask(window, tbf::Query::Open)) Toggle(window, false, identity);
    if (options.paced) HideNow(window);
}

// Lets the compositor and the threads that are ending catch up: until two readings in a row
// agree with the one before them, for five seconds at most.
Snapshot Settled() {
    Sleep(1000);
    Snapshot last = Take();
    for (int quiet = 0, i = 0; quiet < 2 && i < 16; ++i) {
        Sleep(250);
        const Snapshot next = Take();
        const bool same = next.handles == last.handles && next.threads == last.threads &&
                          std::abs(next.heapBlocks - last.heapBlocks) <= 2;
        quiet = same ? quiet + 1 : 0;
        last = next;
    }
    return last;
}

int Cycles(const wchar_t* path, int cycles, const Options& options) {
    wprintf(L"Open and close x %d%s%s%s%s\n", cycles, options.paced ? L", paced" : L"",
            options.nav ? L", with navigation" : L"", options.launch ? L", starting a program each time" : L"",
            options.pages    ? L", turning pages"
            : options.orders ? L", in sizes and orders of their own"
            : options.follow ? L", following the button"
            : options.dock   ? L", from the Dock of RustyFiles"
            : options.menus  ? L", with menus, from the Dock and from the taskbar"
            : options.reader ? L", changing things while a screen reader reads"
            : options.work   ? L", searching and changing things"
            : options.files  ? L", with files"
            : options.drop   ? L", with things dragged in"
            : options.marks  ? L", with bars on the taskbar"
            : options.icons  ? L", with marks on the icons"
            : options.styled ? L", on styled taskbars"
                             : L"");
    const Snapshot unloaded = Take();
    Print(L"before loading", unloaded);
    Panel panel;
    long ownBlocks = 0;
    if (!Load(path, panel)) return wprintf(L"  could not load the panel\n"), 4;
    HANDLE readerProcess = nullptr;
    ULONGLONG readingSince = 0;
    if (options.reader) {
        if (!(readerProcess = StartReader(panel.window, L"--read"))) return wprintf(L"  could not start the reader\n"), 4;
        readingSince = GetTickCount64();
        if (cycles == 1) {  // mostly to see how fast it reads a panel that is just there
            Toggle(panel.window, true);
            Sleep(8000);
        }
    }
    std::map<std::wstring, long> typesBefore, threadsBefore;
    Floor first, second;
    // Heap size was measured to level off at about 2000 fast opens; anything less counts
    // the filling of caches as growth.
    const int warmUp = options.paced ? std::min(200, cycles)
                       : options.nav || options.pages || options.orders || options.pins || options.follow || options.dock || options.menus || options.work || options.files || options.drop || options.marks || options.icons || options.styled
                           ? std::min(600, cycles)
                                                      : std::min(2000, cycles);
    const int step = cycles >= 24 ? cycles / 24 : 1;
    std::map<HWND, std::wstring> windowsBefore;
    g_panelThread = panel.window ? GetWindowThreadProcessId(panel.window, nullptr) : 0;
    for (int i = -warmUp; i < cycles; ++i) {
        g_opening = i + warmUp;
        if (g_opening == 5) {
            RememberModules();
            windowsBefore = OwnWindows();
            // Sooner or later some program on the computer reads the panel, and the first time makes Windows keep some 600
            // blocks and 24 handles in here: in the middle of a run that looks like a leak. So one does before anything is
            // measured. What each reading costs is for the rows that are read all along.
            if (!options.reader && panel.window && !g_firstReader) g_firstReader = StartReader(panel.window, L"--read-once");
        }
        if (i == 0 && g_firstReader) {
            WaitForSingleObject(g_firstReader, 15000);
            CloseHandle(g_firstReader);
            g_firstReader = nullptr;
        }
        if (i >= 0 && (i % step == 0 || i == cycles / 2)) {
            const bool settle = i == 0 || i == cycles / 2;
            if (i == 0) {
                threadsBefore = ThreadStarts();
                typesBefore = HandleTypes();
                MarkBlocks();
            }
            if (!settle) {  // every sample with the panel hidden, so they compare
                HideNow(panel.window);
                Sleep(100);
            }
            const Snapshot s = settle ? Settled() : Take();
            (i < cycles / 2 ? first : second).Add(s);
            wchar_t label[32];
            swprintf_s(label, L"%d cycles%s", i, settle ? L" (quiet)" : L"");
            Print(label, s);
        }
        OpenAndClose(panel.window, options, i + warmUp);
        if (!options.paced && i % 25 == 0) HideNow(panel.window);  // the whole way shut now and then
        if (g_wrong > 100) break;
    }
    const Snapshot end = Settled();
    second.Add(end);
    Print(L"end (quiet)", end);
    PrintHandleChanges(typesBefore);
    PrintThreadChanges(threadsBefore);
    wprintf(L"  what was allocated since warm-up and kept:\n");
    PrintNewBlocks(std::max(25, cycles / 4));
    // One size that stands out can be a leak, or something that Windows keeps: UI Automation lets go of what the panel
    // has told it by a timer of its own, every half minute, and the compositor and DirectWrite have stores that fill
    // up once. Only a leak goes on: so wait for that timer, and then count again over as many openings more.
    const bool onPurpose = GetEnvironmentVariableW(L"TBF_TEST_LEAK", nullptr, 0) != 0;
    const auto standsOut = [&] { return !onPurpose && g_oneSize > (std::max)(25, cycles / 4); };
    const auto afterTimer = [&] {
        Sleep(35000);
        wprintf(L"  and 35 s later:\n");
        PrintNewBlocks(std::max(25, cycles / 4));
    };
    if (standsOut()) afterTimer();
    if (standsOut()) {
        wprintf(L"  once more from here, to see whether it goes on:\n");
        MarkBlocks();
        for (int i = 0; i < cycles; ++i) OpenAndClose(panel.window, options, warmUp + cycles + i);
        HideNow(panel.window);
        Settled();
        PrintNewBlocks(std::max(25, cycles / 4));
        if (standsOut()) afterTimer();
    }
    PrintArrivals(windowsBefore, warmUp);
    if (panel.window) wprintf(L"  panel drawn %ld times\n", static_cast<long>(Ask(panel.window, tbf::Query::Paints)));
    // Our own heap is compared across the whole life of the panel, so stop before judging.
    if (GetEnvironmentVariableW(L"TBF_TEST_THEMES", nullptr, 0) ||
        GetEnvironmentVariableW(L"TBF_TEST_REMAKE", nullptr, 0)) {
        // A run that is about changing colours, or making the graphics again, has to have done it at
        // nearly every opening.
        const long changes = panel.recolours ? panel.recolours() : 0;
        wprintf(L"  colour changes or graphics made again: %ld in %d openings\n", changes, cycles);
        if (changes < cycles / 2) ++g_wrong;
    }
    if (options.reader) wprintf(L"  asked on the panel's own thread and answered: %ld times, by the panel %ld\n", g_askedOnThread, g_askedPanel);
    if (options.reader) {
        wprintf(L"  messages of COM's for the panel's thread: %ld, lost on purpose: %ld\n", g_comMessages, g_swallowed);
        Expect(g_comMessages <= cycles, L"readers do without COM's messages");
    }
    if (options.reader) Expect(Ask(panel.window, tbf::Query::Readers) >= 0, L"a word on what readers hold");
    const bool gone = Unload(path, panel, ownBlocks);  // with the reader still at it
    if (options.icons) {
        Buttons buttons;
        buttons.frame = (warmUp + cycles - 1) % 2;
        SendMessageW(g_tray, kLookAtButtons, 0, reinterpret_cast<LPARAM>(&buttons));
        Expect(!buttons.marked, L"the DLL has taken its mark off the icon");
    }
    if (options.reader) {
        DWORD names = 0;  // it says so as its exit code
        const bool ended = Comes(readerProcess, 60) &&  // it may be among the other windows just then
                           GetExitCodeProcess(readerProcess, &names);
        const double seconds = (GetTickCount64() - readingSince) / 1000.0;
        wprintf(L"  names read by the other program: %ld in %.0f s, %.1f a second\n", static_cast<long>(names), seconds, names / seconds);
        Expect(ended, L"the reader saw the panel go");  // else it has not said how much it read either
        Expect(!ended || static_cast<long>(names) > (std::min)(100, cycles), L"the reader read a good deal");
        CloseHandle(readerProcess);
    }
    const Snapshot after = Settled();
    Print(L"after unloading", after);
    if (!gone) return wprintf(L"  the DLL stayed loaded\n"), 3;
    const bool passed = Judge(first, second, cycles - cycles / 2, cycles, ownBlocks,
                              std::max(0L, after.heapBlocks - unloaded.heapBlocks));
    return passed ? 0 : 1;
}

int Reloads(const wchar_t* path, int rounds, const Options& options) {
    wprintf(L"Load, start%s, stop, unload x %d\n", options.noOpen ? L"" : L", open, close", rounds);
    Panel panel;
    long ownBlocks = 0;
    std::map<std::wstring, long> typesBefore, threadsBefore;
    std::map<ULONG_PTR, std::wstring> namesBefore;
    Floor first, second;
    double previousPrivate = 0;
    const int step = rounds >= 24 ? rounds / 24 : 1;
    // The first few hundred loads are not measured. Opening a folder fills one-time caches in the
    // graphics libraries (private memory was recorded climbing until about 600 and level after, with
    // heap blocks steady), and loading alone is still enough for Windows' thread pool to add a
    // worker, after a few dozen loads. It may add two more at any time later, which uses up all of
    // what the thread limit allows: a row that fails on threads alone, all of them starting in
    // ntdll.dll and none after a long run, is that.
    const int warmUp = std::min(600, options.noOpen ? rounds / 2 : rounds * 2);
    // One that was held takes its time to leave: meanwhile the next is loaded, a copy by another name.
    std::vector<std::wstring> copies;
    for (int i = 0; options.held && i < 6; ++i) {
        copies.push_back(g_data + L"\\held-" + std::to_wstring(i) + L".dll");
        if (!CopyFileW(path, copies.back().c_str(), FALSE)) return wprintf(L"  could not copy the DLL\n"), 4;
    }
    const auto allLeft = [&] { return std::all_of(copies.begin(), copies.end(), Left); };
    for (int i = -warmUp; i < rounds; ++i) {
        if (options.held) {
            path = copies[(i + warmUp) % copies.size()].c_str();
            if (!Left(path) || ((i == 0 || i == rounds / 2) && !allLeft())) return wprintf(L"  the DLL stayed loaded\n"), 3;
        }
        if (i >= 0 && (i % step == 0 || i == rounds / 2)) {
            const bool settle = i == 0 || i == rounds / 2;
            if (i == 0) {
                threadsBefore = ThreadStarts();
                typesBefore = HandleTypes();
                namesBefore = NamedHandles();
                ownBlocks = 0;
            }
            if (i == rounds / 2) {
                MarkBlocks();
                MarkRegions();
            }
            const Snapshot s = settle ? Settled() : Take();
            if (i > 0 && s.privateMb < previousPrivate - 3)
                PrintRegionChanges(g_regionsPrevious, g_regionsPreviousCount, L"the sample before (which was higher)");
            previousPrivate = s.privateMb;
            g_regionsPreviousCount = ListRegions(g_regionsPrevious);
            (i < rounds / 2 ? first : second).Add(s);
            wchar_t label[32];
            swprintf_s(label, L"%d rounds%s", i, settle ? L" (quiet)" : L"");
            Print(label, s);
            const Memory memory = PrivateMemory();
            wprintf(L"      of which: code %.2f MB, stacks %.2f MB, rest %.2f MB\n", memory.code, memory.stacks, memory.rest);
        }
        if (!Load(path, panel)) return wprintf(L"  could not load the DLL\n"), 4;
        if (!options.noOpen) OpenAndClose(panel.window, options, i);
        if (options.held) {
            if (!UnloadHeld(path, panel, ownBlocks, i % 30 == 0)) return 4;
        } else if (!Unload(path, panel, ownBlocks)) {
            return wprintf(L"  the DLL stayed loaded\n"), 3;
        }
    }
    if (!allLeft()) return wprintf(L"  the DLL stayed loaded\n"), 3;
    for (const std::wstring& copy : copies) DeleteFileW(copy.c_str());
    const Snapshot end = Settled();
    second.Add(end);
    Print(L"end (quiet)", end);
    wprintf(L"  what the second half allocated and kept:\n");
    PrintRegionChanges(g_regionsBefore, g_regionsBeforeCount, L"half way");
    PrintNewBlocks((rounds - rounds / 2) / 2);
    PrintHandleChanges(typesBefore);
    PrintThreadChanges(threadsBefore);
    PrintNewNames(namesBefore);
    return Judge(first, second, rounds - rounds / 2, rounds - rounds / 2, ownBlocks, -1, true) ? 0 : 1;
}

// A crash of the panel code must be a loud failure that says where, not a silent exit.
LONG WINAPI ReportCrash(EXCEPTION_POINTERS* fault) {
    void* address = fault->ExceptionRecord->ExceptionAddress;
    HMODULE module = nullptr;
    wchar_t name[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address), &module))
        GetModuleFileNameW(module, name, ARRAYSIZE(name));
    wprintf(L"CRASH 0x%08lX at %s+0x%llX\n", fault->ExceptionRecord->ExceptionCode, name,
            static_cast<unsigned long long>(static_cast<BYTE*>(address) - reinterpret_cast<BYTE*>(module)));
    fflush(stdout);
    return EXCEPTION_EXECUTE_HANDLER;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetUnhandledExceptionFilter(ReportCrash);
    if (argc == 3 && wcscmp(argv[1], L"--read") == 0) return ReadPanel(reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(argv[2]))));
    if (argc == 3 && wcscmp(argv[1], L"--read-once") == 0) return ReadPanel(reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(argv[2]))), 8000) > 0 ? 0 : 1;
    if (argc < 3)
        return wprintf(L"usage: leaktest <dll> <data> [cycles] [rounds] [--paced] [--nav] [--no-open]\n"), 2;
    wchar_t path[MAX_PATH], data[MAX_PATH];
    if (!GetFullPathNameW(argv[1], ARRAYSIZE(path), path, nullptr)) return 2;
    if (!GetFullPathNameW(argv[2], ARRAYSIZE(data), data, nullptr)) return 2;
    g_data = data;
    g_stillRun = GetEnvironmentVariableW(L"TBF_TEST_STILL", nullptr, 0) != 0;
    wprintf(L"animations: %s\n", Still() ? L"off" : L"on");
    const int cycles = argc > 3 ? _wtoi(argv[3]) : 4000;
    const int rounds = argc > 4 ? _wtoi(argv[4]) : 0;
    Options options = {};
    bool softwareHost = false;
    for (int i = 5; i < argc; ++i) {
        if (wcscmp(argv[i], L"--software-host") == 0) softwareHost = true;
        else if (wcscmp(argv[i], L"--paced") == 0) options.paced = true;
        else if (wcscmp(argv[i], L"--nav") == 0) options.nav = true;
        else if (wcscmp(argv[i], L"--no-open") == 0) options.noOpen = true;
        else if (wcscmp(argv[i], L"--held") == 0) options.held = options.noOpen = SetEnvironmentVariableW(L"TBF_TEST_HELD", L"1") != FALSE;
        else if (wcscmp(argv[i], L"--launch") == 0) options.launch = true;
        else if (wcscmp(argv[i], L"--preview") == 0) options.preview = true;
        else if (wcscmp(argv[i], L"--pages") == 0) options.pages = true;
        else if (wcscmp(argv[i], L"--orders") == 0) options.orders = true;
        else if (wcscmp(argv[i], L"--pins") == 0) options.pins = true;
        else if (wcscmp(argv[i], L"--follow") == 0) options.follow = true;
        else if (wcscmp(argv[i], L"--dock") == 0) options.dock = true;
        else if (wcscmp(argv[i], L"--menus") == 0) options.menus = options.preview = true;  // with the same windows about
        else if (wcscmp(argv[i], L"--work") == 0) options.work = true;
        else if (wcscmp(argv[i], L"--files") == 0) options.files = true;
        else if (wcscmp(argv[i], L"--drop") == 0) options.drop = true;
        else if (wcscmp(argv[i], L"--marks") == 0) options.marks = options.preview = true;  // with the same windows about
        else if (wcscmp(argv[i], L"--reader") == 0) options.reader = options.work = true;
        else if (wcscmp(argv[i], L"--styled") == 0) options.styled = g_trayStyled = true;
        else if (wcscmp(argv[i], L"--buttons") == 0) options.icons = options.preview = g_trayStyled = g_trayButtons = true;
        else if (wcscmp(argv[i], L"--icons") == 0) options.icons = options.preview = g_trayStyled = true;  // with the same windows about
        else if (wcscmp(argv[i], L"--launch-control") == 0 || wcscmp(argv[i], L"--launch-process") == 0) {
            g_controlBare = wcscmp(argv[i], L"--launch-process") == 0;
            options.launch = true;
            g_controlWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        }
        else return wprintf(L"unknown option %s\n", argv[i]), 2;
    }
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return wprintf(L"%s is not there\n", path), 4;
    if (GetFileAttributesW((g_data + L"\\config.json").c_str()) == INVALID_FILE_ATTRIBUTES)
        return wprintf(L"no config.json in %s\n", data), 4;

    if (options.pins) {
        const std::wstring dll = path;
        const std::wstring folder = dll.substr(0, dll.find_last_of(L'\\'));
        if (_wcsicmp(dll.c_str() + folder.size() + 1, L"TbfShellTest_d.dll") != 0)
            return wprintf(L"--pins is for the test DLL: any other would change this computer's taskbar\n"), 4;
        g_pinShortcut = g_data + L"\\pin.lnk";
        g_oldShortcut = g_data + L"\\old.lnk";
        g_strangeShortcut = g_data + L"\\strange.lnk";
        g_otherShortcut = g_data + L"\\other.lnk";
        g_laterShortcut = g_data + L"\\later.lnk";
        g_neighbourShortcut = g_data + L"\\neighbour.lnk";
        g_runShortcut = g_data + L"\\run.lnk";
        g_linkedShortcut = g_data + L"\\linked.lnk";
        const std::wstring linked = folder + L"\\TbfOpen.linked.exe";  // the same file by another name
        if (!CreateHardLinkW(linked.c_str(), (folder + L"\\TbfOpen.exe").c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            return wprintf(L"could not make a second name for TbfOpen.exe\n"), 4;
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const bool made = MakeShortcut(g_pinShortcut, folder + L"\\TbfOpen.exe", kPinnedAppId) &&
                          MakeShortcut(g_oldShortcut, L"C:\\Windows\\notepad.exe", kPinnedAppId) &&
                          MakeShortcut(g_strangeShortcut, L"C:\\Windows\\notepad.exe", kPinnedAppId) &&
                          MakeShortcut(g_otherShortcut, folder + L"\\TbfOpen.exe", L"Some.Other.Program") &&
                          MakeShortcut(g_laterShortcut, folder + L"\\TbfOpen.exe", kLaterAppId) &&
                          MakeShortcut(g_neighbourShortcut, folder + L"\\TbfOpen.exe", L"TaskbarFolders.Folder.eight") &&
                          MakeShortcut(g_linkedShortcut, linked, kPinnedAppId) &&
                          MakeShortcut(g_runShortcut, folder + L"\\TbfOpen.exe", kPinnedAppId, L"--run open notepad.exe");
        if (com) CoUninitialize();
        if (!made) return wprintf(L"could not make the shortcuts to ask for\n"), 4;
    }

    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> adapter;
    if (!softwareHost && SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->EnumAdapters1(0, &adapter)))
        adapter.As(&g_adapter);

    if (options.launch) {
        // noop.exe is told the name through the environment, which every program started passes on.
        const std::wstring name = L"TaskbarFolders.LeakTest.Launched." + std::to_wstring(GetCurrentProcessId());
        g_launched = CreateSemaphoreW(nullptr, 0, LONG_MAX, name.c_str());
        if (!g_launched || !SetEnvironmentVariableW(L"TBF_TEST_LAUNCHED", name.c_str()))
            return wprintf(L"could not create the launch semaphore\n"), 4;
    }
    if (g_controlWake) {
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
        const std::wstring host = self;
        g_controlTargets[0] = host.substr(0, host.find_last_of(L'\\')) + L"\\noop.exe";
        g_controlTargets[1] = g_data + L"\\program.lnk";
        if (!CreateThread(nullptr, 0, ControlLauncher, nullptr, 0, nullptr))
            return wprintf(L"could not start the control launcher\n"), 4;
    }

    // Windows for the panel to find, as many as a busy desktop has, up in every run.
    HANDLE sourcesReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (options.preview) {
        if (!sourcesReady || !CreateThread(nullptr, 0, SourceWindows, sourcesReady, 0, nullptr) ||
            WaitForSingleObject(sourcesReady, 20000) != WAIT_OBJECT_0)
            return wprintf(L"could not make the windows to look at\n"), 4;
    }

    const HANDLE trayReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!trayReady || !CreateThread(nullptr, 0, Tray, trayReady, 0, nullptr) ||
        WaitForSingleObject(trayReady, 20000) != WAIT_OBJECT_0)
        return wprintf(L"could not make the stand-in taskbar\n"), 4;
    if ((options.styled || options.icons) && !g_trayStyled) return wprintf(L"could not style the stand-in taskbar\n"), 4;

    WatchModules();
    HostGraphics host;
    if (!host.Create(softwareHost)) return wprintf(L"could not set up the host's graphics objects\n"), 4;
    wprintf(softwareHost ? L"Host: holds software graphics objects; no graphics card driver in the process\n"
                         : L"Host: holds its own graphics objects, like explorer\n");

    int result = 0;
    if (cycles > 0) result = Cycles(path, cycles, options);
    if (rounds > 0) result = std::max(result, Reloads(path, rounds, options));
    if (g_wrong) {
        wprintf(L"RESULT: INVALID, the panel did not do what was asked %ld times\n", g_wrong);
        return 4;
    }
    wprintf(result == 0 ? L"RESULT: PASS\n" : L"RESULT: FAIL (%d)\n", result);
    if (g_ownFailure) return wprintf(L"our own code did not give everything back\n"), 3;
    return result;
}
