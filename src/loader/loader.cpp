// TbfLoader.exe: puts TbfShell.dll into explorer and exits. Nothing stays running, but for --dock,
// where the Dock of RustyFiles is in use.
//
//   TbfLoader.exe              load (does nothing if already loaded); at sign-in, when the network
//                              may not be up yet, it keeps trying for a few minutes
//   TbfLoader.exe --load       the same with one try: what someone is waiting for
//   TbfLoader.exe --unload     unhook and leave explorer
//   TbfLoader.exe --unload-for-setup <level> <directory>   the same, and frees the DLL's file there for Setup;
//                              says so in a window if it cannot
//   TbfLoader.exe --reload     both
//   TbfLoader.exe --status     say whether it is loaded and works
//   TbfLoader.exe --repair     reset the crash-loop breaker and load afresh, whatever is there now
//   TbfLoader.exe --close <directory>  close the programs installed there (Setup and uninstall)
//   TbfLoader.exe --log on|off         keep the detailed log, or no longer: for one whose Settings does not open
//   TbfLoader.exe --refresh-offsets    work out where things are in this Windows build's taskbar,
//                                      and in the DLL behind its right-click list
//   TbfLoader.exe --refresh-look       work out where the taskbar's elements are, for the folders' marks and
//                                      for the look of a styled one
//   TbfLoader.exe --dock       beside the Dock of RustyFiles, for as long as that is there (helper.h)
//   TbfLoader.exe --make-offsets <Taskbar.dll> <directory>   the first into a directory, for testing (Windows 10 has it in
//                              explorer.exe)
//   TbfLoader.exe --make-jump <broker DLL> <directory>       the second, the same way
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "../common/inject.h"
#include "../common/product.h"
#include "../common/run.h"
#include "../common/state.h"
#include "../common/taskbar.h"
#include "../common/util.h"
#include "../shell/log.h"
#include "helper.h"
#include "known.h"
#include "symbols.h"

namespace {

// Only where it was not installed: the installer asks, and allows it.
constexpr wchar_t kNotAllowed[] = L"its symbols are needed, and downloading them is not allowed";

void Say(const wchar_t* text) {
    tbf::Detail(L"loader: says \"%s\"", text);
    // A windows program, so that nothing flashes at sign-in; talk to the console if there is one.
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) return;
    char utf8[1024];
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof(utf8) - 2, nullptr, nullptr);
    if (bytes <= 1) return;
    utf8[bytes - 1] = '\n';
    DWORD written = 0;
    WriteFile(out, utf8, bytes, &written, nullptr);
}

// The way to the taskbar's elements, for reading the look another program has given it. Without it the panel looks as
// beside Windows' own taskbar.
bool MakeRoute(const std::wstring& dll, const std::wstring& directory, bool mayDownload, bool& worthRetrying) {
    tbf::Route route;
    std::wstring why;
    if (tbf::symbols::FindRoute(dll, directory + L"\\symbols", mayDownload, route, why, worthRetrying)) {
        if (tbf::symbols::SaveRoute(directory, route)) {
            tbf::Log(L"loader: worked out where the taskbar's elements are");
            Say(L"taskbar's look: places written");
            return true;
        }
        why = L"look.txt could not be written";
    }
    tbf::Log(L"loader: taskbar's look: %s", why.c_str());
    Say(why.c_str());
    return false;
}

// Windows 10's taskbar, in explorer.exe, has no elements to look at: it is drawn as in Windows 7.
bool OfWindows10(const std::wstring& file) { return _wcsicmp(file.substr(file.find_last_of(L'\\') + 1).c_str(), L"explorer.exe") == 0; }

// Works the offsets out for the taskbar now on disk, and leaves them in `directory`.
bool MakeOffsets(const std::wstring& dll, const std::wstring& directory, bool mayDownload, bool& worthRetrying) {
    tbf::TaskbarOffsets offsets;
    std::wstring why;
    if (tbf::symbols::Find(dll, directory + L"\\symbols", mayDownload, offsets, why, worthRetrying)) {
        const bool saved = tbf::symbols::Save(directory, offsets);
        bool ignored = false;
        if (!OfWindows10(dll)) MakeRoute(dll, directory, false, ignored);  // from the same symbols, which are here now
        if (saved) {
            tbf::Log(L"loader: worked out where things are in this Windows build's taskbar");
            Say(L"offsets written");
            return true;
        }
        why = L"offsets.txt could not be written";
    }
    tbf::Log(L"loader: %s", why.c_str());
    Say(why.c_str());
    return false;
}

// The loader that waits in the background: one at a time, and only until folders are to leave again.
constexpr wchar_t kUnwanted[] = L"Local\\TaskbarFolders.Unwanted";
HANDLE g_unwanted;  // in that loader alone

bool BeTheOneWaiting() {
    const HANDLE one = CreateMutexW(nullptr, TRUE, L"Local\\TaskbarFolders.Patient");  // until this program ends
    // The one before may have been told to go and be about to.
    if (one && GetLastError() == ERROR_ALREADY_EXISTS && WaitForSingleObject(one, 30000) == WAIT_TIMEOUT) return false;
    g_unwanted = CreateEventW(nullptr, TRUE, FALSE, kUnwanted);
    if (g_unwanted) ResetEvent(g_unwanted);
    return true;
}

void SendTheOneWaitingAway() {
    if (const tbf::Handle unwanted(OpenEventW(EVENT_MODIFY_STATE, FALSE, kUnwanted)); unwanted) SetEvent(unwanted.Get());
}

// False if folders are not wanted any more.
bool Wait(DWORD milliseconds) {
    if (g_unwanted) return WaitForSingleObject(g_unwanted, milliseconds) == WAIT_TIMEOUT;
    Sleep(milliseconds);
    return true;
}

// Tries for a few minutes if `patient`, else once. False if it is worth trying again later.
template <typename Try>
bool Attempt(bool patient, const Try& once) {
    bool worthRetrying = false;
    for (int left = patient ? 10 : 1; left > 0; --left) {
        if (once(worthRetrying) || !worthRetrying) return true;
        if (left > 1 && !Wait(30000)) break;
    }
    return false;
}

// After a Windows update has changed the taskbar, if the user lets us fetch its symbols.
bool RefreshOffsets(const std::wstring& data, bool patient) {
    if (!tbf::inject::RightProcessor()) return true;
    const auto unneeded = [] {
        tbf::inject::Taskbar taskbar;
        return tbf::inject::FindTaskbar(taskbar) && tbf::inject::OthersTaskbar(taskbar) &&
               (tbf::Detail(L"loader: another program draws the taskbar, Taskbar.dll is not needed"), true);
    };
    if (unneeded()) return true;
    if (tbf::HaveOffsets(data)) return tbf::Detail(L"loader: the places in this taskbar are known"), true;
    if (!tbf::SymbolDownloadAllowed()) return Say(kNotAllowed), true;
    tbf::state::Create(data);
    tbf::LogOpen(data);
    return Attempt(patient, [&](bool& worth) { return unneeded() || MakeOffsets(tbf::TaskbarFile(), data, true, worth); });
}

// The same for the DLL behind the right-click list, which updates replace on their own. Without it
// the folders work as ever and a right-click gets the panel's own menu.
bool MakeJump(const std::wstring& dll, const std::wstring& directory, bool mayDownload, bool& worthRetrying) {
    tbf::jumplist::Layout layout;
    std::wstring why;
    if (tbf::symbols::FindJump(dll, directory + L"\\symbols", mayDownload, layout, why, worthRetrying)) {
        if (tbf::symbols::SaveJump(directory, layout)) {
            tbf::Log(L"loader: worked out where the right-click list's functions are");
            Say(L"right-click list: places written");
            return true;
        }
        why = L"jump.txt could not be written";
    }
    tbf::Log(L"loader: right-click list: %s", why.c_str());
    Say(why.c_str());
    return false;
}

// The headers of the DLL now on disk as `path`, read into `start`, or null.
const IMAGE_NT_HEADERS64* HeadersOf(const std::wstring& path, std::vector<BYTE>& start) {
    const tbf::Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0,
                                       nullptr));
    DWORD length = 0;
    if (!file || !ReadFile(file.Get(), start.data(), static_cast<DWORD>(start.size()), &length, nullptr)) return nullptr;
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(start.data());
    if (length < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > length)
        return nullptr;
    return reinterpret_cast<const IMAGE_NT_HEADERS64*>(start.data() + dos->e_lfanew);
}

// Whether TbfOpen.exe will find the places for the DLL now on disk.
bool HaveJump(const std::wstring& data) {
    std::vector<BYTE> start(4096);
    const IMAGE_NT_HEADERS64* const headers = HeadersOf(tbf::jumplist::DllPath(), start);
    tbf::jumplist::Layout layout;
    return headers && tbf::jumplist::For(data, headers->FileHeader.TimeDateStamp, headers->OptionalHeader.SizeOfImage, layout);
}

// Whether the DLL will find the way to the elements of the Taskbar.dll now on disk, if this Windows has one.
bool HaveRoute(const std::wstring& data) {
    if (tbf::Windows10()) return true;
    std::vector<BYTE> start(4096);
    tbf::Route route;
    const IMAGE_NT_HEADERS64* const headers = HeadersOf(tbf::TaskbarFile(), start);
    return headers && tbf::RouteFor(data, *headers, route);
}

// For those whose offsets are from before there was this: they come together otherwise.
void RefreshLook(const std::wstring& data) {
    if (HaveRoute(data) || !tbf::SymbolDownloadAllowed()) return;
    tbf::state::Create(data);
    tbf::LogOpen(data);
    Attempt(true, [&](bool& worth) { return MakeRoute(tbf::TaskbarFile(), data, true, worth); });
}

void RefreshJump(const std::wstring& data) {
    if (HaveJump(data) || !tbf::SymbolDownloadAllowed()) return;
    tbf::state::Create(data);
    tbf::LogOpen(data);
    Attempt(true, [&](bool& worth) { return MakeJump(tbf::jumplist::DllPath(), data, true, worth); });
}

// What is missing of the three and in the table this program carries: written down as if it had been worked out here. It takes
// no download, so it needs no permission for one.
void UseKnown(const std::wstring& data) {
    const bool taskbar = !tbf::HaveOffsets(data), look = !HaveRoute(data), list = !HaveJump(data);
    if (data.empty() || !tbf::inject::RightProcessor() || (!taskbar && !look && !list)) return;
    const std::string table = tbf::known::Table();
    const auto line = [&table](const char* kind, const std::wstring& dll) {
        std::vector<BYTE> start(4096);
        const IMAGE_NT_HEADERS64* const headers = HeadersOf(dll, start);
        return headers ? tbf::known::Line(table, kind, headers->FileHeader.TimeDateStamp, headers->OptionalHeader.SizeOfImage)
                       : std::string();
    };
    tbf::state::Create(data);
    if (tbf::TaskbarOffsets offsets; taskbar) {
        const std::string text = line("TBF1", tbf::TaskbarFile());
        if (tbf::ParseOffsets(text.c_str(), text.size(), offsets) && tbf::symbols::Save(data, offsets))
            tbf::Log(L"loader: this Windows build's taskbar is one it knows");
    }
    if (tbf::Route route; look && tbf::Parse(line("TBFL2", tbf::TaskbarFile()).c_str(), route))
        tbf::symbols::SaveRoute(data, route);
    if (tbf::jumplist::Layout layout; list && tbf::jumplist::Parse(line("TBFJ1", tbf::jumplist::DllPath()).c_str(), layout))
        tbf::symbols::SaveJump(data, layout);
}

// Runs this program again with `arguments`, in a process of its own that takes none of our handles:
// whoever started us, and may be reading what we print, is not kept waiting for a download.
void Later(const wchar_t* arguments) {
    wchar_t self[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    if (!length || length >= ARRAYSIZE(self)) return;
    std::wstring line = L"\"" + std::wstring(self) + L"\" " + arguments;
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(self, line.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &startup,
                        &process))
        return;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

// What earlier versions kept of the symbol files once they had been read, 8 MB for each update.
void ForgetSymbols(const std::wstring& data) {
    if (data.empty()) return;
    std::error_code ignored;
    std::filesystem::remove_all(data + L"\\symbols", ignored);
}

int Unload();

constexpr ULONGLONG kLongestCopy = 60 * 60 * 1000;  // a loader that nobody waits for waits this long for one to end

// `patient`: at sign-in, or in the background after a try that was too early.
int Load(bool patient) {
    if (patient && !BeTheOneWaiting()) return Say(L"another loader is at it already"), 1;
    const std::wstring data = tbf::DefaultDataDirectory();
    UseKnown(data);
    const bool later = !RefreshOffsets(data, patient) && !patient;
    if (!Wait(0)) return Say(L"not wanted any more"), 1;
    ForgetSymbols(data);
    tbf::spare::Tidy(tbf::ModuleDirectory(nullptr));
    // One that is in but does nothing would only be in the way of a new one.
    if (tbf::inject::Taskbar taskbar; tbf::inject::FindTaskbar(taskbar) && tbf::inject::IsLoaded(taskbar.process) &&
                                      !tbf::inject::Works(taskbar.process))
        Unload();
    const std::wstring dll = tbf::ModuleDirectory(nullptr) + L"\\TbfShell.dll";
    tbf::inject::Result result = tbf::inject::Result::NoTaskbar;
    // At sign-in the taskbar may not be there yet.
    const ULONGLONG start = GetTickCount64();
    for (int without = 0;;) {
        DWORD error = 0;
        const tbf::inject::Result before = result;
        result = tbf::inject::Load(dll, error);
        if (error) tbf::Log(L"loader: TbfShell.dll could not be loaded, error %lu", error);
        const bool copying = result == tbf::inject::Result::Busy;
        if (copying && before != result) tbf::Log(L"loader: a file copy or move is open in explorer%s", patient ? L", waiting for it" : L"");
        if (copying ? !patient || GetTickCount64() - start > kLongestCopy : result != tbf::inject::Result::NoTaskbar || ++without >= 60) break;
        if (!Wait(1000)) return Say(L"not wanted any more"), 1;
    }
    Say(tbf::inject::Describe(result));
    if ((later || result == tbf::inject::Result::Busy) && !patient) Later(L"--load-patiently");  // which ends by itself
    if (result != tbf::inject::Result::WrongProcessor && !HaveJump(data) && tbf::SymbolDownloadAllowed())
        Later(L"--refresh-jump");
    const bool loaded = result == tbf::inject::Result::Loaded || result == tbf::inject::Result::AlreadyLoaded;
    if (tbf::inject::Taskbar taskbar; loaded && !HaveRoute(data) && tbf::SymbolDownloadAllowed() && tbf::inject::FindTaskbar(taskbar) &&
                                      !tbf::inject::OthersTaskbar(taskbar))
        Later(L"--refresh-look");
    if (loaded && tbf::helper::Wanted()) Later(tbf::run::kDock);
    return loaded ? 0 : 1;
}

int Unload() {
    SendTheOneWaitingAway();
    const tbf::inject::Left left = tbf::inject::Unload();
    if (left == tbf::inject::Left::Stopped) tbf::Log(L"loader: the DLL has stopped, but something in explorer still holds it");
    Say(left == tbf::inject::Left::Gone      ? L"unloaded"
        : left == tbf::inject::Left::Stopped ? L"unloaded; explorer keeps its file until it ends"
                                             : L"it did not leave; restarting explorer removes it");
    return left == tbf::inject::Left::Stays ? 1 : 0;
}

// As Windows Installer gives a directory: `"C:\folder\"`, which a command line turns into `C:\folder"`.
std::wstring Directory(std::wstring given) {
    while (!given.empty() && (given.back() == L'\\' || given.back() == L'"')) given.pop_back();
    return given;
}

// A message for Setup. Windows Installer's own progress window is in the middle of the screen and in front of all others,
// so this one goes above it, where neither covers the other.
void Tell(const wchar_t* text) {
    const UINT_PTR timer = SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
        const BOOL notYet = EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
            RECT box = {};
            MONITORINFO monitor = {sizeof(monitor)};
            if (!IsWindowVisible(window) || !GetWindowRect(window, &box) ||
                !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor))
                return TRUE;
            const LONG half = MulDiv(100, static_cast<int>(GetDpiForWindow(window)), 96);  // of the progress window, and a little
            const LONG top = (monitor.rcMonitor.top + monitor.rcMonitor.bottom) / 2 - half - (box.bottom - box.top);
            SetWindowPos(window, nullptr, box.left, top > monitor.rcWork.top ? top : monitor.rcWork.top, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            return FALSE;
        }, 0);
        if (!notYet) KillTimer(nullptr, id);
    });
    MessageBoxW(nullptr, text, L"Taskbar Folders", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
    if (timer) KillTimer(nullptr, timer);
}

// For Setup, whose own words when this fails are that a program did not finish as expected. Says what
// to do instead, if there is anyone to read it: `level` is Windows Installer's, 2 for no windows at all.
int UnloadForSetup(int level, const std::wstring& directory) {
    const wchar_t* why = nullptr;
    if (Unload())
        why = L"Windows Explorer still holds the folders, because another program that changes the taskbar "
              L"depends on them.\n\nClose that program, or sign out and in again, and then run this once more. "
              L"Your folders are safe.";
    // Whoever still has the DLL mapped keeps the one it has; the file Setup replaces is a free one.
    else if (!tbf::spare::Free(directory)) {
        why = L"Another program is using TbfShell.dll, so it cannot be replaced.\n\nSign out and in again, and then "
              L"run this once more. Your folders are safe.";
        // Nothing has been changed yet, so there is nothing for Setup to undo: the folders are put back from here.
        ShellExecuteW(nullptr, nullptr, (directory + L"\\TbfLoader.exe").c_str(), L"--load", nullptr, SW_HIDE);
    }
    if (!why) return 0;
    tbf::Log(L"loader: Setup cannot go on: %s", why);
    if (level > 2) Tell(why);
    return 1;
}

// This product's own programs. Explorer, which has the DLL, is not one of them: that is --unload.
constexpr const wchar_t* kPrograms[] = {L"TbfSettings.exe", L"TbfLoader.exe", L"TbfOpen.exe"};
constexpr ULONGLONG kToSave = 8000;  // what one with a window gets to save what it holds and go
constexpr ULONGLONG kToLeave = 1000;  // what one without gets to finish by itself
constexpr ULONGLONG kGiveUp = 15000;

// Whether the process is one of them as installed in `directory`: a copy run from elsewhere is not.
bool Installed(HANDLE process, const std::wstring& directory) {
    wchar_t image[MAX_PATH] = {};
    DWORD size = ARRAYSIZE(image);
    if (!QueryFullProcessImageNameW(process, 0, image, &size)) return false;
    const wchar_t* name = wcsrchr(image, L'\\');
    if (!name || static_cast<size_t>(name - image) != directory.size() ||
        _wcsnicmp(image, directory.c_str(), directory.size()) != 0)
        return false;
    for (const wchar_t* program : kPrograms)
        if (_wcsicmp(name + 1, program) == 0) return true;
    return false;
}

std::vector<DWORD> Running(const std::wstring& directory) {
    std::vector<DWORD> found;
    const tbf::Handle processes(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!processes) return found;
    PROCESSENTRY32W entry = {sizeof(entry)};
    for (BOOL more = Process32FirstW(processes.Get(), &entry); more; more = Process32NextW(processes.Get(), &entry)) {
        if (entry.th32ProcessID == GetCurrentProcessId()) continue;
        const tbf::Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID));
        if (process && Installed(process.Get(), directory)) found.push_back(entry.th32ProcessID);
    }
    return found;
}

struct Windows {
    DWORD process;
    bool ask;
    bool any;
};

BOOL CALLBACK AskToClose(HWND window, LPARAM parameter) {
    auto& search = *reinterpret_cast<Windows*>(parameter);
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner != search.process || !IsWindowVisible(window)) return TRUE;
    search.any = true;
    if (search.ask) PostMessageW(window, WM_CLOSE, 0, 0);
    return TRUE;
}

// The one beside the Dock of RustyFiles. Its windows stand for folders, and closing one of those closes the folder, not it.
void AskHelper(DWORD process) {
    for (HWND window = nullptr; (window = FindWindowExW(HWND_MESSAGE, window, tbf::kHelperClass, nullptr)) != nullptr;) {
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner == process) PostMessageW(window, WM_CLOSE, 0, 0);
    }
}

// Ends the programs so that Setup can replace or remove their files. A window is asked to close,
// which is when Settings saves what it still holds. What has not gone after that, or has no window to
// ask, is ended: every file they write is written whole or not at all.
int Close(const std::wstring& where) {
    std::wstring directory = Directory(where);
    wchar_t full[MAX_PATH] = {};
    const DWORD length = GetLongPathNameW(directory.c_str(), full, ARRAYSIZE(full));
    if (!length) {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return 0;  // nothing installed there
    }
    if (!length || length >= ARRAYSIZE(full)) {
        Say(L"that folder cannot be looked into");
        return 1;
    }
    directory.assign(full, length);
    tbf::LogOpen(tbf::DefaultDataDirectory());

    const ULONGLONG start = GetTickCount64();
    ULONGLONG asked = 0;
    for (;;) {
        const std::vector<DWORD> running = Running(directory);
        if (running.empty()) return 0;
        const ULONGLONG now = GetTickCount64();
        if (now - start > kGiveUp) break;
        const bool ask = !asked || now - asked >= 2000;  // again, for a window that was busy
        if (ask) asked = now;
        for (const DWORD process : running) {
            Windows windows{process, ask, false};
            if (ask) AskHelper(process);
            EnumWindows(AskToClose, reinterpret_cast<LPARAM>(&windows));
            if (now - start < (windows.any ? kToSave : kToLeave)) continue;
            const tbf::Handle handle(
                OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process));
            // Looked at again: the number may be another process's by now.
            if (handle && Installed(handle.Get(), directory) && TerminateProcess(handle.Get(), 1) && windows.any)
                tbf::Log(L"loader: ended a window that had not closed (process %lu)", process);
        }
        Sleep(200);
    }
    Say(L"a program of Taskbar Folders would not close");
    return 1;
}

// The same as the switch in Settings (editor\Logbook.cs).
int KeepLog(const std::wstring& data, bool on) {
    const std::wstring mark = data + L"\\" + tbf::kDetailedMark;
    tbf::state::Create(data);
    if (on) tbf::Handle(CreateFileW(mark.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr));
    else DeleteFileW(mark.c_str());
    const bool is = GetFileAttributesW(mark.c_str()) != INVALID_FILE_ATTRIBUTES;
    Say(is ? L"the detailed log is kept" : L"no detailed log is kept");
    if (is) Say((data + L"\\" + tbf::kDetailedLog).c_str());
    return is == on ? 0 : 1;
}

int Status() {
    tbf::inject::Taskbar taskbar;
    const bool loaded = tbf::inject::FindTaskbar(taskbar) && tbf::inject::Works(taskbar.process);
    const std::wstring data = tbf::DefaultDataDirectory();
    Say(loaded ? L"loaded" : L"not loaded");
    if (tbf::state::FailedLoads(data) >= tbf::state::kMostFailedLoads) Say(L"the crash-loop breaker has tripped");
    return loaded ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && wcscmp(argv[1], tbf::run::kDock) == 0)
        return argc == 4 ? tbf::helper::Run(argv[3], wcstoul(argv[2], nullptr, 10)) : tbf::helper::Run(tbf::DefaultDataDirectory(), 0);
    AttachConsole(ATTACH_PARENT_PROCESS);
    const std::wstring command = argc > 1 ? argv[1] : L"";
    const std::wstring data = tbf::DefaultDataDirectory();
    if (command.compare(0, 7, L"--make-") != 0) tbf::LogOpen(data);  // those are not about this computer
    tbf::Detail(L"loader: %s", command.empty() ? L"at sign-in, or without a command" : command.c_str());
    if (command.empty() || command == L"--load-patiently") return Load(true);
    if (command == L"--load") return Load(false);
    if (command == L"--unload") return Unload();
    if (command == L"--unload-for-setup") return UnloadForSetup(argc > 2 ? _wtoi(argv[2]) : 2, argc > 3 ? Directory(argv[3]) : tbf::ModuleDirectory(nullptr));
    if (command == L"--reload") return Unload() == 0 ? Load(false) : 1;
    if (command == L"--status") return Status();
    if (command == L"--log" && argc > 2) return KeepLog(data, wcscmp(argv[2], L"on") == 0);
    if (command == L"--close" && argc > 2) return Close(argv[2]);
    if (command == L"--repair") {
        tbf::state::Create(data);
        tbf::state::SetFailedLoads(data, 0);
        Unload();  // asked for because it does not work, whatever it says of itself
        return Load(false);
    }
    if (command == L"--refresh-offsets") {  // asked for outright, so it may download
        tbf::state::Create(data);
        tbf::LogOpen(data);
        bool worthRetrying = false;
        const bool offsets = MakeOffsets(tbf::TaskbarFile(), data, true, worthRetrying);
        const bool jump = MakeJump(tbf::jumplist::DllPath(), data, true, worthRetrying);
        return offsets && jump ? 0 : 1;
    }
    if (command == L"--refresh-jump") {  // what Load leaves for later
        RefreshJump(data);
        return 0;
    }
    if (command == L"--refresh-look") {
        RefreshLook(data);
        return 0;
    }
    if (command == L"--make-offsets" && argc > 3) {
        bool worthRetrying = false;
        return MakeOffsets(argv[2], argv[3], true, worthRetrying) ? 0 : 1;
    }
    if (command == L"--make-jump" && argc > 3) {
        bool worthRetrying = false;
        return MakeJump(argv[2], argv[3], true, worthRetrying) ? 0 : 1;
    }
    Say(L"usage: TbfLoader [--load | --unload | --reload | --status | --repair | --log on|off | --refresh-offsets]");
    return 2;
}
