// Windows draws the list: the same component the taskbar asks, told what the taskbar would tell it
// about the program (CTaskListWnd::_GetJumpViewParams). Its interfaces are not published. An
// object is asked for by interface ID, and its functions are called by their place in its table,
// which is looked up by name for the DLL in use (common/jumplayout.h); where that is not known,
// none is called. That, and anything that fails here, ends in Jump::Failed, where the panel shows
// its own menu instead. This runs in TbfOpen.exe, never in explorer.
#include "jump.h"

#include <asyncinfo.h>
#include <eventtoken.h>
#include <inspectable.h>
#include <roapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <winstring.h>
#include <wrl/client.h>

#include <vector>

#include "../common/jumplayout.h"
#include "../common/pinned.h"
#include "../common/run.h"
#include "../common/util.h"
#include "../shell/apps.h"
#include "../shell/log.h"
#include "shortcut.h"

using Microsoft::WRL::ComPtr;

namespace tbf::jump {
namespace {

constexpr wchar_t kAppsFolder[] = L"shell:AppsFolder\\";
constexpr ULONGLONG kMostMs = 10 * 60 * 1000;  // the list is never waited on for longer
// How long it may take to come: the first one after sign-in takes a second and a half. The panel shows its own menu instead
// 2.5 s after it asked (kJumpWaitMs), our start included.
constexpr ULONGLONG kComesMs = 1900, kFrontMs = 500;

// The shell's application resolver again (see apps.cpp), for an answer only this list needs.
MIDL_INTERFACE("DE25675A-72DE-44b4-9373-05170450C140")
IResolverAnswers : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetAppIDForShortcut(IShellItem* item, PWSTR* appId) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAppIDForShortcutObject(IShellLinkW* link, IShellItem* item, PWSTR* appId) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAppIDForWindow(HWND window, PWSTR* appId, BOOL* pinningPrevented,
                                                        BOOL* explicitAppId, BOOL* embeddedShortcutValid) = 0;
};
constexpr CLSID kResolver = {0x660b90c8, 0x73a9, 0x4b58, {0x8c, 0xae, 0x35, 0x5b, 0x7f, 0x55, 0x34, 0x1b}};

bool IsListWindow(HWND window) {
    wchar_t type[64] = L"";
    GetClassNameW(window, type, ARRAYSIZE(type));
    return wcscmp(type, run::kListClass) == 0;
}

struct Point {  // Windows.Foundation.Point
    float x, y;
};

// Calls an unpublished method by its place in the object's table.
template <typename... Args>
HRESULT Call(void* object, int slot, Args... args) {
    using Function = HRESULT(STDMETHODCALLTYPE*)(void*, Args...);
    return reinterpret_cast<Function>((*static_cast<void***>(object))[slot])(object, args...);
}

bool EndsWith(const std::wstring& text, const wchar_t* end) {
    const size_t length = wcslen(end);
    return text.size() >= length && _wcsicmp(text.c_str() + text.size() - length, end) == 0;
}

std::wstring Take(PWSTR text) {
    std::wstring copy = text ? text : L"";
    CoTaskMemFree(text);
    return copy;
}

struct Program {
    std::wstring appId;     // what the taskbar would file it under
    std::wstring exe;       // empty for an installed app
    std::wstring shortcut;  // what the list's app row is named by, and what a pin of it copies
    bool hasArguments = false;
};

// The file name of a shortcut is the name shown for it.
std::wstring FileName(const std::wstring& name, const std::wstring& target) {
    std::wstring safe;
    for (const wchar_t c : name) safe += c < L' ' || wcschr(L"<>:\"/\\|?*", c) ? L' ' : c;
    if (safe.size() > 80) safe.resize(80);
    while (!safe.empty() && (safe.back() == L' ' || safe.back() == L'.')) safe.pop_back();
    if (!safe.empty()) return safe;
    const std::wstring leaf = target.substr(target.find_last_of(L'\\') + 1);
    return leaf.substr(0, leaf.find_last_of(L'.'));
}

// The name of its own that --resolve found for this item, if any: it has looked in the Start menu's
// list, which takes too long to do at a right-click.
std::wstring Found(const Request& request) {
    apps::Targets targets;
    targets.Load(request.data);
    Item item;
    item.target = request.target;
    item.args = request.args;
    const std::wstring appId = targets.Of(item).appId;
    return apps::Derived(appId) ? std::wstring() : appId;
}

// A program named directly has no shortcut; one is made for it, as pinning it would.
bool MakeShortcut(const Request& request, apps::Resolver& resolver, const std::wstring& found, Program& program) {
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link->SetPath(request.target.c_str())))
        return false;
    link->SetArguments(request.args.c_str());
    const std::wstring directory = request.workingDir.empty()
                                       ? request.target.substr(0, request.target.find_last_of(L'\\'))
                                       : request.workingDir;
    link->SetWorkingDirectory(directory.c_str());
    program.exe = request.target;
    program.hasArguments = !request.args.empty();
    program.appId = resolver.ForLink(link.Get(), request.target);
    if (!found.empty() && (program.appId.empty() || apps::Derived(program.appId))) program.appId = found;
    if (program.appId.empty()) return false;
    // A pin of it copies this shortcut, so the shortcut has to carry a name the program chose.
    ComPtr<IPropertyStore> store;
    if (!apps::Derived(program.appId) && SUCCEEDED(link.As(&store))) {
        constexpr PROPERTYKEY kAppIdKey = {
            {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
        PROPVARIANT value = {};  // only lent to the store, which copies it
        value.vt = VT_LPWSTR;
        value.pwszVal = program.appId.data();
        if (FAILED(store->SetValue(kAppIdKey, value)) || FAILED(store->Commit())) return false;
    }

    unsigned long long hash = 1469598103934665603ull;  // FNV-1a: one folder for each thing started
    for (const wchar_t c : request.target + L"\n" + request.args + L"\n" + request.workingDir)
        hash = (hash ^ c) * 1099511628211ull;
    wchar_t number[17] = {};
    swprintf_s(number, L"%016llx", hash);
    std::wstring path = request.data + L"\\jump";
    CreateDirectoryW(path.c_str(), nullptr);
    path += L"\\" + std::wstring(number);
    CreateDirectoryW(path.c_str(), nullptr);
    path += L"\\" + FileName(request.name, request.target) + L".lnk";
    ComPtr<IPersistFile> file;
    if (FAILED(link.As(&file)) || FAILED(file->Save(path.c_str(), TRUE))) return false;
    program.shortcut = path;
    return true;
}

// False for what is not a program: a folder, a document, a web page.
bool Identify(const Request& request, apps::Resolver& resolver, Program& program) {
    const size_t prefix = ARRAYSIZE(kAppsFolder) - 1;
    if (request.target.size() > prefix && _wcsnicmp(request.target.c_str(), kAppsFolder, prefix) == 0) {
        program.appId = request.target.substr(prefix);
        program.shortcut = request.name;
        return true;
    }
    if (EndsWith(request.target, L".exe")) return MakeShortcut(request, resolver, Found(request), program);
    if (!EndsWith(request.target, L".lnk")) return false;
    const shortcut::Shortcut read = shortcut::Read(request.target);
    program.exe = read.Program();
    if (program.exe.empty() && !read.target.empty()) return false;  // to a folder or a document
    program.appId = resolver.ForShortcut(request.target);
    program.shortcut = request.target;
    program.hasArguments = !request.args.empty() || read.hasArguments;
    if (program.appId.empty()) {  // an installed app the shell will not name from its shortcut
        program.appId = read.appId;
        if (program.appId.find(L'!') != std::wstring::npos) program.shortcut = request.name;
    }
    // Named only by its path here, but by a name of its own in the Start menu: as for its program.
    const std::wstring found = Found(request);
    if (!found.empty() && !program.exe.empty() && apps::Derived(program.appId)) {
        Request direct = request;
        direct.target = program.exe;
        return MakeShortcut(direct, resolver, found, program);
    }
    return !program.appId.empty();
}

// The program's windows: the same matching as the panel's bar and pictures. One found only by its
// program file, under an identity its shortcut does not carry, has the list filed where it is.
std::vector<HWND> WindowsOfProgram(Program& program) {
    const std::vector<apps::Window> open = apps::OpenWindows();
    const apps::Identity identity = apps::Filed(program.exe, program.appId, program.hasArguments);
    std::vector<HWND> found = apps::WindowsOf(identity, open);
    if (!found.empty() && apps::Derived(program.appId))
        for (const apps::Window& window : open)
            if (window.handle == found.front() && !window.appId.empty()) program.appId = window.appId;
    return found;
}

// 1 pinned, 0 not, -1 cannot tell.
int Pinned(const std::wstring& appId) {
    pinned::List list;
    bool found = false;
    if (FAILED(list.Open()) || !list.Each([&](PCIDLIST_ABSOLUTE, const std::wstring& identity) {
            found = _wcsicmp(identity.c_str(), appId.c_str()) == 0;
            return found;
        }))
        return -1;
    return found ? 1 : 0;
}

// Hears from the list. Lives as long as the process, so it needs no counting.
struct Handler : IUnknown {
    bool* heard = nullptr;
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (iid == __uuidof(IMarshal) || iid == __uuidof(INoMarshal)) return *out = nullptr, E_NOINTERFACE;
        *out = this;
        return S_OK;
    }
    virtual HRESULT STDMETHODCALLTYPE Invoke(void*, HSTRING) {
        if (heard) *heard = true;
        return S_OK;
    }
};

HSTRING Text(const std::wstring& value) {  // ended with the process
    HSTRING text = nullptr;
    WindowsCreateString(value.c_str(), static_cast<UINT32>(value.size()), &text);
    return text;
}

ComPtr<IUnknown> Make(const wchar_t* name, const IID& iid) {
    ComPtr<IInspectable> object;
    ComPtr<IUnknown> wanted;
    const HSTRING className = Text(name);
    if (SUCCEEDED(RoActivateInstance(className, &object)))
        object->QueryInterface(iid, reinterpret_cast<void**>(wanted.GetAddressOf()));
    WindowsDeleteString(className);
    return wanted;
}

void Pump(DWORD ms) {
    MsgWaitForMultipleObjects(0, nullptr, FALSE, ms, QS_ALLINPUT);
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
}

bool Completed(const ComPtr<IUnknown>& operation) {
    ComPtr<IAsyncInfo> info;
    if (!operation || FAILED(operation.As(&info))) return false;
    AsyncStatus status = AsyncStatus::Started;
    for (const ULONGLONG start = GetTickCount64(); GetTickCount64() - start < 5000;) {
        if (FAILED(info->get_Status(&status)) || status != AsyncStatus::Started) break;
        Pump(5);
    }
    return status == AsyncStatus::Completed;
}

bool Tell(const Request& request, run::Jump what) {
    DWORD_PTR answer = 0;
    return SendMessageTimeoutW(request.panel, run::kJumpMessage, request.token, static_cast<LPARAM>(what),
                               SMTO_ABORTIFHUNG, 3000, &answer) &&
           answer;
}

// The list closes for a press on one of its rows, a press elsewhere and Esc alike, and says the same
// of each. Which it was shows in what was pressed, and where.
class Input {
public:
    explicit Input(const RECT& list) : list_(list), held_(Held()) {}
    void Look() {
        const bool held = Held();
        if (held && !held_) {
            POINT cursor = {};
            GetCursorPos(&cursor);
            inside_ = PtInRect(&list_, cursor) != FALSE;
        }
        held_ = held;
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8001) escaped_ = true;
        if (GetAsyncKeyState(VK_RETURN) & 0x8001) entered_ = true;
    }
    run::Jump What() const {
        if (escaped_) return run::Jump::Escaped;
        return inside_ || entered_ ? run::Jump::Chosen : run::Jump::Away;
    }

private:
    static bool Held() { return (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON)) & 0x8000; }
    const RECT list_;
    bool held_;
    bool inside_ = false, escaped_ = false, entered_ = false;
};

// What Taskbar passes as TargetAppIdIsExplicit: for a running app, the resolver's word on whether
// its window's name is one the app chose. With no window to ask about, only a packaged app's name
// is known to be.
bool NamedItself(const std::vector<HWND>& windows, const std::wstring& appId) {
    ComPtr<IResolverAnswers> resolver;
    PWSTR found = nullptr;
    BOOL prevented = FALSE, chosen = FALSE, embedded = FALSE;
    if (!windows.empty() &&
        SUCCEEDED(CoCreateInstance(kResolver, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&resolver))) &&
        SUCCEEDED(resolver->GetAppIDForWindow(windows.front(), &found, &prevented, &chosen, &embedded))) {
        CoTaskMemFree(found);
        return chosen != FALSE;
    }
    return appId.find(L'!') != std::wstring::npos && appId.find(L'\\') == std::wstring::npos;
}

bool ShowList(const Request& request) {
    const ULONGLONG asked = GetTickCount64();
    apps::Resolver resolver;
    Program program;
    if (!Identify(request, resolver, program) || program.appId.empty()) return false;
    const std::vector<HWND> windows = WindowsOfProgram(program);
    const int pinned = Pinned(program.appId);

    const ComPtr<IUnknown> wrapper = Make(jumplist::kWrapperClass, jumplist::kWrapperId);
    const ComPtr<IUnknown> params = Make(jumplist::kParamsClass, jumplist::kParamsId);
    jumplist::Layout places;
    if (!wrapper || !params || !jumplist::Places(request.data, wrapper.Get(), params.Get(), places)) {
        Log(L"jump list: not available, or where its functions are is not known for this Windows build");
        return false;
    }
    void* const p = params.Get();
    const auto set = [&](jumplist::Param which, auto value) {
        return Call(p, static_cast<int>(places.params[which]), value);
    };
    HRESULT hr = set(jumplist::AppId, Text(program.appId));
    if (SUCCEEDED(hr))
        hr = set(jumplist::AppIdIsExplicit, static_cast<unsigned char>(NamedItself(windows, program.appId)));
    if (SUCCEEDED(hr)) hr = set(jumplist::TargetPath, Text(program.shortcut));
    const Point at = {static_cast<float>(request.at.x), static_cast<float>(request.at.y)};
    if (SUCCEEDED(hr)) hr = set(jumplist::Position, at);
    if (SUCCEEDED(hr)) hr = set(jumplist::HorizontalAlign, 1);  // centred on the point
    if (SUCCEEDED(hr)) hr = set(jumplist::VerticalAlign, 2);    // above it
    if (SUCCEEDED(hr)) hr = set(jumplist::ShowActivate, static_cast<unsigned char>(1));  // with the app's own row
    // Windows' list of installed apps names most programs. For one it does not have (a program on
    // another drive, say) the row is left out unless a name is given.
    ComPtr<IShellItem> listed;
    if (SUCCEEDED(hr) && FAILED(SHCreateItemFromParsingName((kAppsFolder + program.appId).c_str(), nullptr,
                                                            IID_PPV_ARGS(&listed))))
        hr = set(jumplist::DisplayName, Text(request.name));
    // What the row that closes does: nothing to close, one window, or all of them.
    const int closing = windows.empty() ? 0 : (windows.size() == 1 ? 1 : 3);
    if (SUCCEEDED(hr)) hr = set(jumplist::CloseMode, closing);
    if (SUCCEEDED(hr) && closing == 1) hr = set(jumplist::TargetWindow, windows.front());
    if (SUCCEEDED(hr)) hr = set(jumplist::TargetMonitor, MonitorFromPoint(request.at, MONITOR_DEFAULTTONEAREST));
    if (SUCCEEDED(hr) && pinned >= 0) hr = set(jumplist::PinMode, pinned ? 2 : 1);  // Unpin, or Pin
    if (SUCCEEDED(hr)) hr = set(jumplist::Surface, 3);  // as the taskbar's buttons
    if (SUCCEEDED(hr)) hr = set(jumplist::Method, 1);   // by the mouse
    if (FAILED(hr)) return false;

    static bool shown, dismissed, cancelled;
    static Handler handlers[3];
    handlers[0].heard = &shown;
    handlers[1].heard = &dismissed;
    handlers[2].heard = &cancelled;
    EventRegistrationToken tokens[3] = {};
    const auto member = [&](int which) { return static_cast<int>(places.members[which]); };
    const auto forget = [&] {
        for (int i = 0; i < 3; ++i) Call(wrapper.Get(), member(jumplist::RemoveShown + 2 * i), tokens[i]);
    };
    for (int i = 0; i < 3; ++i)  // shown, dismissed, called off
        if (FAILED(Call(wrapper.Get(), member(jumplist::AddShown + 2 * i), static_cast<IUnknown*>(&handlers[i]),
                        &tokens[i])))
            return false;

    ComPtr<IUnknown> operation;
    if (FAILED(Call(wrapper.Get(), member(jumplist::Ensure), operation.GetAddressOf())) || !Completed(operation))
        return false;
    operation.Reset();
    if (FAILED(Call(wrapper.Get(), member(jumplist::Show), p, operation.GetAddressOf())) || !Completed(operation))
        return false;

    // The list takes the foreground; its window is what a press has to be inside. One that Windows
    // would not give the foreground (the user busy elsewhere) is called off soon.
    for (ULONGLONG until = asked + kComesMs, late = 0; !cancelled && !IsListWindow(GetForegroundWindow()); Pump(10)) {
        const ULONGLONG now = GetTickCount64();
        if (shown && !late) late = until = now + kFrontMs;
        if (now >= until || !IsWindowVisible(request.panel)) break;
    }
    for (int i = 0; i < 20 && !shown && !cancelled; ++i) Pump(10);  // and is where it stays
    const HWND list = GetForegroundWindow();
    RECT bounds = {};
    if (cancelled || !IsListWindow(list) || !GetWindowRect(list, &bounds)) {
        operation.Reset();
        if (!cancelled && SUCCEEDED(Call(wrapper.Get(), member(jumplist::Dismiss), operation.GetAddressOf())))
            Completed(operation);
        forget();
        Log(L"jump list: did not come to the front, for %s", program.appId.c_str());
        return false;
    }
    Input input(bounds);
    Log(L"jump list: up for %s (%zu windows, pinned %d), at %ld,%ld - %ld,%ld", program.appId.c_str(), windows.size(),
        pinned, bounds.left, bounds.top, bounds.right, bounds.bottom);
    bool wanted = Tell(request, run::Jump::Shown);
    for (const ULONGLONG start = GetTickCount64(); wanted && !dismissed && !cancelled;) {
        Pump(10);
        input.Look();
        wanted = IsWindow(request.panel) && IsWindowVisible(request.panel) && GetTickCount64() - start < kMostMs;
    }
    if (!dismissed && !cancelled) {  // the panel closed under it
        operation.Reset();
        if (SUCCEEDED(Call(wrapper.Get(), member(jumplist::Dismiss), operation.GetAddressOf()))) Completed(operation);
    } else {
        input.Look();
        const run::Jump what = input.What();
        Log(L"jump list: closed (%s)", what == run::Jump::Chosen  ? L"a row"
                                       : what == run::Jump::Escaped ? L"Esc"
                                                                    : L"a press elsewhere");
        Tell(request, what);
    }
    forget();
    Pump(100);  // what was chosen goes on its way before we end
    return true;
}

}  // namespace

Known Identified(const Request& request) {
    apps::Resolver resolver;
    Program program;
    if (!Identify(request, resolver, program)) return {};
    WindowsOfProgram(program);  // an open one knows it better
    return {program.appId, program.exe};
}

void Show(const Request& request) {
    bool done = false;
    __try {
        done = ShowList(request);
    } __except (EXCEPTION_EXECUTE_HANDLER) {  // an unpublished interface is not what it was
        Log(L"jump list: fault 0x%08lX", GetExceptionCode());
    }
    if (!done) Tell(request, run::Jump::Failed);
}

}  // namespace tbf::jump
