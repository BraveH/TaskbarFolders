// An empty stand-in for the panel, for the leak test's control run: whatever a reload of this
// DLL keeps is the cost of loading any DLL, not something our code did. Like the panel it has two
// threads while loaded, because drivers in the process (NVIDIA's among them) allocate for every
// thread that comes and do not give all of it back when the thread goes.
#include <windows.h>

namespace {

HANDLE g_leave;
HANDLE g_threads[2];

DWORD WINAPI Wait(void*) {
    WaitForSingleObject(g_leave, INFINITE);
    return 0;
}

}  // namespace

extern "C" __declspec(dllexport) BOOL TbfPanelStart(const wchar_t*, BOOL, BOOL) {
    g_leave = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    for (HANDLE& thread : g_threads) thread = CreateThread(nullptr, 0, Wait, nullptr, 0, nullptr);
    return g_leave && g_threads[0] && g_threads[1];
}

extern "C" __declspec(dllexport) BOOL TbfPanelReady() { return TRUE; }

extern "C" __declspec(dllexport) void TbfPanelStop() {
    SetEvent(g_leave);
    WaitForMultipleObjects(2, g_threads, TRUE, INFINITE);
    for (HANDLE& thread : g_threads) CloseHandle(thread);
    CloseHandle(g_leave);
}

extern "C" __declspec(dllexport) void TbfTestIsControl() {}
