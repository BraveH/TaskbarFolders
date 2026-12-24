#include "apps.h"

#include <appmodel.h>
#include <dwmapi.h>
#include <propsys.h>
#include <shellapi.h>
#include <shlobj.h>

#include <atomic>
#include <memory>
#include <string_view>

#include "../common/run.h"
#include "../common/util.h"

using Microsoft::WRL::ComPtr;

namespace tbf::apps {

#ifdef TBF_TEST
bool g_keepResolverAnswers = false;
#endif

namespace {

// Explorer's own answer to "which taskbar button is this?"; not in the SDK.
MIDL_INTERFACE("DE25675A-72DE-44b4-9373-05170450C140")
IApplicationResolver : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetAppIDForShortcut(IShellItem* item, PWSTR* appId) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAppIDForShortcutObject(IShellLinkW* link, IShellItem* item, PWSTR* appId) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAppIDForWindow(HWND window, PWSTR* appId, BOOL* pinningPrevented,
                                                        BOOL* explicitAppId, BOOL* embeddedShortcutValid) = 0;
};
constexpr CLSID kResolver = {0x660b90c8, 0x73a9, 0x4b58, {0x8c, 0xae, 0x35, 0x5b, 0x7f, 0x55, 0x34, 0x1b}};

std::wstring Take(PWSTR text) {
    std::wstring copy = text ? text : L"";
#ifdef TBF_TEST
    if (g_keepResolverAnswers) return copy;
#endif
    CoTaskMemFree(text);
    return copy;
}

// PKEY_AppUserModel_ID
constexpr PROPERTYKEY kAppIdKey = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
constexpr wchar_t kAppsFolder[] = L"shell:AppsFolder\\";

bool Same(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool EndsWith(const std::wstring& text, const wchar_t* end) {
    const size_t length = wcslen(end);
    return text.size() >= length && _wcsicmp(text.c_str() + text.size() - length, end) == 0;
}

// Whether the taskbar would show a button for a window.
bool HasButton(HWND window) {
    if (!IsWindowVisible(window)) return false;
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!(style & WS_EX_APPWINDOW) &&
        ((style & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) || GetWindow(window, GW_OWNER)))
        return false;
    DWORD cloaked = 0;  // hidden by the system: another virtual desktop, a suspended app
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    wchar_t title[2] = {};
    return InternalGetWindowText(window, title, ARRAYSIZE(title)) > 0;
}

// What the taskbar files each window under. The resolver keeps two small blocks for every thread
// that ever creates one and never frees them, and the DLL's own threads come and go with it (the
// reload test caught this). So it is asked on the thread pool's persistent thread, which lasts as
// long as the process does. There is one such thread for all of explorer, so it is not waited for
// long: a panel that hangs would be far worse than those two blocks.
constexpr DWORD kPoolMs = 100;  // a pass takes a few
constexpr DWORD kSlowMs = 400;  // the first ever has the resolver to load

// The asker's, who waits until the pool's thread has let go of it: so nothing of ours is running there
// when the DLL leaves. Only an answer that takes far too long is left behind, to the thread that is on
// it (Abandoned), with a hold on the DLL that ends when it does.
struct Question {
    enum State { Asked, Taken, Done, Withdrawn, Abandoned };
    explicit Question(const std::vector<HWND>& about) : windows(about), appIds(about.size()) {}
    ~Question() {
        if (answered) CloseHandle(answered);
    }
    const std::vector<HWND> windows;
    std::vector<std::wstring> appIds;  // one each, in the same order
    const HANDLE answered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<int> state{Asked};
    bool good = false;
    HMODULE self = nullptr;

    bool Turn(int from, int to) { return state.compare_exchange_strong(from, to); }
};

std::atomic<bool> g_leftBehind{false};  // there is one: no other is asked meanwhile
std::atomic<bool> g_unusable{false};    // it faulted once: Windows' code is not what was expected

void Answer(Question& question) {
    Resolver resolver;
    for (size_t i = 0; i < question.windows.size(); ++i)
        question.appIds[i] = resolver.ForWindow(question.windows[i]);
}

// The resolver is not published: should a Windows update change it under the same name, a fault in it
// must not take explorer along.
bool AnswerSafely(Question& question) {
    __try {
        Answer(question);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_unusable = true;
        return false;
    }
}

void CALLBACK AskResolver(PTP_CALLBACK_INSTANCE instance, void* context, PTP_WORK) {
    Question* const question = static_cast<Question*>(context);
    if (!question->Turn(Question::Asked, Question::Taken)) return;  // withdrawn
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(com) || com == RPC_E_CHANGED_MODE) question->good = AnswerSafely(*question);
    if (SUCCEEDED(com)) CoUninitialize();
    if (question->Turn(Question::Taken, Question::Done)) {
        SetEvent(question->answered);
        return;
    }
    FreeLibraryWhenCallbackReturns(instance, question->self);
    delete question;
    g_leftBehind = false;
}

// Leaves the question to the thread that is on it. False if that has just answered after all.
bool Abandon(Question& question) {
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&g_leftBehind),
                            &question.self))
        return false;
    g_leftBehind = true;
    if (question.Turn(Question::Taken, Question::Abandoned)) return true;
    g_leftBehind = false;
    FreeLibrary(question.self);
    return false;
}

std::vector<std::wstring> AppIds(const std::vector<HWND>& windows) {
    if (windows.empty() || g_unusable || g_leftBehind) return std::vector<std::wstring>(windows.size());
    auto question = std::make_unique<Question>(windows);
    TP_CALLBACK_ENVIRON environment;
    InitializeThreadpoolEnvironment(&environment);
    SetThreadpoolCallbackPersistent(&environment);
    const PTP_WORK work =
        question->answered ? CreateThreadpoolWork(AskResolver, question.get(), &environment) : nullptr;
    DestroyThreadpoolEnvironment(&environment);
    if (work) SubmitThreadpoolWork(work);
    bool good = false;
    if (!work) {
        good = AnswerSafely(*question);
    } else if (WaitForSingleObject(question->answered, kPoolMs) != WAIT_OBJECT_0 &&
               question->Turn(Question::Asked, Question::Withdrawn)) {
        // The pool's thread never got to it: off the queue, and answered from here, which costs the two
        // blocks, once for this thread.
        WaitForThreadpoolWorkCallbacks(work, TRUE);
        good = AnswerSafely(*question);
    } else if (WaitForSingleObject(question->answered, kSlowMs) != WAIT_OBJECT_0 && Abandon(*question)) {
        question.release();
        CloseThreadpoolWork(work);  // gone once the callback is
        return std::vector<std::wstring>(windows.size());  // a window then goes by what it says of itself
    } else {
        WaitForThreadpoolWorkCallbacks(work, FALSE);  // for the last few steps after it said so
        good = question->good;
    }
    if (work) CloseThreadpoolWork(work);
    return good ? std::move(question->appIds) : std::vector<std::wstring>(windows.size());
}

Window Describe(HWND window, const std::wstring& appId) {
    Window found = {window};
    found.appId = appId;
    ComPtr<IPropertyStore> store;
    if (found.appId.empty() && SUCCEEDED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store)))) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(store->GetValue(kAppIdKey, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
            found.appId = value.pwszVal;
        PropVariantClear(&value);
    }
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process)) {
        wchar_t path[MAX_PATH] = {};
        DWORD length = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(handle, 0, path, &length)) found.exe.assign(path, length);
        if (found.appId.empty()) {  // an installed (packaged) app, whose windows need not say
            wchar_t id[APPLICATION_USER_MODEL_ID_MAX_LENGTH] = {};
            UINT32 size = ARRAYSIZE(id);
            if (GetApplicationUserModelId(handle, &size, id) == ERROR_SUCCESS) found.appId = id;
        }
        CloseHandle(handle);
    }
    return found;
}

BOOL CALLBACK Collect(HWND window, LPARAM into) {
    if (HasButton(window)) reinterpret_cast<std::vector<HWND>*>(into)->push_back(window);
    return TRUE;
}

}  // namespace

bool Derived(const std::wstring& appId) {
    return !appId.empty() && (appId[0] == L'{' || appId.find(L":\\") == 1);
}

Identity Filed(const std::wstring& exe, const std::wstring& appId, bool hasArguments) {
    return {hasArguments && !appId.empty() && !Derived(appId) ? std::wstring() : exe, appId};
}

std::wstring Key(const Item& item) {
    std::wstring key = item.target;
    if (!item.args.empty()) key += L"\x1f" + item.args;
    for (wchar_t& c : key)
        if (c == L'\t' || c == L'\r' || c == L'\n') c = L' ';
    return key;
}

IUnknown* Resolver::Get() {
    if (!tried_) {
        tried_ = true;
        ComPtr<IApplicationResolver> created;
        // Unpublished, but known by one interface identity since Windows 10. Were Windows to change
        // what it offers, it would answer to another, this request would fail, and matching would go
        // by what windows and shortcuts say of themselves. So no build number is asked for.
        if (SUCCEEDED(CoCreateInstance(kResolver, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&created))))
            resolver_ = created.Get();
    }
    return resolver_.Get();
}

std::wstring Resolver::ForWindow(HWND window) {
    const auto resolver = static_cast<IApplicationResolver*>(Get());
    PWSTR appId = nullptr;
    BOOL prevented = FALSE, chosen = FALSE, embedded = FALSE;
    if (!resolver || FAILED(resolver->GetAppIDForWindow(window, &appId, &prevented, &chosen, &embedded))) return L"";
    return Take(appId);
}

std::wstring Resolver::ForShortcut(const std::wstring& path) {
    const auto resolver = static_cast<IApplicationResolver*>(Get());
    ComPtr<IShellItem> item;
    PWSTR appId = nullptr;
    if (!resolver || FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
        FAILED(resolver->GetAppIDForShortcut(item.Get(), &appId)))
        return L"";
    return Take(appId);
}

std::wstring Resolver::ForLink(IShellLinkW* link, const std::wstring& program) {
    const auto resolver = static_cast<IApplicationResolver*>(Get());
    ComPtr<IShellItem> item;
    PWSTR appId = nullptr;
    if (!resolver || FAILED(SHCreateItemFromParsingName(program.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
        FAILED(resolver->GetAppIDForShortcutObject(link, item.Get(), &appId)))
        return L"";
    return Take(appId);
}

std::wstring Resolver::ForProgram(const std::wstring& exe, const std::wstring& args, const std::wstring& workingDir) {
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link->SetPath(exe.c_str())))
        return L"";
    link->SetArguments(args.c_str());
    link->SetWorkingDirectory((workingDir.empty() ? exe.substr(0, exe.find_last_of(L'\\')) : workingDir).c_str());
    return ForLink(link.Get(), exe);
}

void Settle() {
    for (int i = 0; i < 500 && g_leftBehind; ++i) Sleep(20);
}

std::vector<Window> OpenWindows() {
    std::vector<HWND> handles;
    EnumWindows(Collect, reinterpret_cast<LPARAM>(&handles));
    const std::vector<std::wstring> appIds = AppIds(handles);
    std::vector<Window> windows;
    windows.reserve(handles.size());
    for (size_t i = 0; i < handles.size(); ++i) windows.push_back(Describe(handles[i], appIds[i]));
    return windows;
}

std::vector<HWND> WindowsOf(const Identity& identity, const std::vector<Window>& windows) {
    std::vector<HWND> found;
    if (!identity.appId.empty())
        for (const Window& window : windows)
            if (Same(window.appId, identity.appId)) found.push_back(window.handle);
    if (found.empty() && !identity.exe.empty()) {
        // By its program file. A window that chose a name of its own, other than the item's, is
        // something else to the taskbar (a web app in a browser, another profile): not claimed.
        const bool any = identity.appId.empty() || Derived(identity.appId);
        for (const Window& window : windows)
            if (Same(window.exe, identity.exe) && (any || window.appId.empty() || Derived(window.appId)))
                found.push_back(window.handle);
    }
    return found;
}

size_t Buttons() {
    std::vector<HWND> handles;
    EnumWindows(Collect, reinterpret_cast<LPARAM>(&handles));
    size_t all = handles.size();  // in whatever order: which is in front makes no difference
    for (const HWND handle : handles) all += reinterpret_cast<size_t>(handle) * 2654435761u;
    return all;
}

Running::Running(const std::vector<Window>& windows) {
    for (const Window& window : windows) {
        if (!window.appId.empty()) appIds_.insert(window.appId);
        if (window.exe.empty()) continue;
        programs_.insert(window.exe);
        if (window.appId.empty() || Derived(window.appId)) plain_.insert(window.exe);
    }
}

bool Running::Has(const Identity& identity) const {
    if (!identity.appId.empty() && appIds_.count(identity.appId)) return true;
    if (identity.exe.empty()) return false;
    const bool any = identity.appId.empty() || Derived(identity.appId);
    return (any ? programs_ : plain_).count(identity.exe) != 0;
}

bool Targets::Load(const std::wstring& dataDirectory) {
    const std::wstring path = dataDirectory + L"\\" + run::kTargetsFile;
    WIN32_FILE_ATTRIBUTE_DATA about = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &about) || about.nFileSizeHigh ||
        about.nFileSizeLow > (1u << 20))
        return false;
    const unsigned long long written =
        (static_cast<unsigned long long>(about.ftLastWriteTime.dwHighDateTime) << 32) |
        about.ftLastWriteTime.dwLowDateTime;
    if (written == written_) return false;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    std::wstring text(about.nFileSizeLow / sizeof(wchar_t), L'\0');
    DWORD read = 0;
    const BOOL ok = ReadFile(file, text.data(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), &read, nullptr);
    CloseHandle(file);
    if (!ok) return false;
    text.resize(read / sizeof(wchar_t));
    written_ = written;
    links_.clear();
    // One line a shortcut: path, program, AppUserModelID, apart by tabs.
    for (size_t start = 0; start < text.size();) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        // Within the line: searching on to the end of the file would take a file without tabs ages.
        const std::wstring_view line(text.data() + start, end - start);
        const size_t first = line.find(L'\t');
        const size_t second = first == std::wstring_view::npos ? first : line.find(L'\t', first + 1);
        if (second != std::wstring_view::npos)
            links_[std::wstring(line.substr(0, first))] = {std::wstring(line.substr(first + 1, second - first - 1)),
                                                           std::wstring(line.substr(second + 1))};
        start = end + 1;
    }
    return true;
}

Identity Targets::Of(const Item& item) const {
    if (item.isFolder) return {};
    if (item.target.size() > ARRAYSIZE(kAppsFolder) - 1 &&
        CompareStringOrdinal(item.target.c_str(), ARRAYSIZE(kAppsFolder) - 1, kAppsFolder, -1, TRUE) == CSTR_EQUAL)
        return {L"", item.target.substr(ARRAYSIZE(kAppsFolder) - 1)};
    const auto line = links_.find(Key(item));
    if (line != links_.end()) return line->second;
    if (EndsWith(item.target, L".exe")) return {item.target, L""};  // not asked about yet
    return {};
}

}  // namespace tbf::apps
