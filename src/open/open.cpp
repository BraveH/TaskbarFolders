// TbfOpen.exe: what a folder's pin points at. Its click normally never gets this far, because the
// hook answers it inside explorer. It runs when the hook is not there (after a restart of
// explorer, or before anything loaded it): it loads the DLL and asks the panel to open. If folders
// cannot load, it shows the folder as an ordinary menu instead.
//
//   TbfOpen.exe --open <folder id>
//   TbfOpen.exe --appid <AppUserModelID>
//
// "Open everything in it" in the list Windows shows for a right click on the pin comes here too:  --all <AppUserModelID>
//
// It also starts what is chosen in the panel, so that explorer never calls the shell for that itself
// (see common\run.h):
//
//   TbfOpen.exe --run <open|runas|show> <target> <arguments> <working directory> [--from-dock]
//
// And it asks what the taskbar files each program and shortcut of the folders under, so that the panel
// can tell which windows are theirs:  TbfOpen.exe --resolve <data directory>
// And it shows the taskbar's right-click list for an item of a folder:  --jump  (common\run.h, jump.h)
// And it does the panel's other work outside explorer, as common\run.h says: --edit changes the folders
// (change.h), --open-all starts everything in one, --list reads a directory (list.h), --spots finds the
// folders' buttons on the taskbar (spots.h).
#include <windows.h>

#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <uiautomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "../common/inject.h"
#include "../common/product.h"
#include "../common/run.h"
#include "../common/state.h"
#include "../common/taskbar.h"
#include "../common/util.h"
#include "../common/words.h"
#include "../shell/apps.h"
#include "../shell/config.h"
#include "../shell/edit.h"
#include "../shell/log.h"
#include "change.h"
#include "dock.h"
#include "drop.h"
#include "entries.h"
#include "jump.h"
#include "files.h"
#include "list.h"
#include "manager.h"
#include "patience.h"
#include "pinask.h"
#include "shortcut.h"
#include "spots.h"

using tbf::words::Say;

namespace {

std::wstring DirectoryOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L'\\');
    // Only for something that looks like a file on a drive or a share.
    return slash != std::wstring::npos && path.find(L":\\") != std::wstring::npos ? path.substr(0, slash)
                                                                               : std::wstring();
}

// Where a shortcut leads, or the path itself.
std::wstring LinkTarget(const std::wstring& path) {
    if (path.size() < 4 || _wcsicmp(path.c_str() + path.size() - 4, L".lnk") != 0) return path;
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    wchar_t target[MAX_PATH] = {};
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(file->Load(path.c_str(), STGM_READ)) ||
        link->GetPath(target, ARRAYSIZE(target), nullptr, 0) != S_OK || !target[0])
        return path;
    return target;
}

// The directory of a live folder may be told by a variable's name.
std::wstring Real(const std::wstring& path) {
    if (path.find(L'%') == std::wstring::npos || tbf::list::There(path)) return path;
    const std::wstring told = tbf::list::PathOf(path);
    return tbf::list::There(told) ? told : path;
}

bool g_fromDock;       // of RustyFiles: folders are shown by that then, not by File Explorer
std::wstring g_data;  // the data directory

// The file manager that is to show folders, read when something is first started.
const tbf::FileManager& Chosen() {
    static const tbf::FileManager chosen = [] {
        tbf::ConfigStore store;
        const std::shared_ptr<const tbf::Config> config = store.Load(g_data);
        return config ? config->settings.fileManager : tbf::FileManager();
    }();
    return chosen;
}

// Has the RustyFiles whose Dock is there show a folder, or a file in its folder: as the Dock itself does it.
bool ShowInRustyFiles(const std::wstring& what) {
    const std::wstring program = tbf::dock::Program();
    if (program.empty()) return false;
    std::wstring line = L"\"" + program + L"\"";
    tbf::run::Append(line, what);
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        tbf::Log(L"launch: could not start %s (%lu)", program.c_str(), GetLastError());
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

// What a file manager is to be given for a folder: its path, or the name of one of the two others that RustyFiles can show.
// Nothing if `target` is not a folder, or not one that leads there.
std::wstring FolderIn(const std::wstring& target) {
    const auto directory = [](const std::wstring& path) {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
    };
    PIDLIST_ABSOLUTE item = nullptr;
    if (target.size() > 4 && _wcsicmp(target.c_str() + target.size() - 4, L".lnk") == 0) {
        Microsoft::WRL::ComPtr<IShellLinkW> link;
        Microsoft::WRL::ComPtr<IPersistFile> file;
        if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&file)) ||
            FAILED(file->Load(target.c_str(), STGM_READ)) || link->GetIDList(&item) != S_OK)
            return std::wstring();
    } else if (_wcsnicmp(target.c_str(), L"shell:AppsFolder\\", 17) == 0) {
        return std::wstring();  // an app
    } else if (_wcsnicmp(target.c_str(), L"shell:", 6) == 0 || target.compare(0, 2, L"::") == 0) {
        if (FAILED(SHParseDisplayName(target.c_str(), nullptr, &item, 0, nullptr))) return std::wstring();
    } else {
        const std::wstring path = Real(target);
        return directory(path) ? path : std::wstring();
    }
    std::wstring found;
    PWSTR path = nullptr;
    if (SUCCEEDED(SHGetNameFromIDList(item, SIGDN_FILESYSPATH, &path)) && directory(path)) found = path;
    CoTaskMemFree(path);
    for (const auto& [known, name] : {std::pair(FOLDERID_RecycleBinFolder, L"shell:RecycleBinFolder"), std::pair(FOLDERID_ComputerFolder, L"shell:MyComputerFolder")}) {
        PIDLIST_ABSOLUTE place = nullptr;
        if (found.empty() && SUCCEEDED(SHGetKnownFolderIDList(known, 0, nullptr, &place)) && ILIsEqual(item, place)) found = name;
        ILFree(place);
    }
    ILFree(item);
    return found;
}

void ShowInExplorer(const std::wstring& path) {
    const std::wstring target = LinkTarget(path);
    if (g_fromDock ? ShowInRustyFiles(L"/select," + target) : tbf::manager::Show(Chosen(), target)) return;
    PIDLIST_ABSOLUTE item = nullptr;
    HRESULT hr = SHParseDisplayName(target.c_str(), nullptr, &item, 0, nullptr);
    if (SUCCEEDED(hr)) hr = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    ILFree(item);
    if (FAILED(hr)) tbf::Log(L"launch: could not show %s (0x%08lX)", target.c_str(), hr);
}

// The window about a file is this process's own, so it stays for as long as that is there.
void ShowProperties(const std::wstring& path) {
    SHELLEXECUTEINFOW info = {sizeof(info)};
    info.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"properties";
    info.lpFile = path.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) return tbf::Log(L"launch: no properties of %s (%lu)", path.c_str(), GetLastError());
    const auto open = [] {
        bool found = false;
        EnumWindows(
            [](HWND window, LPARAM found) -> BOOL {
                DWORD process = 0;
                GetWindowThreadProcessId(window, &process);
                if (process != GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
                *reinterpret_cast<bool*>(found) = true;
                return FALSE;
            },
            reinterpret_cast<LPARAM>(&found));
        return found;
    };
    bool seen = false;
    for (const ULONGLONG began = GetTickCount64(); seen || GetTickCount64() - began < 10000;) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (open()) seen = true;
        else if (seen) return;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 200, QS_ALLINPUT);
    }
}

// Ends the programs that have these windows, as "End task" does: without asking them. Never the shell, nor the one that has
// the frames of all the apps from the store, but the app in the frame.
void End(const wchar_t* const* windows, int count) {
    DWORD shell = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shell);
    for (int i = 0; i < count; ++i) {
        wchar_t* rest = nullptr;
        HWND window = reinterpret_cast<HWND>(static_cast<INT_PTR>(wcstoll(windows[i], &rest, 10)));
        const DWORD said = *rest == L':' ? wcstoul(rest + 1, nullptr, 10) : 0;
        DWORD process = 0;
        wchar_t name[64] = {};
        GetWindowThreadProcessId(window, &process);
        if (!process || process != said) continue;  // another window by now
        if (GetClassNameW(window, name, ARRAYSIZE(name)) && wcscmp(name, L"ApplicationFrameWindow") == 0) {
            const DWORD frame = process;
            window = FindWindowExW(window, nullptr, L"Windows.UI.Core.CoreWindow", nullptr);
            process = 0;
            if (window) GetWindowThreadProcessId(window, &process);
            if (process == frame) continue;
        }
        if (process <= 4 || process == shell || process == GetCurrentProcessId()) continue;
        const HANDLE handle = OpenProcess(PROCESS_TERMINATE, FALSE, process);
        if (!handle || !TerminateProcess(handle, 1)) tbf::Log(L"launch: could not end %lu (%lu)", process, GetLastError());
        if (handle) CloseHandle(handle);
    }
}

void Start(const wchar_t* verb, const std::wstring& target, const std::wstring& arguments,
           const std::wstring& workingDir) {
    AllowSetForegroundWindow(ASFW_ANY);  // hand on the foreground we were given
    if (wcscmp(verb, tbf::run::kShow) == 0) return ShowInExplorer(target);
    if (wcscmp(verb, tbf::run::kProperties) == 0) return ShowProperties(target);
    const bool runs = wcscmp(verb, tbf::run::kRunAsAdmin) == 0;
    if (arguments.empty() && (g_fromDock || (!runs && !Chosen().program.empty())))
        if (const std::wstring folder = FolderIn(target); !folder.empty()) {
            // What is no directory on a disk, such as the Recycle Bin, only File Explorer and RustyFiles are sure to know.
            const bool place = _wcsnicmp(folder.c_str(), L"shell:", 6) == 0;
            if (g_fromDock ? ShowInRustyFiles(folder) : !place && tbf::manager::Open(Chosen(), folder)) return;
        }
    const std::wstring directory = workingDir.empty() ? DirectoryOf(target) : workingDir;
    SHELLEXECUTEINFOW info = {sizeof(info)};
    info.fMask = SEE_MASK_NOASYNC;  // we end as soon as this returns
    info.lpVerb = runs ? tbf::run::kRunAsAdmin : nullptr;
    const std::wstring file = Real(target);
    info.lpFile = file.c_str();
    info.lpParameters = arguments.empty() ? nullptr : arguments.c_str();
    info.lpDirectory = directory.empty() ? nullptr : directory.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) tbf::Log(L"launch: could not open %s (%lu)", target.c_str(), GetLastError());
}

// Everything in a folder but its subfolders, in order. Those that Windows asks about first come last, so
// that the rest does not wait for an answer.
void OpenAll(const std::wstring& data, const std::wstring& address) {
    g_data = data;
    tbf::ConfigStore store;
    const std::shared_ptr<const tbf::Config> config = store.Load(data);
    if (!config) return;
    const std::wstring appId = address.substr(0, address.find(tbf::edit::kBetween));
    const tbf::Folder* const root = config->Find(appId.c_str());
    if (!root) return;
    const tbf::Item* folder = root;
    for (size_t from = appId.size(); from < address.size();) {
        const size_t end = (std::min)(address.find(tbf::edit::kBetween, from + 1), address.size());
        const std::wstring step = address.substr(from + 1, end - from - 1);
        const int at = _wtoi(step.c_str());
        if (at < 0 || at >= static_cast<int>(folder->items.size()) || !folder->items[at].isFolder) return;
        folder = &folder->items[at];
        from = end;
    }
    for (const bool elevated : {false, true})
        for (const tbf::Item& item : folder->items)
            if (!item.isFolder && !item.target.empty() && item.runAsAdmin == elevated)
                Start(elevated ? tbf::run::kRunAsAdmin : tbf::run::kOpen, item.target, item.args, item.workingDir);
}

// What OpenAll would find in a folder on the taskbar, which may have been changed since its pin was given the entry.
struct Everything {
    int items = 0;
    bool unasked = false;
};
Everything EverythingIn(const std::wstring& data, const std::wstring& appId) {
    tbf::ConfigStore store;
    const std::shared_ptr<const tbf::Config> config = store.Load(data);
    const tbf::Folder* const folder = config ? config->Find(appId.c_str()) : nullptr;
    if (!folder || !folder->live.empty()) return {};
    const auto count = std::count_if(folder->items.begin(), folder->items.end(), [](const tbf::Item& item) { return !item.isFolder && !item.target.empty(); });
    return {static_cast<int>(count), folder->unasked};
}

// What is known of one program or shortcut of the folders.
struct Target {
    std::wstring key, exe, appId;
    bool arguments;
};

void FindTargets(const tbf::Item& folder, tbf::apps::Resolver& resolver, std::vector<Target>& found) {
    for (const tbf::Item& item : folder.items) {
        if (item.isFolder) {
            FindTargets(item, resolver, found);
            continue;
        }
        const size_t size = item.target.size();
        const wchar_t* const end = size > 4 ? item.target.c_str() + size - 4 : L"";
        Target target = {tbf::apps::Key(item), L"", L"", !item.args.empty()};
        if (_wcsicmp(end, L".lnk") == 0) {
            const tbf::shortcut::Shortcut read = tbf::shortcut::Read(item.target);
            target.exe = read.Program();
            target.appId = resolver.ForShortcut(item.target);
            if (target.appId.empty()) target.appId = read.appId;
            target.arguments = target.arguments || read.hasArguments;
        } else if (_wcsicmp(end, L".exe") == 0) {
            target.exe = item.target;
            target.appId = resolver.ForProgram(item.target, item.args, item.workingDir);
        } else {
            continue;
        }
        found.push_back(std::move(target));
    }
}

// The file's lines: the program whose windows are the item's own, and what the taskbar files it
// under. `listed`: also by the Start menu's own list, which takes a second to read.
std::wstring Lines(const std::vector<Target>& targets, bool listed) {
    std::wstring lines;
    for (const Target& target : targets) {
        const std::wstring appId =
            listed ? tbf::shortcut::Preferred(target.exe, target.appId, target.arguments) : target.appId;
        const tbf::apps::Identity identity = tbf::apps::Filed(target.exe, appId, target.arguments);
        lines += target.key + L"\t" + identity.exe + L"\t" + identity.appId + L"\n";
    }
    return lines;
}

// Writes the file the panel reads, in one step, so that it never sees half of it.
void WriteTargets(const std::wstring& data, const std::wstring& lines) {
    const std::wstring path = data + L"\\" + tbf::run::kTargetsFile;
    const std::wstring partial = path + L"." + std::to_wstring(GetCurrentProcessId());
    const HANDLE file = CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    const DWORD bytes = static_cast<DWORD>(lines.size() * sizeof(wchar_t));
    const bool ok = WriteFile(file, lines.data(), bytes, &written, nullptr) && written == bytes;
    CloseHandle(file);
    if (!ok || !MoveFileExW(partial.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(partial.c_str());
}

// The first time, first with what can be had at once, for the folder that has just been opened. A
// file that is there already is only replaced by a complete one: it has the Start menu's names.
void Resolve(const std::wstring& data) {
    tbf::ConfigStore store;
    const std::shared_ptr<const tbf::Config> config = store.Load(data);
    if (!config) return;
    tbf::apps::Resolver resolver;
    std::vector<Target> targets;
    for (const tbf::Folder& folder : config->folders) FindTargets(folder, resolver, targets);
    if (GetFileAttributesW((data + L"\\" + tbf::run::kTargetsFile).c_str()) == INVALID_FILE_ATTRIBUTES)
        WriteTargets(data, Lines(targets, false));
    WriteTargets(data, Lines(targets, true));
}

// The middle of a folder's button, on the taskbar that the pointer is nearest to. The taskbar is asked on another thread, and
// not waited for if it does not answer.
bool ButtonOf(HWND panel, const std::wstring& appId, POINT& middle) {
    struct Answer {
        std::atomic<bool> found = false;
        POINT at = {};
    };
    const auto answer = std::make_shared<Answer>();
    const HMONITOR here = MonitorFromPoint(middle, MONITOR_DEFAULTTONEAREST);
    std::thread asking([answer, panel, appId, here] {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
        {
            tbf::spots::Reader reader;
            bool any = false;
            if (reader.Start(panel))
                for (const tbf::Spot& spot : reader.Read()) {
                    RECT bar = {};
                    if (appId != spot.appId || !GetWindowRect(spot.bar, &bar)) continue;
                    if (any && MonitorFromWindow(spot.bar, MONITOR_DEFAULTTONEAREST) != here) continue;
                    answer->at = {bar.left + (spot.at.left + spot.at.right) / 2, bar.top + (spot.at.top + spot.at.bottom) / 2};
                    any = true;
                }
            answer->found = any;
        }
        CoUninitialize();
    });
    WaitForSingleObject(asking.native_handle(), 2500);
    asking.detach();
    if (!answer->found) return false;
    middle = answer->at;
    return true;
}

// `process` is Explorer's, or for the tests one that has the panel in its place. `all`: with the question whether to open
// everything in it. That is not asked for by a click on the pin, so the pin has to be looked for.
bool OpenInExplorer(const std::wstring& appId, DWORD process, const tbf::dock::Click& click, bool all) {
    HWND panel = nullptr;
    for (int i = 0; i < 50 && !panel; ++i) {
        panel = tbf::inject::PanelOf(process);
        if (!panel) Sleep(100);
    }
    if (!panel) return false;

    DWORD_PTR asks = 0;
    if (all) SendMessageTimeoutW(panel, tbf::kAskAll, 0, tbf::NumberOf(appId.c_str()), SMTO_ABORTIFHUNG, 3000, &asks);
    if (!all && tbf::dock::Taken(appId)) {  // open by now, or closed
        AllowSetForegroundWindow(process);
        PostMessageW(panel, tbf::kTakeFocus, 0, 0);
        return true;
    }
    if (tbf::DockRequest dock = {}; tbf::dock::Find(appId, click, dock)) {
        AllowSetForegroundWindow(process);
        COPYDATASTRUCT message = {tbf::kDockRequest, sizeof(dock), &dock};
        DWORD_PTR taken = 0;
        if (!SendMessageTimeoutW(panel, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&message), SMTO_ABORTIFHUNG, 3000, &taken) || !taken)
            return false;
        tbf::dock::Attend();
        return true;
    }

    // The pointer is still on the pin that was clicked, unless it was not a click; the panel opens above its taskbar.
    POINT cursor = {};
    GetCursorPos(&cursor);
    if (all) ButtonOf(panel, appId, cursor);
    const HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);

    tbf::OpenRequest request = {};
    request.anchorX = cursor.x - MulDiv(22, dpiX, 96);
    request.anchorY = cursor.y - MulDiv(24, dpiY, 96);  // the panel puts it on its bar
    wcsncpy_s(request.appId, appId.c_str(), _TRUNCATE);

    AllowSetForegroundWindow(process);
    COPYDATASTRUCT message = {tbf::kOpenRequest, sizeof(request), &request};
    DWORD_PTR accepted = 0;
    return SendMessageTimeoutW(panel, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&message), SMTO_ABORTIFHUNG, 3000,
                               &accepted) &&
           accepted;
}

// A name as a menu shows it: a lone & would underline the next letter instead.
std::wstring Shown(const std::wstring& name) {
    std::wstring shown;
    for (const wchar_t c : name) shown.append(c == L'&' ? 2 : 1, c);
    return shown;
}

// The folder as a menu, with submenus for folders inside it.
HMENU BuildMenu(const tbf::Item& folder, std::vector<const tbf::Item*>& items) {
    const HMENU menu = CreatePopupMenu();
    if (!menu) return nullptr;
    for (const tbf::Item& item : folder.items) {
        if (items.size() >= 2000) break;
        if (item.isFolder) {
            const HMENU child = BuildMenu(item, items);
            if (child && !AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(child), Shown(item.name).c_str()))
                DestroyMenu(child);
        } else {
            items.push_back(&item);
            AppendMenuW(menu, MF_STRING, items.size(), Shown(item.name).c_str());
        }
    }
    if (folder.items.empty()) AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, Say(L"(empty)"));
    return menu;
}

void ShowMenu(const std::wstring& appId, const std::wstring& data, const wchar_t* why) {
    tbf::ConfigStore store;
    const std::shared_ptr<const tbf::Config> config = store.Load(data);
    const tbf::Folder* folder = config ? config->Find(appId.c_str()) : nullptr;
    tbf::words::Use(config ? config->settings.language : L"");

    std::vector<const tbf::Item*> items;
    const HMENU menu = folder ? BuildMenu(*folder, items) : CreatePopupMenu();
    if (!menu) return;
    constexpr UINT kRetry = 5000, kEdit = 5001;
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, Say(why));
    AppendMenuW(menu, MF_STRING, kRetry, Say(L"Try again"));
    AppendMenuW(menu, MF_STRING, kEdit, Say(L"Edit folder\x2026"));

    const HWND owner = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                       GetModuleHandleW(nullptr), nullptr);
    if (owner) {
        POINT cursor = {};
        GetCursorPos(&cursor);
        SetForegroundWindow(owner);
        const UINT chosen = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN, cursor.x, cursor.y,
                                             owner, nullptr);
        const std::wstring here = tbf::ModuleDirectory(nullptr);
        if (chosen >= 1 && chosen <= items.size()) {
            const tbf::Item& item = *items[chosen - 1];
            Start(item.runAsAdmin ? tbf::run::kRunAsAdmin : tbf::run::kOpen, item.target, item.args, item.workingDir);
        } else if (chosen == kRetry) {
            ShellExecuteW(nullptr, nullptr, (here + L"\\TbfLoader.exe").c_str(), L"--repair", nullptr, SW_HIDE);
        } else if (chosen == kEdit) {
            std::wstring at;
            tbf::run::Append(at, tbf::run::kAtFolder);
            tbf::run::Append(at, appId);
            ShellExecuteW(nullptr, nullptr, (here + L"\\TbfSettings.exe").c_str(), at.c_str(), nullptr, SW_SHOWNORMAL);
        }
        DestroyWindow(owner);
    }
    DestroyMenu(menu);  // submenus included
}

// Tells the panel where the pin's button is, for as long as the panel wants to know, so that its
// callout can go after the button when the taskbar moves it. The asking is done here: explorer only
// answers, as it does any screen reader.
void Follow(HWND panel, WPARAM token, const std::wstring& appId, POINT at) {
    using Microsoft::WRL::ComPtr;
    tbf::patience::Watch(15000);
    const HMONITOR monitor = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    // The bar is the XAML in a taskbar window of that monitor. Other programs have windows of the
    // taskbar's class names too, without it.
    HWND bridge = nullptr;
    for (const wchar_t* name : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        for (HWND tray = FindWindowExW(nullptr, nullptr, name, nullptr); tray && !bridge;
             tray = FindWindowExW(nullptr, tray, name, nullptr))
            if (MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST) == monitor)
                bridge = FindWindowExW(tray, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr);
    ComPtr<IUIAutomation> automation;
    ComPtr<IUIAutomationElement> bar, button;
    ComPtr<IUIAutomationCondition> condition;
    VARIANT id;
    VariantInit(&id);
    id.vt = VT_BSTR;
    id.bstrVal = SysAllocString((L"Appid: " + appId).c_str());
    const bool able =
        bridge && id.bstrVal &&
        SUCCEEDED(tbf::patience::Automation(automation)) &&
        SUCCEEDED(automation->ElementFromHandle(bridge, &bar)) &&
        SUCCEEDED(automation->CreatePropertyCondition(UIA_AutomationIdPropertyId, id, &condition));
    VariantClear(&id);
    if (!able) return;
    // While buttons slide to new places the bar says where one is going, then where it is on the way:
    // only a place read twice running is passed on, so that the callout goes there once.
    const LPARAM nowhere = MAKELPARAM(tbf::run::kNowhere, tbf::run::kNowhere);
    LPARAM read = nowhere, settled = nowhere;
    // A button that cannot be found is looked for less often: looking goes through the whole bar.
    for (const ULONGLONG began = GetTickCount64(); GetTickCount64() - began < 30 * 60 * 1000;
         Sleep(button ? 150 : 1000)) {
        tbf::patience::Beat();
        LPARAM where = MAKELPARAM(tbf::run::kNowhere, tbf::run::kNowhere);
        RECT area = {};
        // The bar uses its buttons again for other programs: is this one still ours?
        if (button) {
            BSTR now = nullptr;
            if (FAILED(button->get_CurrentAutomationId(&now)) || !now || L"Appid: " + appId != now) button.Reset();
            SysFreeString(now);
        }
        if (!button) bar->FindFirst(TreeScope_Descendants, condition.Get(), &button);
        if (button && SUCCEEDED(button->get_CurrentBoundingRectangle(&area)) && area.right > area.left)
            where = MAKELPARAM((area.left + area.right) / 2, (area.top + area.bottom) / 2);
        else
            button.Reset();  // gone, or made anew: looked for again
        if (where == read) settled = where;
        read = where;
        DWORD_PTR wanted = 0;
        if (!SendMessageTimeoutW(panel, tbf::run::kFollowMessage, token, settled, SMTO_ABORTIFHUNG, 1000, &wanted)) {
            if (!IsWindow(panel)) return;  // else explorer was busy
        } else if (!wanted) {
            return;
        }
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int count = 0;
    wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (arguments && count > 4 && wcscmp(arguments[count - 1], tbf::run::kFromDock) == 0) {
        g_fromDock = true;
        --count;
    }
    g_data = tbf::DefaultDataDirectory();
#ifdef TBF_TEST
    wchar_t own[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"TBF_TEST_DATA", own, ARRAYSIZE(own))) g_data = own;
#endif
    tbf::LogOpen(g_data);
    tbf::Detail(L"open: %s", PathGetArgsW(GetCommandLineW()));
    if (arguments && count == 6 && wcscmp(arguments[1], tbf::run::kSwitch) == 0) {
        // Something chosen in the panel: start it and end.
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
        Start(arguments[2], arguments[3], arguments[4], arguments[5]);
        CoUninitialize();
        LocalFree(arguments);
        return 0;
    }
    if (tbf::Windows10() && arguments && count == 2 && PathIsFileSpecW(arguments[1]) == FALSE && GetFileAttributesW(arguments[1]) != INVALID_FILE_ATTRIBUTES) {
        // A file that was let go on a pin at once. Windows 10's taskbar lists it with the pin, and this has been chosen there.
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
        Start(tbf::run::kOpen, arguments[1], L"", L"");
        CoUninitialize();
        LocalFree(arguments);
        return 0;
    }
    if (arguments && count == tbf::run::kPinArguments && wcscmp(arguments[1], tbf::run::kPin) == 0) {
        const auto answer = tbf::IsFolderAppId(arguments[2])
            ? tbf::pinask::Ask(arguments[2], reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(arguments[3]))))
            : tbf::run::PinAnswer::Failed;
        LocalFree(arguments);
        return static_cast<int>(answer);
    }
    if (arguments && count == 3 && wcscmp(arguments[1], tbf::run::kResolve) == 0) {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
        Resolve(arguments[2]);
        CoUninitialize();
        LocalFree(arguments);
        return 0;
    }
    if (arguments && count == tbf::run::kJumpArguments && wcscmp(arguments[1], tbf::run::kJump) == 0) {
        tbf::CountInPixels();
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
        tbf::jump::Request request;
        request.data = arguments[2];
        request.panel = reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(arguments[3])));
        request.token = static_cast<WPARAM>(_wtoi64(arguments[4]));
        request.at = {_wtoi(arguments[5]), _wtoi(arguments[6])};
        request.name = arguments[7];
        request.target = arguments[8];
        request.args = arguments[9];
        request.workingDir = arguments[10];
        tbf::LogOpen(tbf::DefaultDataDirectory());
        tbf::jump::Show(request);
        CoUninitialize();
        LocalFree(arguments);
        return 0;
    }
    if (arguments && count == tbf::run::kEntriesArguments && wcscmp(arguments[1], tbf::run::kEntries) == 0) {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
        tbf::entries::Request request;
        request.data = arguments[2];
        request.panel = reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(arguments[3])));
        request.token = wcstoul(arguments[4], nullptr, 10);
        request.pixels = (std::clamp)(_wtoi(arguments[5]), 16, 256);
        tbf::words::Use(arguments[6]);
        request.target = arguments[7];
        request.args = arguments[8];
        request.workingDir = arguments[9];
        tbf::LogOpen(request.data);
        tbf::patience::Watch(8000);
        tbf::entries::Tell(request);
        CoUninitialize();
        LocalFree(arguments);
        return 0;
    }
    if (arguments && count > 2 && wcscmp(arguments[1], tbf::run::kEnd) == 0) {
        tbf::LogOpen(tbf::DefaultDataDirectory());
        End(arguments + 2, count - 2);
        LocalFree(arguments);
        return 0;
    }
    if (arguments && count == tbf::run::kFollowArguments && wcscmp(arguments[1], tbf::run::kFollow) == 0) {
        tbf::CountInPixels();
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
        Follow(reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(arguments[2]))),
               static_cast<WPARAM>(_wtoi64(arguments[3])), arguments[4],
               {_wtoi(arguments[5]), _wtoi(arguments[6])});
        CoUninitialize();  // after the automation objects above have gone
        LocalFree(arguments);
        return 0;
    }
    if (arguments && count == tbf::run::kEditArguments && wcscmp(arguments[1], tbf::run::kEdit) == 0) {
        const std::wstring data = arguments[2];
        tbf::LogOpen(data);
        const tbf::change::Request request = {arguments[3], arguments[4], arguments[5], _wtoi(arguments[6]), arguments[7]};
        LocalFree(arguments);
        return tbf::change::Make(data, request) ? 0 : 1;
    }
    if (arguments && count == tbf::run::kOpenAllArguments && wcscmp(arguments[1], tbf::run::kOpenAll) == 0) {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
        tbf::LogOpen(arguments[2]);
        OpenAll(arguments[2], arguments[3]);
        CoUninitialize();
        LocalFree(arguments);
        return 0;
    }
    const bool finds = arguments && count == tbf::run::kListArguments && wcscmp(arguments[1], tbf::run::kFind) == 0;
    if (finds || (arguments && count == tbf::run::kListArguments && wcscmp(arguments[1], tbf::run::kList) == 0)) {
        tbf::CountInPixels();
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
        tbf::list::Request request;
        request.data = arguments[2];
        request.panel = reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(arguments[3])));
        request.token = static_cast<WPARAM>(_wtoi64(arguments[4]));
        request.live = arguments[5];
        request.most = (std::clamp)(_wtoi(arguments[6]), 1, 200);
        request.finds = finds;
        if (finds) request.find = arguments[7];
        else request.byName = wcscmp(arguments[7], L"name") == 0;
        request.pixels = (std::clamp)(_wtoi(arguments[8]), 16, 256);
        tbf::words::Use(arguments[9]);
        tbf::LogOpen(request.data);
        const bool read = tbf::list::Make(request);
        CoUninitialize();
        LocalFree(arguments);
        return read ? 0 : 1;
    }
    if (arguments && count == tbf::run::kDropArguments && wcscmp(arguments[1], tbf::run::kDrop) == 0) {
        tbf::CountInPixels();
        if (FAILED(OleInitialize(nullptr))) return 1;
        const tbf::drop::Request request = {arguments[2], reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(arguments[3]))),
                                            wcstoul(arguments[4], nullptr, 10), reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(arguments[5])))};
        LocalFree(arguments);
        tbf::LogOpen(request.data);
        {  // the panel knows its language once it has been open
            tbf::ConfigStore store;
            const std::shared_ptr<const tbf::Config> config = store.Load(request.data);
            tbf::words::Use(config ? config->settings.language : L"");
        }
        // What Windows shows and asks while files are copied is on File Explorer's button, as when it copies them itself. Without
        // a name of its own this program would be taken for one of the folders, whose pins start it.
        SetCurrentProcessExplicitAppUserModelID(L"Microsoft.Windows.Explorer");
        tbf::drop::Take(request);
        OleUninitialize();
        return 0;
    }
    if (arguments && count == 4 && wcscmp(arguments[1], tbf::run::kFindSpots) == 0) {
        tbf::CountInPixels();
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
        tbf::spots::Tell(reinterpret_cast<HWND>(static_cast<INT_PTR>(_wtoi64(arguments[2]))),
                         static_cast<DWORD>(_wtoi64(arguments[3])));
        CoUninitialize();  // after the automation objects have gone
        LocalFree(arguments);
        return 0;
    }
    // Our own identity: any window of ours must never be filed under a folder's pin.
    SetCurrentProcessExplicitAppUserModelID(L"TaskbarFolders.Open");
    tbf::CountInPixels();
    const tbf::dock::Click click = tbf::dock::Remember();  // in pixels, for which it had to be said that we know of them
    std::wstring appId;
    if (arguments && count >= 3 && wcscmp(arguments[1], L"--open") == 0)
        appId = std::wstring(tbf::kAppIdPrefix) + arguments[2];
    if (arguments && count >= 3 && wcscmp(arguments[1], L"--appid") == 0) appId = arguments[2];
    bool all = arguments && count == 3 && wcscmp(arguments[1], tbf::run::kAll) == 0;
    if (all) appId = arguments[2];
    // What is dropped on the folder's icon is given to it as files to open: they go into the folder, and the settings
    // window shows that, where it can be undone.
    std::wstring files;
    for (int i = 3; !appId.empty() && i < count; ++i) {
        if (!PathIsRelativeW(arguments[i]) && GetFileAttributesW(arguments[i]) != INVALID_FILE_ATTRIBUTES) {
            tbf::run::Append(files, tbf::run::kTake);
            tbf::run::Append(files, arguments[i]);
        }
    }
    LocalFree(arguments);
    if (appId.empty()) return 2;
    if (!files.empty()) {
        std::wstring line;
        tbf::run::Append(line, tbf::run::kAtFolder);
        tbf::run::Append(line, appId);
        line += L" " + files;
        const HINSTANCE started = ShellExecuteW(nullptr, nullptr, (tbf::ModuleDirectory(nullptr) + L"\\TbfSettings.exe").c_str(), line.c_str(), nullptr, SW_SHOWNORMAL);
        return reinterpret_cast<INT_PTR>(started) > 32 ? 0 : 1;
    }

    const std::wstring data = tbf::DefaultDataDirectory();
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
#ifdef TBF_TEST
    wchar_t host[256] = {};  // "<process id> <its data directory>"
    if (GetEnvironmentVariableW(L"TBF_TEST_PANEL", host, ARRAYSIZE(host)))
        return tbf::LogOpen(wcschr(host, L' ') + 1), OpenInExplorer(appId, static_cast<DWORD>(_wtoi(host)), click, all) ? 0 : 1;
#endif
    tbf::state::Create(data);
    tbf::LogOpen(data);
    if (all) {
        const Everything folder = EverythingIn(data, appId);
        if (folder.items && folder.unasked) {
            g_fromDock = tbf::dock::Started(click);
            OpenAll(data, appId);
            CoUninitialize();
            return 0;
        }
        all = folder.items != 0;  // with nothing to open it opens as at a click, which shows why
    }
    const wchar_t* why = L"Folders could not load into the taskbar";
    bool opened = false;
    const auto leaveItToTheLoader = [] {
        const std::wstring here = tbf::ModuleDirectory(nullptr);
        if (!here.empty()) ShellExecuteW(nullptr, nullptr, (here + L"\\TbfLoader.exe").c_str(), L"--load", nullptr, SW_HIDE);
    };
    if (tbf::state::FailedLoads(data) >= tbf::state::kMostFailedLoads) {
        why = L"Folders stopped after explorer kept ending unexpectedly";
    } else if (tbf::inject::Taskbar taskbar; tbf::inject::FindTaskbar(taskbar) &&
                                             !tbf::inject::IsLoaded(taskbar.process) && !tbf::Windows10() && !tbf::HaveOffsets(data) &&
                                             !tbf::inject::OthersTaskbar(taskbar)) {
        // Windows has been updated. The loader may know this one, and else can work out where things are now if it may
        // download what that takes; it takes a moment, and the next click finds the folders back.
        leaveItToTheLoader();
        why = tbf::SymbolDownloadAllowed() ? L"Windows was updated: folders will be back shortly"
                                           : L"Windows was updated: install Taskbar Folders again";
    } else {
        DWORD error = 0;
        const tbf::inject::Result result = tbf::inject::Load(tbf::ModuleDirectory(nullptr) + L"\\TbfShell.dll", error);
        if (error) tbf::Log(L"open: TbfShell.dll could not be loaded, error %lu", error);
        if (result == tbf::inject::Result::WrongProcessor) why = L"Folders need a computer with an x64 processor";
        if (result == tbf::inject::Result::Busy) {
            leaveItToTheLoader();  // which waits for its end
            why = L"Folders will be back when the open file copy or move has finished";
        }
        if ((result == tbf::inject::Result::Loaded || result == tbf::inject::Result::AlreadyLoaded) &&
            tbf::inject::FindTaskbar(taskbar) && tbf::inject::Works(taskbar.process))
            opened = OpenInExplorer(appId, taskbar.process, click, all);
        if (!opened) tbf::Log(L"stub: could not open in explorer (%s)", tbf::inject::Describe(result));
    }
    if (!opened) ShowMenu(appId, data, why);
    CoUninitialize();
    return 0;
}
