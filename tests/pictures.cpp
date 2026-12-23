// What the panel actually shows once its animations are over, and what it does to the taskbar under
// it. The other tests ask the panel what it holds; a page can be held, drawn and still not be seen,
// which only a picture tells.
//
//   pictures.exe <dll> <data>     <data> as make-testdata.ps1 makes it
//   pictures.exe <dll> <data> --themes     with a test DLL: light and dark by turns, to see that the
//                                          panel still draws after its graphics are made again
//   pictures.exe <dll> <data> --still      with a test DLL: as with Windows' animation effects off,
//                                          looking at once, so that anything still on its way shows
//   pictures.exe <dll> <data> --recover    with a test DLL: its graphics are lost, once or for good
//
// The panel is opened below the screens, so nothing shows. Exit code: 0 all as expected.
#define NOMINMAX
#include <windows.h>

#include <objbase.h>

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../src/common/product.h"

namespace {

int g_failed;

void Check(bool ok, const char* what) {
    if (ok) return;
    ++g_failed;
    printf("FAIL %s\n", what);
}

LRESULT Ask(HWND window, tbf::Query question, LPARAM extra = 0) {
    return SendMessageW(window, tbf::kQueryMessage, static_cast<WPARAM>(question), extra);
}

void Click(HWND window, LRESULT at) {
    SendMessageW(window, WM_MOUSEMOVE, 0, at);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, at);
    SendMessageW(window, WM_LBUTTONUP, 0, at);
    SendMessageW(window, WM_MOUSELEAVE, 0, 0);
}

struct Seen {
    long drawn = 0;  // pixels that are not empty: the bubble and what is on it
    long clear = 0;  // pixels as bright as text, icons and rims
};

// What the window shows, as the compositor has it.
Seen Look(HWND window) {
    RECT area = {};
    GetWindowRect(window, &area);
    const int width = area.right - area.left, height = area.bottom - area.top;
    const HDC screen = GetDC(nullptr);
    const HDC memory = CreateCompatibleDC(screen);
    const HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
    const HGDIOBJ before = SelectObject(memory, bitmap);
    Check(PrintWindow(window, memory, 2 /* PW_RENDERFULLCONTENT */) != FALSE, "a picture of the panel");
    SelectObject(memory, before);
    BITMAPINFO info = {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    std::vector<BYTE> pixels(static_cast<size_t>(width) * height * 4);
    GetDIBits(screen, bitmap, 0, height, pixels.data(), &info, DIB_RGB_COLORS);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    Seen seen;
    for (size_t at = 0; at < pixels.size(); at += 4) {
        const int level = (pixels[at + 2] * 3 + pixels[at + 1] * 6 + pixels[at]) / 10;
        if (level > 20) ++seen.drawn;
        if (level > 100) ++seen.clear;
    }
    return seen;
}

bool Near(long a, long b) {  // within a tenth
    return std::labs(a - b) * 10 <= b;
}

// A stand-in for the taskbar: its timer number 2 is the one an auto-hiding taskbar hides from.
LONG g_ticks;

LRESULT CALLBACK TrayProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_TIMER && wParam == 2) InterlockedIncrement(&g_ticks);
    return DefWindowProcW(window, message, wParam, lParam);
}

DWORD WINAPI Tray(void* ready) {
    WNDCLASSW windowClass = {};
    windowClass.lpfnWndProc = TrayProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = L"Shell_TrayWnd";
    RegisterClassW(&windowClass);
    const HWND window = CreateWindowExW(
        WS_EX_TOOLWINDOW, windowClass.lpszClassName, L"", WS_POPUP, GetSystemMetrics(SM_CXSCREEN) / 2,
        GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) + 4000, 100, 48, nullptr, nullptr,
        windowClass.hInstance, nullptr);
    SetTimer(window, 2, 50, nullptr);
    SetEvent(static_cast<HANDLE>(ready));
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
    return 0;
}

// How often the stand-in's timer got through in the next half second.
long Ticks() {
    const long before = InterlockedCompareExchange(&g_ticks, 0, 0);
    Sleep(500);
    return InterlockedCompareExchange(&g_ticks, 0, 0) - before;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) return printf("usage: pictures <dll> <data> [--themes]\n"), 2;
    const bool themes = argc > 3 && wcscmp(argv[3], L"--themes") == 0;
    if (themes) SetEnvironmentVariableW(L"TBF_TEST_THEMES", L"1");
    const bool recover = argc > 3 && wcscmp(argv[3], L"--recover") == 0;
    const bool still = argc > 3 && wcscmp(argv[3], L"--still") == 0;
    if (still) SetEnvironmentVariableW(L"TBF_TEST_STILL", L"1");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HMODULE module = LoadLibraryW(argv[1]);
    if (!module) return printf("could not load the DLL\n"), 4;
    const auto start = reinterpret_cast<BOOL (*)(const wchar_t*, BOOL, BOOL)>(GetProcAddress(module, "TbfPanelStart"));
    const auto ready = reinterpret_cast<BOOL (*)()>(GetProcAddress(module, "TbfPanelReady"));
    const auto stop = reinterpret_cast<void (*)()>(GetProcAddress(module, "TbfPanelStop"));
    if (!start || !ready || !stop || !start(argv[2], FALSE, TRUE)) return printf("the panel would not start\n"), 4;
    for (int i = 0; i < 1000 && !ready(); ++i) Sleep(10);
    HWND window = nullptr;
    for (DWORD process = 0; (window = FindWindowExW(nullptr, window, tbf::kPanelClass, nullptr)) != nullptr;) {
        GetWindowThreadProcessId(window, &process);
        if (process == GetCurrentProcessId()) break;
    }
    if (!window) return printf("no panel\n"), 4;

    tbf::OpenRequest request = {};
    request.anchorX = GetSystemMetrics(SM_CXSCREEN) / 2;
    request.anchorY = GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) + 4000;
    wcscpy_s(request.appId, L"TaskbarFolders.Folder.test");
    COPYDATASTRUCT data = {tbf::kOpenRequest, sizeof(request), &request};
    const auto pin = [&] { SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)); };
    // Longer than any animation and the timer that ends it. With animations off, only the few frames
    // it takes to reach the screen: an opening or a step still under way would look faint or small.
    const auto settle = [still] { Sleep(still ? 60 : 900); };

    const HANDLE trayReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!trayReady || !CreateThread(nullptr, 0, Tray, trayReady, 0, nullptr) ||
        WaitForSingleObject(trayReady, 20000) != WAIT_OBJECT_0)
        return printf("no stand-in taskbar\n"), 4;
    Check(Ticks() > 0, "the stand-in taskbar's timer runs");

    if (themes) {
        Seen seen[3];
        for (Seen& each : seen) {
            pin();
            settle();
            each = Look(window);
            pin();
            Sleep(300);
        }
        printf("clear/drawn: %ld/%ld, %ld/%ld, %ld/%ld\n", seen[0].clear, seen[0].drawn, seen[1].clear, seen[1].drawn,
               seen[2].clear, seen[2].drawn);
        const long bright = seen[0].clear > seen[1].clear ? 0 : 1;  // the light one
        Check(Near(seen[1].drawn, seen[0].drawn) && Near(seen[2].drawn, seen[0].drawn), "each draws the whole panel");
        Check(seen[bright].clear > seen[bright].drawn / 2, "one is light");
        Check(seen[1 - bright].clear < seen[1 - bright].drawn / 3, "the next is dark");
        Check(Near(seen[2].clear, seen[0].clear), "and the third is the first again");
    } else if (recover) {
        const auto trouble = reinterpret_cast<void (*)(long, long)>(GetProcAddress(module, "TbfTestTrouble"));
        const auto blocks = reinterpret_cast<long (*)()>(GetProcAddress(module, "TbfTestOwnBlocks"));
        const auto references = reinterpret_cast<unsigned long (*)()>(GetProcAddress(module, "TbfTestDeviceReferences"));
        if (!trouble || !blocks || !references) return printf("not a test DLL\n"), 4;
        const auto shown = [&] { return Ask(window, tbf::Query::Open) == 1 && Look(window).clear > 1000; };
        const auto gone = [&] { return Ask(window, tbf::Query::Open) == 0 && !IsWindowVisible(window) && Ticks() > 0; };
        const auto accepted = [&] { return SendMessageW(window, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data)) != 0; };

        trouble(1, 0);
        pin();
        settle();
        Check(shown(), "a device lost at an opening is made again, and the folder opens");
        trouble(1, 1);  // lost, with a folder already open on the screen
        wcscpy_s(request.appId, L"TaskbarFolders.Folder.paged");
        pin();
        settle();
        Check(gone(), "where it cannot be, nothing is left: no window, and the taskbar is let go");
        pin();
        settle();
        Check(shown(), "and the next click opens the folder");
        pin();  // closes
        Sleep(400);
        trouble(1, 3);
        for (int i = 0; i < 3; ++i) {
            Check(accepted(), "a click is taken while there is hope");
            settle();
            Check(gone(), "and leaves nothing behind when it fails");
        }
        wchar_t title[64] = L"";
        GetWindowTextW(window, title, ARRAYSIZE(title));
        Check(!accepted() && !title[0], "after three it stands down, and says so");
        Check(FindWindowExW(nullptr, nullptr, tbf::kPanelClass, L"") != nullptr, "in a way the loader can look for");
        stop();
        Check(references() == 0, "no device is left");
        const long left = blocks();
        if (left) printf("%ld blocks of our own left\n", left);
        Check(left == 0, "nor memory of our own");
        // What a repair does: loaded afresh.
        trouble(0, 0);
        Check(start(argv[2], FALSE, TRUE) != FALSE, "it starts again");
        for (int i = 0; i < 1000 && !ready(); ++i) Sleep(10);
        window = nullptr;
        for (DWORD process = 0; (window = FindWindowExW(nullptr, window, tbf::kPanelClass, tbf::kPanelTitle)) != nullptr;) {
            GetWindowThreadProcessId(window, &process);
            if (process == GetCurrentProcessId()) break;
        }
        Check(window != nullptr, "and is a working panel to everyone else");
        if (window) {
            pin();
            settle();
            Check(shown(), "that opens folders");
        }
    } else {
        // With animations off, what is seen at once has to be what is still seen much later.
        const auto atOnce = [&](const Seen& early, const char* what) {
            if (!still) return;
            Sleep(900);
            const Seen later = Look(window);
            if (Near(early.clear, later.clear) && Near(early.drawn, later.drawn)) return;
            printf("at once %ld/%ld, later %ld/%ld (clear/drawn)\n", early.clear, early.drawn, later.clear, later.drawn);
            Check(false, what);
        };
        pin();
        settle();
        const Seen open = Look(window);
        atOnce(open, "an opening is all there at once");
        Check(open.clear > 1000, "the folder shows its items");
        Check(Ticks() == 0, "the taskbar's hide timer is held while the panel is open");

        // make-testdata.ps1: item 3 of the folder is a folder, with fewer items.
        Click(window, Ask(window, tbf::Query::Cell, 3));
        settle();
        Check(Ask(window, tbf::Query::Depth) == 1, "stepped into the folder");
        const Seen inside = Look(window);
        atOnce(inside, "a step into a folder is all there at once");
        Check(inside.clear > open.clear / 4, "its items can be seen once the step is over");
        Check(Ticks() == 0, "and held in a subfolder too");

        // ...and one level further down: item 0 there is a folder again.
        Click(window, Ask(window, tbf::Query::Cell, 0));
        settle();
        Check(Ask(window, tbf::Query::Depth) == 2, "stepped into the folder inside it");
        Check(Look(window).clear > 1000, "its items can be seen too");

        SendMessageW(window, WM_KEYDOWN, VK_BACK, 0);
        settle();
        Check(Near(Look(window).clear, inside.clear), "one level back, it looks as it did");
        SendMessageW(window, WM_KEYDOWN, VK_BACK, 0);
        settle();
        const Seen back = Look(window);
        Check(Near(back.clear, open.clear) && Near(back.drawn, open.drawn), "back again, it looks as it did");

        Click(window, Ask(window, tbf::Query::Cell, 3));
        Sleep(100);  // mid-step
        pin();       // closes
        Sleep(700);
        pin();
        settle();
        const Seen again = Look(window);
        Check(Near(again.clear, open.clear) && Near(again.drawn, open.drawn), "reopened after closing mid-step");

        pin();  // closes
        Sleep(300);
        Check(Ticks() > 0, "the timer runs again once the panel is closed");

        // make-testdata.ps1: a folder cut into four pages of eight.
        wcscpy_s(request.appId, L"TaskbarFolders.Folder.paged");
        pin();
        settle();
        const Seen first = Look(window);
        Check(Ask(window, tbf::Query::Pages) == 4 && first.clear > 1000, "a paged folder shows its first page");
        SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
        for (int i = 0; i < 100 && Ask(window, tbf::Query::Sliding) == 1; ++i) Sleep(20);
        settle();
        const Seen second = Look(window);
        Check(Ask(window, tbf::Query::Page) == 1 && Ask(window, tbf::Query::Sliding) == 0, "the page is turned");
        Check(second.clear > first.clear / 2, "and its items can be seen once the slide is over");
        pin();  // closes
        Sleep(300);

        if (g_failed)
            printf("open %ld/%ld, inside %ld/%ld, back %ld/%ld, again %ld/%ld (clear/drawn)\n", open.clear, open.drawn,
                   inside.clear, inside.drawn, back.clear, back.drawn, again.clear, again.drawn);
    }

    stop();
    FreeLibrary(module);
    CoUninitialize();
    printf(g_failed ? "%d check(s) failed\n" : "all checks passed\n", g_failed);
    return g_failed ? 1 : 0;
}
