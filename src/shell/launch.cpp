#include "launch.h"

#include <windows.h>

#include <strsafe.h>

#include <atomic>
#include <deque>

#include "../common/run.h"
#include "../common/util.h"
#include "log.h"

namespace tbf::launch {
namespace {

SRWLOCK g_lock = SRWLOCK_INIT;
std::deque<Request> g_queue;
HANDLE g_wake;  // auto-reset: the queue has something
HANDLE g_quit;  // manual: finish
HANDLE g_thread;
wchar_t g_helper[MAX_PATH];  // TbfOpen.exe, beside this DLL
bool g_dryRun;
std::atomic<bool> g_editFailed{false};
constexpr DWORD kEditMs = 10000;

HANDLE g_spots;  // the process finding the taskbar's buttons; under the lock
ULONGLONG g_spotsSince;
constexpr ULONGLONG kSpotsMs = 12000;

// Explorer only starts TbfOpen.exe, which does the shell work and ends. Whatever process calls
// ShellExecute is left holding a little more memory every time (tests\leaktest.cpp measures it,
// --launch-control), and explorer must not be that process.
void Run(const Request& request) {
#ifdef TBF_TEST
    // The canaries for the launch runs: each launch loses 32 bytes (6) or a process handle (7).
    static char* volatile lost;
    wchar_t leak[2] = {};
    GetEnvironmentVariableW(L"TBF_TEST_LEAK", leak, ARRAYSIZE(leak));
    if (leak[0] == L'6') lost = new char[32];
#endif
    if (g_dryRun) {
        std::wstring line = request.target + L" " + request.args;
        for (const std::wstring& argument : request.command) line += (line.size() > 1 ? L" | " : L"") + argument;
        Log(L"launch (dry run): verb %d, %s", static_cast<int>(request.verb), line.substr(0, 300).c_str());
        return;
    }
    const wchar_t* verb = request.verb == Verb::RunAsAdmin       ? run::kRunAsAdmin
                          : request.verb == Verb::ShowInExplorer ? run::kShow
                          : request.verb == Verb::Properties     ? run::kProperties
                                                                 : run::kOpen;
    std::wstring line = run::CommandLine(g_helper, verb, request.target, request.args, request.workingDir);
    if (request.verb == Verb::Resolve) {
        line = L"\"" + std::wstring(g_helper) + L"\"";
        run::Append(line, run::kResolve);
        run::Append(line, request.target);
    } else if (request.verb >= Verb::Jump) {
        line = L"\"" + std::wstring(g_helper) + L"\"";
        for (const std::wstring& argument : request.command) run::Append(line, argument);
    }
    if (request.docked) run::Append(line, run::kFromDock);
    STARTUPINFOW startup = {sizeof(startup)};
    startup.dwFlags = STARTF_FORCEOFFFEEDBACK;  // what it starts shows the busy pointer itself
    PROCESS_INFORMATION process = {};
    // Suspended, so that it may take the foreground before it can ask for it.
    if (!CreateProcessW(g_helper, line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &startup,
                        &process)) {
        Log(L"launch: could not start %s (%lu)", g_helper, GetLastError());
        return;
    }
    // Only what has something to show is let take the foreground.
    const bool shows = request.verb < Verb::Resolve || request.verb == Verb::Jump || request.verb == Verb::OpenAll ||
                       request.verb == Verb::Drop;
    if (shows) AllowSetForegroundWindow(process.dwProcessId);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    if (request.verb == Verb::Edit) {
        const HANDLE either[2] = {process.hProcess, g_quit};
        DWORD code = 1;
        if (WaitForMultipleObjects(2, either, FALSE, kEditMs) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.hProcess, &code) || code) {
            Log(L"launch: a change to the folders was not written (%lu)", code);
            g_editFailed = true;
        }
    }
#ifdef TBF_TEST
    if (leak[0] == L'7') return;
#endif
    if (request.verb == Verb::Spots) {
        Lock lock(g_lock);
        if (!g_spots) {
            g_spots = process.hProcess;
            g_spotsSince = GetTickCount64();
            return;
        }
    }
    CloseHandle(process.hProcess);
}

// Other add-ons can hook process creation; a fault in one must not take explorer with it.
// (A function of its own: __try cannot share one with objects that need destroying.)
void RunContained(const Request& request) {
    __try {
        Run(request);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log(L"launch: contained fault 0x%08lX", GetExceptionCode());
    }
}

DWORD WINAPI ThreadMain(void*) {
    const HANDLE handles[2] = {g_quit, g_wake};
    for (bool running = true; running;) {
        const DWORD result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (result != WAIT_OBJECT_0 + 1) running = false;
        for (;;) {
            Request request;
            {
                Lock lock(g_lock);
                if (g_queue.empty()) break;
                request = std::move(g_queue.front());
                g_queue.pop_front();
            }
            if (!running) continue;  // shutting down: drop what is left
            RunContained(request);
        }
    }
    return 0;
}

}  // namespace

void Start(bool dryRun, const std::wstring& moduleDirectory) {
    if (g_thread) return;
    g_dryRun = dryRun;
    StringCchPrintfW(g_helper, ARRAYSIZE(g_helper), L"%s\\TbfOpen.exe", moduleDirectory.c_str());
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_wake && g_quit) g_thread = CreateThread(nullptr, 0, ThreadMain, nullptr, 0, nullptr);
    if (!g_thread) {
        Log(L"launch: could not start (%lu)", GetLastError());
        Stop();
    }
}

void Post(Request request) {
    if (!g_thread) return;
    {
        Lock lock(g_lock);
        if (g_queue.size() >= 32) return;
        g_queue.push_back(std::move(request));
    }
    SetEvent(g_wake);
}

bool EditFailed() {
    return g_editFailed.exchange(false);
}

bool FindingSpots(bool* failed) {
    Lock lock(g_lock);
    *failed = false;
    if (!g_spots) return false;
    if (WaitForSingleObject(g_spots, 0) == WAIT_TIMEOUT) {
        if (GetTickCount64() - g_spotsSince < kSpotsMs) return true;
        TerminateProcess(g_spots, 9);
        *failed = true;
    } else {
        DWORD code = 0;  // it ends itself, with another code than 0, when it gets no answer
        *failed = GetExitCodeProcess(g_spots, &code) && code != 0;
    }
    CloseHandle(g_spots);
    g_spots = nullptr;
    return false;
}

void Stop() {
    if (g_thread) {
        SetEvent(g_quit);
        WaitForSingleObject(g_thread, INFINITE);  // never abandoned: it runs code in this DLL
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    if (g_wake) CloseHandle(g_wake);
    if (g_quit) CloseHandle(g_quit);
    g_wake = g_quit = nullptr;
    Lock lock(g_lock);
    if (g_spots) CloseHandle(g_spots);
    g_spots = nullptr;
    g_queue.clear();
    g_queue.shrink_to_fit();
}

}  // namespace tbf::launch
