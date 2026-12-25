// Getting TbfShell.dll into explorer, and asking it to leave. Used by the loader and the stub.
#pragma once
#include <windows.h>
#include <strsafe.h>
#include <tlhelp32.h>

#include <string>

#include "product.h"
#include "util.h"

namespace tbf::inject {

struct Taskbar {
    DWORD process = 0;
    DWORD thread = 0;
    HWND window = nullptr;
};

enum class Result { Loaded, AlreadyLoaded, NoTaskbar, Busy, Refused, WrongProcessor };

inline const wchar_t* Describe(Result result) {
    switch (result) {
        case Result::Loaded: return L"loaded";
        case Result::AlreadyLoaded: return L"already loaded";
        case Result::NoTaskbar: return L"the taskbar was not found";
        case Result::Busy: return L"a file copy or move is in progress; try again when it has finished";
        case Result::WrongProcessor: return L"this needs a computer with an x64 processor";
        default: return L"explorer did not load it (see shell.log in %LOCALAPPDATA%\\TaskbarFolders)";
    }
}

// The primary taskbar's process and thread, only if it really is Windows' own explorer.exe. Any
// program can make a window of the taskbar's class, so every one is looked at.
inline bool FindTaskbar(Taskbar& out) {
    wchar_t explorer[MAX_PATH] = {};
    const UINT length = GetSystemWindowsDirectoryW(explorer, ARRAYSIZE(explorer));
    if (!length || length >= ARRAYSIZE(explorer) || FAILED(StringCchCatW(explorer, ARRAYSIZE(explorer), L"\\explorer.exe")))
        return false;
    for (HWND tray = nullptr; (tray = FindWindowExW(nullptr, tray, L"Shell_TrayWnd", nullptr)) != nullptr;) {
        out.thread = GetWindowThreadProcessId(tray, &out.process);
        const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, out.process));
        wchar_t image[MAX_PATH] = {};
        DWORD size = ARRAYSIZE(image);
        if (out.thread && process && QueryFullProcessImageNameW(process.Get(), 0, image, &size) &&
            _wcsicmp(image, explorer) == 0) {
            out.window = tray;
            return true;
        }
    }
    return false;
}

inline std::wstring NameFor(const wchar_t* prefix, DWORD process) {
    wchar_t name[96];
    StringCchPrintfW(name, ARRAYSIZE(name), L"%s%lu", prefix, process);
    return name;
}

inline bool IsLoaded(DWORD process) {
    return static_cast<bool>(Handle(OpenMutexW(SYNCHRONIZE, FALSE, NameFor(kLoadedMutex, process).c_str())));
}

// The panel's window in that process. Others can have one too (the tests load the DLL themselves).
// One that has stood down has no title left.
inline HWND PanelOf(DWORD process, const wchar_t* title = kPanelTitle) {
    for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, kPanelClass, title)) != nullptr;) {
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner == process) return window;
    }
    return nullptr;
}

// Whether it is in and answering. One that is only just loading, which at a busy sign-in takes a
// while, is waited for; one that has stood down is not.
inline bool Works(DWORD process) {
    for (int i = 0; i < 50 && IsLoaded(process); ++i) {
        if (PanelOf(process)) return true;
        if (PanelOf(process, L"")) return false;
        Sleep(100);
    }
    return false;
}

// On an ARM computer x64 programs run, but explorer is not one of them: the DLL can never go in, and
// a message hook set on its thread would keep the taskbar waiting for ours to answer.
inline bool RightProcessor() {
    USHORT process = 0, computer = 0;
    return !IsWow64Process2(GetCurrentProcess(), &process, &computer) || computer == IMAGE_FILE_MACHINE_AMD64;
}

// The window of a file copy or move under way in that Explorer. It keeps the window after the first one, unseen, and uses it
// again for the next: only one that can be seen says that something is being copied. Those of other programs are theirs.
inline HWND Copying(DWORD process) {
    for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, L"OperationStatusWindow", nullptr)) != nullptr;) {
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner == process && IsWindowVisible(window)) return window;
    }
    return nullptr;
}

enum class Has { No, Yes, Unknown };

inline Has HasModule(DWORD process, const wchar_t* name) {
    HANDLE list = INVALID_HANDLE_VALUE;
    // It says so when the process has loaded something meanwhile: again, then.
    for (int i = 0; i < 20 && list == INVALID_HANDLE_VALUE; ++i)
        if ((list = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, process)) == INVALID_HANDLE_VALUE && GetLastError() != ERROR_BAD_LENGTH) break;
    const Handle modules(list);
    MODULEENTRY32W module = {sizeof(module)};
    if (!modules || !Module32FirstW(modules.Get(), &module)) return Has::Unknown;
    do {
        if (_wcsicmp(module.szModule, name) == 0) return Has::Yes;
    } while (Module32NextW(modules.Get(), &module));
    return Has::No;
}

// Whether another program draws the taskbar in that Explorer, as StartAllBack does: Windows' own is not in it then, and
// where things are in Taskbar.dll does not matter.
inline bool OthersTaskbar(const Taskbar& taskbar) {
    return ButtonsOf(taskbar.window) && HasModule(taskbar.process, L"Taskbar.dll") == Has::No;
}

// Loads the DLL through a message hook on the taskbar's thread, then removes the hook; the DLL
// keeps itself mapped. Returns once it has said it is in, or after ten seconds. `error` is Windows' own when the DLL's
// file could not be loaded here or the hook not be set, neither of which has to do with Explorer.
inline Result Load(const std::wstring& dll, DWORD& error) {
    error = 0;
    // A full path or nothing: "\TbfShell.dll", which a caller's failure to find its own folder would
    // give, names whatever is at the root of the current drive.
    if (dll.size() < 3 || (dll[1] != L':' && dll.compare(0, 2, L"\\\\") != 0)) return Result::Refused;
    if (!RightProcessor()) return Result::WrongProcessor;
    Taskbar taskbar;
    if (!FindTaskbar(taskbar)) return Result::NoTaskbar;
    if (IsLoaded(taskbar.process)) return Result::AlreadyLoaded;
    // Explorer has only just started: it is not yet to be seen whose taskbar it is.
    if (!ButtonsOf(taskbar.window) && HasModule(taskbar.process, L"Taskbar.dll") != Has::Yes) return Result::NoTaskbar;
    // A crash of explorer would abort a copy or move under way, so do not load while one is open.
    if (Copying(taskbar.process)) return Result::Busy;

    const HMODULE module = LoadLibraryW(dll.c_str());
    if (!module) error = GetLastError();
    const auto procedure = module ? reinterpret_cast<HOOKPROC>(GetProcAddress(module, "TbfHookProc")) : nullptr;
    const HHOOK hook = procedure ? SetWindowsHookExW(WH_GETMESSAGE, procedure, module, taskbar.thread) : nullptr;
    if (procedure && !hook) error = GetLastError();
    Result result = Result::Refused;
    if (hook) {
        PostThreadMessageW(taskbar.thread, WM_NULL, 0, 0);  // makes the taskbar thread run the hook
        for (int i = 0; i < 100 && result == Result::Refused; ++i) {
            Sleep(100);
            // The mutex is created first and closed again if the DLL declines, so ask for the
            // panel's window too.
            if (IsLoaded(taskbar.process) && PanelOf(taskbar.process)) result = Result::Loaded;
        }
        UnhookWindowsHookEx(hook);
        PostThreadMessageW(taskbar.thread, WM_NULL, 0, 0);
    }
    if (module) FreeLibrary(module);
    return result;
}


// Whether the process still has the DLL mapped. Its file cannot be replaced until it has not, and it
// stays mapped a moment after the DLL has said it is leaving.
inline bool Mapped(DWORD process) { return HasModule(process, L"TbfShell.dll") == Has::Yes; }

// Asks the DLL to unhook and leave, and waits until it has.
inline bool Unload() {
    Taskbar taskbar;
    if (!FindTaskbar(taskbar) || !IsLoaded(taskbar.process)) return true;
    const Handle event(OpenEventW(EVENT_MODIFY_STATE, FALSE, NameFor(kUnloadEvent, taskbar.process).c_str()));
    if (!event || !SetEvent(event.Get())) return false;
    for (int i = 0; i < 150; ++i) {
        if (!IsLoaded(taskbar.process) && !Mapped(taskbar.process)) {
            Sleep(100);  // the file itself is let go just after
            return true;
        }
        Sleep(100);
    }
    return false;
}

}  // namespace tbf::inject
