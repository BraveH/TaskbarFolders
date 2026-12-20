// TbfLoader.exe: puts TbfShell.dll into explorer and exits. Nothing stays running.
//
//   TbfLoader.exe              load (does nothing if already loaded)
//   TbfLoader.exe --unload     unhook and leave explorer
//   TbfLoader.exe --reload     both
//   TbfLoader.exe --status     say whether it is loaded
//   TbfLoader.exe --repair     reset the crash-loop breaker and load
//   TbfLoader.exe --close <directory>  close the programs installed there (Setup and uninstall)
//   TbfLoader.exe --refresh-offsets    work out where things are in this Windows build's taskbar,
//                                      and in the DLL behind its right-click list
//   TbfLoader.exe --make-offsets <Taskbar.dll> <directory>   the first into a directory, for testing
//   TbfLoader.exe --make-jump <broker DLL> <directory>       the second, the same way
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../common/inject.h"
#include "../common/state.h"
#include "../common/taskbar.h"
#include "../common/util.h"
#include "../shell/log.h"
#include "symbols.h"

namespace {

void Say(const wchar_t* text) {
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

// Works the offsets out for the Taskbar.dll now on disk, and leaves them in `directory`.
bool MakeOffsets(const std::wstring& dll, const std::wstring& directory, bool mayDownload, bool& worthRetrying) {
    tbf::TaskbarOffsets offsets;
    std::wstring why;
    if (tbf::symbols::Find(dll, directory + L"\\symbols", mayDownload, offsets, why, worthRetrying)) {
        if (tbf::symbols::Save(directory, offsets)) {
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

// After a Windows update has changed Taskbar.dll, if the user lets us fetch its symbols. At sign-in
// the network may not be up yet, so it tries for a few minutes.
void RefreshOffsets(const std::wstring& data) {
    if (tbf::HaveOffsets(data) || !tbf::SymbolDownloadAllowed()) return;
    tbf::state::Create(data);
    tbf::LogOpen(data);
    bool worthRetrying = false;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (MakeOffsets(tbf::TaskbarDllPath(), data, true, worthRetrying) || !worthRetrying) break;
        Sleep(30000);
    }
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

// Whether TbfOpen.exe will find the places for the DLL now on disk.
bool HaveJump(const std::wstring& data) {
    std::vector<BYTE> start(4096);
    const tbf::Handle file(CreateFileW(tbf::jumplist::DllPath().c_str(), GENERIC_READ,
                                       FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    DWORD length = 0;
    if (!file || !ReadFile(file.Get(), start.data(), static_cast<DWORD>(start.size()), &length, nullptr)) return false;
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(start.data());
    if (length < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > length)
        return false;
    const auto headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(start.data() + dos->e_lfanew);
    tbf::jumplist::Layout layout;
    return tbf::jumplist::For(data, headers->FileHeader.TimeDateStamp, headers->OptionalHeader.SizeOfImage, layout);
}

void RefreshJump(const std::wstring& data) {
    if (HaveJump(data) || !tbf::SymbolDownloadAllowed()) return;
    tbf::state::Create(data);
    tbf::LogOpen(data);
    bool worthRetrying = false;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (MakeJump(tbf::jumplist::DllPath(), data, true, worthRetrying) || !worthRetrying) break;
        Sleep(30000);
    }
}

// In a process of its own that takes none of our handles: whoever started us, and may be reading
// what we print, is not kept waiting for a download.
void RefreshJumpLater(const std::wstring& data) {
    if (HaveJump(data) || !tbf::SymbolDownloadAllowed()) return;
    wchar_t self[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    if (!length || length >= ARRAYSIZE(self)) return;
    std::wstring line = L"\"" + std::wstring(self) + L"\" --refresh-jump";
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(self, line.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &startup,
                        &process))
        return;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

int Load() {
    RefreshOffsets(tbf::DefaultDataDirectory());
    const std::wstring dll = tbf::ModuleDirectory(nullptr) + L"\\TbfShell.dll";
    tbf::inject::Result result = tbf::inject::Result::NoTaskbar;
    // At sign-in the taskbar may not be there yet.
    for (int i = 0; i < 60; ++i) {
        result = tbf::inject::Load(dll);
        if (result != tbf::inject::Result::NoTaskbar) break;
        Sleep(1000);
    }
    Say(tbf::inject::Describe(result));
    RefreshJumpLater(tbf::DefaultDataDirectory());
    return result == tbf::inject::Result::Loaded || result == tbf::inject::Result::AlreadyLoaded ? 0 : 1;
}

int Unload() {
    const bool left = tbf::inject::Unload();
    Say(left ? L"unloaded" : L"it did not leave; restarting explorer removes it");
    return left ? 0 : 1;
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

// Ends the programs so that Setup can replace or remove their files. A window is asked to close,
// which is when Settings saves what it still holds. What has not gone after that, or has no window to
// ask, is ended: every file they write is written whole or not at all.
int Close(const std::wstring& where) {
    std::wstring directory = where;
    // A command line turns `"C:\folder\"` into `C:\folder"`.
    while (!directory.empty() && (directory.back() == L'\\' || directory.back() == L'"')) directory.pop_back();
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

int Status() {
    tbf::inject::Taskbar taskbar;
    const bool loaded = tbf::inject::FindTaskbar(taskbar) && tbf::inject::IsLoaded(taskbar.process);
    const std::wstring data = tbf::DefaultDataDirectory();
    Say(loaded ? L"loaded" : L"not loaded");
    if (tbf::state::FailedLoads(data) >= tbf::state::kMostFailedLoads) Say(L"the crash-loop breaker has tripped");
    return loaded ? 0 : 1;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    AttachConsole(ATTACH_PARENT_PROCESS);
    const std::wstring command = argc > 1 ? argv[1] : L"";
    const std::wstring data = tbf::DefaultDataDirectory();
    if (command.empty() || command == L"--load") return Load();
    if (command == L"--unload") return Unload();
    if (command == L"--reload") return Unload() == 0 ? Load() : 1;
    if (command == L"--status") return Status();
    if (command == L"--close" && argc > 2) return Close(argv[2]);
    if (command == L"--repair") {
        tbf::state::Create(data);
        tbf::state::SetFailedLoads(data, 0);
        return Load();
    }
    if (command == L"--refresh-offsets") {  // asked for outright, so it may download
        tbf::state::Create(data);
        tbf::LogOpen(data);
        bool worthRetrying = false;
        const bool offsets = MakeOffsets(tbf::TaskbarDllPath(), data, true, worthRetrying);
        const bool jump = MakeJump(tbf::jumplist::DllPath(), data, true, worthRetrying);
        return offsets && jump ? 0 : 1;
    }
    if (command == L"--refresh-jump") {  // what RefreshJumpLater starts
        RefreshJump(data);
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
    Say(L"usage: TbfLoader [--load | --unload | --reload | --status | --repair | --refresh-offsets]");
    return 2;
}
