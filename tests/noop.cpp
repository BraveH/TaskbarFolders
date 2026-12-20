// What the leak test's launch runs start: it says that it ran, and ends. No window, nothing shown.
#include <windows.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    wchar_t name[128] = {};  // the leak test run that wants to hear of it
    const DWORD length = GetEnvironmentVariableW(L"TBF_TEST_LAUNCHED", name, ARRAYSIZE(name));
    const HANDLE ran = length && length < ARRAYSIZE(name) ? OpenSemaphoreW(SEMAPHORE_MODIFY_STATE, FALSE, name) : nullptr;
    if (ran) {
        ReleaseSemaphore(ran, 1, nullptr);
        CloseHandle(ran);
    }
    return 0;
}
