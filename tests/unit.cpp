// Checks of the parts that need no window: the JSON reader, the configuration, the layout.
#include <windows.h>

#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "../src/open/destinations.h"
#include "../src/open/dockplace.h"
#include "../src/open/manager.h"
#include "../src/open/patience.h"

#include "../src/common/drag.h"
#include "../src/common/inject.h"
#include "../src/common/jumplayout.h"
#include "../src/common/route.h"
#include "../src/common/run.h"
#include "../src/common/spare.h"
#include "../src/common/taskbar.h"
#include "../src/loader/known.h"
#include "../src/shell/apps.h"
#include "../src/shell/cards.h"
#include "../src/shell/config.h"
#include "../src/shell/edit.h"
#include "../src/shell/json.h"
#include "../src/shell/layout.h"
#include "../src/shell/look.h"
#include "../src/shell/rows.h"
#include "../src/shell/theme.h"

void FolderChecks();  // folders.cpp

static int g_failed;

void Check(bool ok, const char* what) {
    if (ok) return;
    ++g_failed;
    std::printf("FAIL %s\n", what);
}

namespace {

bool Parses(const char* text) {
    tbf::json::Value value;
    std::wstring error;
    return tbf::json::Parse(text, std::strlen(text), value, &error);
}

void Json() {
    Check(Parses("{}"), "empty object");
    Check(Parses("\xEF\xBB\xBF [1, -2.5e3, true, false, null, \"a\\u00e9\\n\"]"), "values with a byte order mark");
    for (const char* bad : {"", "{", "}", "[1,]", "{\"a\":}", "{a:1}", "[1 2]", "\"abc", "\"\\x\"", "nul", "01x", "{} {}",
                            "\"\x01\"", "\xFF\xFE", "-", "1.2.3"})
        Check(!Parses(bad), bad);
    Check(!Parses(std::string(5000, '[').c_str()), "very deep nesting is refused, not a crash");
    std::string deep(150, '[');
    deep += std::string(150, ']');
    Check(Parses(deep.c_str()), "150 levels are fine");
}

void Colours() {
    BYTE palette[32] = {};  // shade n is (10n+5, 10n+6, 10n+7)
    for (int shade = 0; shade < 8; ++shade)
        for (int part = 0; part < 3; ++part) palette[4 * shade + part] = static_cast<BYTE>(10 * shade + 5 + part);
    const tbf::Theme dark = tbf::MakeTheme(false, false, palette), light = tbf::MakeTheme(true, false, palette);
    Check(tbf::MakeTheme(false, false, nullptr) == tbf::Theme(), "before Windows is asked, as in dark mode");
    Check(dark.accent == 0x0F1011, "dark mode takes a lighter shade of the accent");
    Check(light.accent == 0x2D2E2F, "light mode takes a darker one");
    Check(dark.body != light.body && dark.ink != light.ink && dark.onAccent == 0xFFFFFF, "light and dark differ");
    Check(tbf::MakeTheme(false, true, palette).body == 0x373839, "the accent on the taskbar is on the panel too");
    Check(tbf::MakeTheme(true, true, palette) == light, "but the taskbar takes it in dark mode only");
    std::memset(palette, 0xF0, sizeof(palette));
    Check(tbf::MakeTheme(false, false, palette).onAccent == 0x000000, "dark text on a pale accent");
    const BYTE older[32] = {0xA6, 0xD8, 0xFF, 0, 0x76, 0xB9, 0xED, 0, 0x42, 0x9C, 0xE3, 0, 0x00, 0x78, 0xD7, 0,
                            0x00, 0x5A, 0x9E, 0, 0x00, 0x42, 0x75, 0, 0x00, 0x26, 0x42, 0, 0xF7, 0x63, 0x0C, 0};
    // The colours are what Windows 10 22H2 shows, read off its screen.
    const tbf::Theme solid = tbf::OlderTheme(false, false, false, older), lit = tbf::OlderTheme(true, false, false, older),
                     tinted = tbf::OlderTheme(false, true, false, older);
    Check(solid.body == 0x101010 && solid.bar == 0xFF76B9ED, "Windows 10's dark taskbar, and its line under what runs");
    Check(lit.body == 0xE4E4E4 && lit.bar == 0xFF0078D7 && lit.light, "its light one");
    Check(tinted.body == 0x004275 && tinted.bar == 0xFF9AC9ED, "and the one in the accent");
    Check(solid.wash == 0 && solid.corner <= 1 && !(solid == tbf::MakeTheme(false, false, older)), "nothing is round there");
    Check(tbf::OlderTheme(false, true, true, nullptr).body == 0x1F1F1F, "without an accent that is known, plain dark");
    const tbf::Theme contrast = tbf::ContrastTheme(0x00332211, 0x0000FFFF, 0x00FF8000, 0x00010203);
    Check(contrast.body == 0x112233 && contrast.ink == 0xFFFF00 && contrast.accent == 0x0080FF &&
              contrast.onAccent == 0x030201 && contrast.edge == contrast.ink && contrast.line == 1.0f,
          "a contrast theme's own colours, the right way round");
}

void Offsets() {
    tbf::TaskbarOffsets read;
    const char* good = "TBF1 CB8CDBEF 3B5000 2350A0 7 12E190 235D90 13 A3A0\r\n";
    Check(tbf::ParseOffsets(good, std::strlen(good), read) && read.timeDateStamp == 0xCB8CDBEF &&
              read.launchSlot == 7 && read.getAppIdSlot == 0x13 && read.getAppId == 0xA3A0,
          "offsets are read");
    for (const char* bad : {"", "TBF1", "TBF2 1 2 3 4 5 6 7 8", "TBF1 1 2000 10 7 20 30", "TBF1 1 2000 10 7 20 30 3 zz",
                            "TBF1 1 2000 2000 7 20 30 3 40", "TBF1 1 2000 1FF8 7 20 30 3 40",
                            "TBF1 1 2000 10 200 20 30 3 40", "TBF1 1 2000 10 7 20000 30 3 40",
                            "TBF1 100000000 2000 10 7 20 30 3 40"})
        Check(!tbf::ParseOffsets(bad, std::strlen(bad), read), bad);
    Check(tbf::Plausible(tbf::BuiltInOffsets()), "the built-in offsets are plausible");

    IMAGE_NT_HEADERS64 headers = {};
    headers.FileHeader.TimeDateStamp = tbf::BuiltInOffsets().timeDateStamp;
    headers.OptionalHeader.SizeOfImage = tbf::BuiltInOffsets().sizeOfImage;
    Check(tbf::OffsetsFor(L"Z:\\nowhere", headers, read), "the built-in offsets are used where they fit");
    ++headers.FileHeader.TimeDateStamp;
    Check(!tbf::OffsetsFor(L"Z:\\nowhere", headers, read), "and nothing where they do not and there is no file");

    // As after a Windows update: the file TbfLoader wrote is for the new Taskbar.dll.
    wchar_t temporary[MAX_PATH] = {};
    GetTempPathW(ARRAYSIZE(temporary), temporary);
    const std::wstring directory = temporary + std::wstring(L"tbf-unit-") + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(directory.c_str(), nullptr);
    char text[200];
    const int length = std::snprintf(text, sizeof(text), "TBF1 %lX 3B5000 2350A0 7 12E190 235D90 13 A3A0\r\n",
                                     headers.FileHeader.TimeDateStamp);
    headers.OptionalHeader.SizeOfImage = 0x3B5000;
    const std::wstring path = directory + L"\\offsets.txt";
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD written = 0;
    Check(file != INVALID_HANDLE_VALUE && WriteFile(file, text, length, &written, nullptr), "an offsets file to read");
    CloseHandle(file);
    Check(tbf::OffsetsFor(directory, headers, read) && read.timeDateStamp == headers.FileHeader.TimeDateStamp,
          "offsets from the file are used where the built-in ones do not fit");
    ++headers.OptionalHeader.SizeOfImage;
    Check(!tbf::OffsetsFor(directory, headers, read), "but not if the file is for another Taskbar.dll");
    DeleteFileW(path.c_str());
    RemoveDirectoryW(directory.c_str());
}

// The table TbfLoader carries (this program carries it too).
void KnownPlaces() {
    const std::string table = tbf::known::Table();
    int offsets = 0, routes = 0, lists = 0, bad = 0;
    for (size_t at = 0, end; (end = table.find('\n', at)) != std::string::npos; at = end + 1) {
        const std::string line = table.substr(at, end + 1 - at);
        if (line[0] == '#') continue;
        tbf::TaskbarOffsets o;
        tbf::Route route;
        tbf::jumplist::Layout layout;
        std::string found;
        if (tbf::ParseOffsets(line.c_str(), line.size(), o)) ++offsets, found = tbf::known::Line(table, "TBF1", o.timeDateStamp, o.sizeOfImage);
        else if (tbf::Parse(line.c_str(), route)) ++routes, found = tbf::known::Line(table, "TBFL2", route.timeDateStamp, route.sizeOfImage);
        else if (tbf::jumplist::Parse(line.c_str(), layout)) ++lists, found = tbf::known::Line(table, "TBFJ1", layout.timeDateStamp, layout.sizeOfImage);
        if (found != line) ++bad, std::printf("     %s", line.c_str());
    }
    Check(!bad, "every line of the table is good and can be found");
    Check(offsets >= 130 && routes >= 100 && lists >= 80, "the table has the builds there are");

    // What was worked out in other ways, here and in the program, is in it the same.
    const tbf::TaskbarOffsets ours = tbf::BuiltInOffsets();
    tbf::TaskbarOffsets same;
    const std::string line = tbf::known::Line(table, "TBF1", ours.timeDateStamp, ours.sizeOfImage);
    if (!line.empty())  // this computer's own may be newer than the table
        Check(tbf::ParseOffsets(line.c_str(), line.size(), same) && std::memcmp(&same, &ours, sizeof(same)) == 0, "the build it was made on, as the build script has it");
    const tbf::Route route = tbf::BuiltInRoute();
    Check(tbf::known::Line(table, "TBFL2", route.timeDateStamp, route.sizeOfImage) == tbf::Format(route), "the way that is built in");
    const tbf::jumplist::Layout list = tbf::jumplist::BuiltIn();
    Check(tbf::known::Line(table, "TBFJ1", list.timeDateStamp, list.sizeOfImage) == tbf::jumplist::Format(list), "the list's places that are built in");

    const std::string few = "# first\r\nTBF1 1A 2000 3\r\nTBF1 1A 20 4\r\nTBFL2 1A 2000 5\r\nTBF1 7 8 9";
    Check(tbf::known::Line(few, "TBF1", 0x1A, 0x20) == "TBF1 1A 20 4\r\n", "a line is found by both numbers, whole");
    Check(tbf::known::Line(few, "TBFL2", 0x1A, 0x2000) == "TBFL2 1A 2000 5\r\n" && tbf::known::Line(few, "TBFL2", 0x1A, 0x20).empty(), "and by its kind");
    Check(tbf::known::Line(few, "TBF1", 7, 8).empty(), "one cut short is none");
}

// Explorer keeps the window of its first copy, unseen: that one must not keep the folders out.
void CopyWindows() {
    WNDCLASSW type = {};
    type.lpfnWndProc = DefWindowProcW;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"OperationStatusWindow";
    RegisterClassW(&type);
    const DWORD own = GetCurrentProcessId();
    const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"", WS_POPUP, -32000, -32000, 1, 1, nullptr, nullptr, type.hInstance, nullptr);
    Check(window && !tbf::inject::Copying(own), "a copy window that is not shown is no copy");
    ShowWindow(window, SW_SHOWNOACTIVATE);
    Check(tbf::inject::Copying(own) == window, "one that is shown is");
    Check(tbf::inject::Copying(own + 1) == nullptr, "but not another program's");
    DestroyWindow(window);
    Check(!tbf::inject::Copying(own), "nor when it has gone");
    UnregisterClassW(type.lpszClassName, type.hInstance);
}

// Whose taskbar it is goes by the list in it, which comes after its window.
void ListsOfButtons() {
    const HINSTANCE self = GetModuleHandleW(nullptr);
    const wchar_t* const names[] = {L"Test.Tray", L"ReBarWindow32", L"MSTaskSwWClass", L"MSTaskListWClass"};
    HWND made[4] = {};
    Check(!tbf::ButtonsOf(nullptr), "no taskbar, no list");
    for (int i = 0; i < 4; ++i) {
        WNDCLASSW type = {};
        type.lpfnWndProc = DefWindowProcW;
        type.hInstance = self;
        type.lpszClassName = names[i];
        RegisterClassW(&type);
        made[i] = CreateWindowExW(0, names[i], L"", i ? WS_CHILD : WS_POPUP, 0, 0, 1, 1, i ? made[i - 1] : nullptr, nullptr, self, nullptr);
        Check(made[i] && tbf::ButtonsOf(made[0]) == (i == 3 ? made[3] : nullptr), "the list is found once it is there, and nothing before");
    }
    DestroyWindow(made[0]);
    for (const wchar_t* name : names) UnregisterClassW(name, self);
}

void JumpPlaces() {
    namespace jumplist = tbf::jumplist;
    const jumplist::Layout builtIn = jumplist::BuiltIn();
    Check(jumplist::Plausible(builtIn), "the built-in places are plausible");
    const std::string good = jumplist::Format(builtIn);
    jumplist::Layout read;
    Check(jumplist::Parse(good.c_str(), read) && jumplist::Format(read) == good, "jump.txt reads back as written");
    for (std::string bad : {std::string(), std::string("TBFJ1"), std::string("TBFJ2") + good.substr(5),
                            good.substr(0, good.size() - 5), good.substr(0, good.size() - 2) + " 7\r\n",
                            good.substr(0, good.size() - 4) + "zz\r\n"})
        Check(!jumplist::Parse(bad.c_str(), read), "a damaged jump.txt is refused");
    for (const DWORD place : {0u, 5u, 200u}) {
        jumplist::Layout silly = builtIn;
        silly.params[jumplist::Method] = place;
        Check(!jumplist::Parse(jumplist::Format(silly).c_str(), read), "as is a place no function could be at");
    }

    Check(jumplist::For(L"Z:\\nowhere", builtIn.timeDateStamp, builtIn.sizeOfImage, read),
          "the built-in places are used for their DLL");
    Check(!jumplist::For(L"Z:\\nowhere", builtIn.timeDateStamp + 1, builtIn.sizeOfImage, read),
          "and none for another with no file");

    wchar_t temporary[MAX_PATH] = {};
    GetTempPathW(ARRAYSIZE(temporary), temporary);
    const std::wstring directory = temporary + std::wstring(L"tbf-unit-jump-") + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(directory.c_str(), nullptr);
    jumplist::Layout other = builtIn;
    ++other.timeDateStamp;
    const std::string text = jumplist::Format(other);
    const std::wstring path = directory + L"\\jump.txt";
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD written = 0;
    Check(file != INVALID_HANDLE_VALUE &&
              WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr),
          "a jump.txt to read");
    CloseHandle(file);
    Check(jumplist::For(directory, other.timeDateStamp, other.sizeOfImage, read), "places from the file are used");
    Check(!jumplist::For(directory, other.timeDateStamp, other.sizeOfImage + 1, read), "for that DLL only");
    DeleteFileW(path.c_str());
    RemoveDirectoryW(directory.c_str());
}

void Configuration() {
    const char* text =
        "{\"settings\":{\"maxWidthPercent\":60,\"keepTaskbarShown\":false},\"folders\":["
        "{\"id\":\"a\",\"name\":\"A\",\"items\":[{\"name\":\"x\",\"target\":\"C:\\\\x.exe\",\"icon\":\"..\\\\evil.png\"},"
        "{\"name\":\"F\",\"kind\":\"folder\",\"columns\":3,\"items\":[{\"name\":\"y\",\"target\":\"y\",\"icon\":\"1.png\"}]}]},"
        "{\"id\":\"b\",\"appId\":\"TaskbarFolders.SpikeTest\",\"name\":\"B\",\"items\":[]},"
        "{\"id\":\"c\",\"view\":\"pages\",\"sizing\":\"grid\",\"maxColumns\":5,\"maxRows\":0,\"items\":[]},"
        "{\"id\":\"d\",\"maxColumns\":5,\"maxRows\":2,\"items\":[]},"
        "{\"name\":\"no id\",\"items\":[]}]}";
    std::wstring error;
    const auto config = tbf::ParseConfig(text, std::strlen(text), &error);
    Check(config != nullptr, "a configuration parses");
    if (!config) return;
    Check(config->folders.size() == 4, "a folder without an id is left out");
    const tbf::Folder* c = config->Find(L"TaskbarFolders.Folder.c");
    Check(c && c->paged && c->size.columns == 5 && c->size.rows == 3 && !c->size.exact, "pages and a limit, a silly number put right");
    const tbf::Folder* d = config->Find(L"TaskbarFolders.Folder.d");
    Check(d && !d->paged && !d->size.columns && !d->size.rows && !d->fill.chosen, "scrolling and the screen's share unless said");
    Check(config->settings.maxWidthShare > 0.59f && !config->settings.keepTaskbarShown, "settings");
    const tbf::Folder* a = config->Find(L"taskbarfolders.folder.A");
    Check(a && a->items.size() == 2, "found by AppUserModelID, any case");
    if (a && a->items.size() == 2) {
        Check(a->items[0].icon.empty(), "an icon that is a path is refused");
        Check(a->items[1].isFolder && a->items[1].columns == 3 && a->items[1].items.size() == 1, "a nested folder");
    }
    Check(config->Find(L"TaskbarFolders.SpikeTest") != nullptr, "a folder can claim an AppUserModelID");
    Check(c && config->Find(L"TaskbarFolders.Folder.c.0badc0de") == c, "a later identity of a folder's pin finds it");
    Check(config->Find(L"TaskbarFolders.Folder.b.1") == config->Find(L"TaskbarFolders.SpikeTest"),
          "also for a folder that claimed an AppUserModelID");
    Check(!config->Find(L"TaskbarFolders.Folder.cc") && !config->Find(L"TaskbarFolders.Folder.") &&
              !config->Find(L"TaskbarFolders.Folder..c") && !config->Find(L"Other.Folder.c"),
          "but no other identity does");
    Check(!tbf::ParseConfig("[]", 2, &error), "a list is not a configuration");

    Check(config->settings.fileManager.program.empty(), "directories open as Windows has it, unless said");
    const char* managed =
        "{\"settings\":{\"fileManager\":{\"name\":\"Arke\",\"program\":\"C:\\\\a.exe\",\"open\":\"\\\"%1\\\"\",\"show\":7}},\"folders\":[]}";
    const auto chosen = tbf::ParseConfig(managed, std::strlen(managed), &error);
    Check(chosen && chosen->settings.fileManager.name == L"Arke" && chosen->settings.fileManager.program == L"C:\\a.exe" &&
              chosen->settings.fileManager.open == L"\"%1\"" && chosen->settings.fileManager.show.empty(), "or in the file manager that is named");

    // The bar under a folder: for anything inside, or only for what is right in it.
    const char* nested =
        "{\"folders\":[{\"id\":\"a\",\"items\":[{\"name\":\"top\",\"target\":\"t\"},{\"name\":\"In\",\"kind\":\"folder\",\"markDirect\":true,"
        "\"items\":[{\"name\":\"middle\",\"target\":\"m\"},{\"name\":\"Deep\",\"kind\":\"folder\",\"items\":[{\"name\":\"low\",\"target\":\"l\"}]}]}]}]}";
    const auto marks = tbf::ParseConfig(nested, std::strlen(nested), &error);
    Check(marks && marks->folders.size() == 1 && !marks->folders[0].markDirect && marks->folders[0].items[1].markDirect, "which bar a folder has is read");
    if (marks) {
        tbf::Folder root = marks->folders[0];
        const tbf::Item inside = root.items[1], deep = inside.items[1];
        const auto only = [](const wchar_t* name) { return [name](const tbf::Item& program) { return program.name == name; }; };
        Check(Marked(root, only(L"top")) && Marked(root, only(L"middle")) && Marked(root, only(L"low")) && !Marked(root, only(L"none")),
              "any program inside, whatever the folders on the way have");
        Check(Marked(inside, only(L"middle")) && !Marked(inside, only(L"low")) && Marked(deep, only(L"low")), "or only one right in it");
        root.markDirect = true;
        Check(Marked(root, only(L"top")) && !Marked(root, only(L"middle")) && !Marked(root, only(L"low")), "also for a folder on the taskbar");
    }

    // Size and order come from the folder it is in, unless it has its own.
    const char* sized =
        "{\"folders\":[{\"id\":\"a\",\"sizing\":\"grid\",\"maxColumns\":5,\"maxRows\":2,\"exactSize\":true,\"fill\":\"up-left-turning\",\"items\":["
        "{\"name\":\"As it\",\"kind\":\"folder\",\"items\":[{\"name\":\"Deep\",\"kind\":\"folder\",\"items\":[]}]},"
        "{\"name\":\"Own\",\"kind\":\"folder\",\"sizing\":\"grid\",\"maxColumns\":7,\"maxRows\":3,\"items\":[{\"name\":\"Below\",\"kind\":\"folder\",\"items\":[]}]},"
        "{\"name\":\"Share\",\"kind\":\"folder\",\"sizing\":\"screen\",\"fill\":\"left-down\",\"items\":[{\"name\":\"Files\",\"live\":\"C:\\\\\",\"kind\":\"folder\"}]},"
        "{\"name\":\"Odd\",\"kind\":\"folder\",\"sizing\":\"round\",\"fill\":\"sideways\",\"items\":[]}]}]}";
    const auto sizes = tbf::ParseConfig(sized, std::strlen(sized), &error);
    Check(sizes && sizes->folders.size() == 1 && sizes->folders[0].items.size() == 4, "folders with sizes");
    if (!sizes || sizes->folders.size() != 1 || sizes->folders[0].items.size() != 4) return;
    const auto is = [](const tbf::Item& folder, int columns, int rows, bool exact) {
        return folder.size.columns == columns && folder.size.rows == rows && folder.size.exact == exact;
    };
    const tbf::Item& top = sizes->folders[0];
    const tbf::Filling up = {true, true, true, true, true}, left = {false, true, false, false, true};
    Check(is(top, 5, 2, true) && top.fill == up, "a size and an order are read");
    Check(is(top.items[0], 5, 2, true) && is(top.items[0].items[0], 5, 2, true) && top.items[0].items[0].fill == up, "and go for the folders inside, however deep");
    Check(is(top.items[1], 7, 3, false) && is(top.items[1].items[0], 7, 3, false) && top.items[1].fill == up, "but for one with a size of its own, and those in it");
    Check(is(top.items[2], 0, 0, false) && is(top.items[2].items[0], 0, 0, false) && top.items[2].items[0].fill == left, "the screen's share can be a folder's own, too");
    Check(is(top.items[3], 5, 2, true) && top.items[3].fill == up, "what cannot be understood is as if it were not there");
    // In another place, it has what goes there.
    tbf::Item none;
    tbf::edit::Address landed;
    const tbf::edit::Address root = {0, {}};
    const auto moved = tbf::edit::Apply(*sizes, {tbf::edit::Change::Kind::Move, root.Child(0), root.Child(1), -1}, none, landed);
    const tbf::Item* there = moved ? tbf::edit::At(*moved, landed) : nullptr;
    Check(there && there->name == L"As it" && is(*there, 7, 3, false) && is(there->items[0], 7, 3, false), "moved into another folder, a folder has the size from there");
    for (int i = 0; i < 8; ++i) {
        tbf::Filling plain, turning;
        Check(tbf::ReadFill(tbf::kFills[i], plain) && tbf::ReadFill(std::wstring(tbf::kFills[i]) + L"-turning", turning) && plain.chosen &&
                  !plain.turning && turning.turning && plain.columns == (i >= 4) && plain.columns == turning.columns &&
                  plain.leftward == (std::wstring(tbf::kFills[i]).find(L"left") != std::wstring::npos) &&
                  plain.upward == (std::wstring(tbf::kFills[i]).find(L"up") != std::wstring::npos),
              "each order by its name");
    }
}

// Where the panel goes for what the taskbar says of a click.
void Anchors() {
    using tbf::Side;
    const RECT screen = {0, 0, 1920, 1080}, bar = {0, 1032, 1920, 1080}, tucked = {0, 1078, 1920, 1126};
    const auto on = [](POINT at, const RECT& bar_, const RECT& screen_, LONG x, LONG y) {
        const RECT button = tbf::ButtonOn(at, bar_, screen_, tbf::SideOf(bar_, screen_), 44);
        return button.left == x && button.top == y;
    };
    Check(on({800, 1032}, bar, screen, 800, 1032), "a button on the bar is taken as it is");
    Check(on({0, 0}, bar, screen, 0, 1032), "a point off the bar is brought to its top");
    Check(on({-5000, 0}, bar, screen, 938, 1032), "and to its middle if it is not along it either");
    Check(on({800, 1078}, tucked, screen, 800, 1078), "a tucked-away bar's button is taken as it is");
    Check(on({800, 0}, tucked, screen, 800, 1032), "one opened from the keyboard goes where it comes up");
    const RECT second = {1920, 200, 3200, 920}, its = {1920, 872, 3200, 920};
    Check(on({2500, 872}, its, second, 2500, 872), "on a second screen too");

    const RECT left = {0, 0, 48, 1080}, right = {1872, 0, 1920, 1080}, top = {0, 0, 1920, 48};
    Check(tbf::SideOf(bar, screen) == Side::Bottom && tbf::SideOf(tucked, screen) == Side::Bottom && tbf::SideOf(top, screen) == Side::Top &&
              tbf::SideOf(left, screen) == Side::Left && tbf::SideOf(right, screen) == Side::Right,
          "each side of the screen");
    Check(tbf::SideOf({0, -46, 1920, 2}, screen) == Side::Top && tbf::SideOf({-46, 0, 2, 1080}, screen) == Side::Left &&
              tbf::SideOf({1918, 0, 1966, 1080}, screen) == Side::Right,
          "also when it is tucked away");
    Check(on({800, 0}, top, screen, 800, 0) && on({0, 300}, left, screen, 0, 300) && on({1872, 300}, right, screen, 1872, 300),
          "a button on any of them is taken as it is");
    Check(on({0, 9000}, left, screen, 0, 518) && on({5, 300}, right, screen, 1872, 518), "or the bar's middle");
    Check(tbf::ButtonOn({0, 300}, left, screen, Side::Left, 44).right == 48, "as wide as an upright bar");
    Check(tbf::ButtonAlong(false, false, true) == 44 && tbf::ButtonAlong(true, false, false) == 48, "Windows 11's button has one size");
    Check(tbf::ButtonAlong(false, true, false) == 48 && tbf::ButtonAlong(true, true, false) == 46, "Windows 10's");
    Check(tbf::ButtonAlong(false, true, true) == 36 && tbf::ButtonAlong(true, true, true) == 30, "and its small one");
}

// What the Dock of RustyFiles says of itself: its windows' shapes, its settings and its look.
void OnTheDock() {
    using tbf::Side;
    using tbf::dock::IconOn;
    const auto same = [](const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; };
    const RECT island = {466, 1035, 1453, 1079};
    Check(same(IconOn(island, {island}, {600, 1050}, Side::Bottom, 1), {578, 1035, 622, 1079}), "an icon within the glass: a button around the pointer");
    Check(same(IconOn(island, {}, {-900, 9}, Side::Bottom, 1), {444, 1035, 488, 1079}), "a point off the island is brought to it");
    // Icons that grow under the pointer: the one it is on, and its neighbour.
    const RECT grown = {466, 1010, 1453, 1079};
    const std::vector<RECT> parts = {{500, 1016, 550, 1035}, {560, 1010, 630, 1035}, {466, 1035, 1453, 1079}};
    Check(same(IconOn(grown, parts, {612, 1050}, Side::Bottom, 1), {560, 1010, 630, 1079}), "an icon that stands out is taken whole");
    const RECT upright = {1870, 300, 1914, 900};
    Check(same(IconOn(upright, {upright}, {1890, 500}, Side::Right, 1.5f), {1870, 467, 1914, 533}), "on an upright Dock, at another scale");

    // Where a pin stands, worked out as the Dock does it: against windows of the real one, version 1.3.3, on two screens.
    using tbf::dock::PinOn;
    RECT icon = {};
    const RECT window = {-1811, 1460, -750, 1611}, glass = {-1745, 1532, -816, 1596};
    Check(PinOn(window, glass, 15, 1, 1.5f * 0.85f, Side::Bottom, icon) && (icon.left + icon.right) / 2 == -1633, "the second pin, at 150 %");
    Check(PinOn({606, 987, 1314, 1088}, {650, 1035, 1270, 1079}, 10, 0, 0.85f, Side::Bottom, icon) && same(icon, {660, 1035, 697, 1079}), "the first, at 100 %");
    Check(PinOn({1700, 606, 1920, 1314}, {1860, 650, 1910, 1270}, 10, 0, 0.85f, Side::Right, icon) && same(icon, {1860, 660, 1910, 697}), "and on an upright Dock");
    Check(!PinOn(window, glass, 15, 14, 1.5f * 0.85f, Side::Bottom, icon) && !PinOn(window, glass, 15, -1, 1.275f, Side::Bottom, icon), "none past its end, nor before it");
    PinOn(window, glass, 15, 1, 1.275f, Side::Bottom, icon);
    Check(tbf::dock::Near(icon, window, {-1633, 1569}, Side::Bottom) && tbf::dock::Near(icon, window, {-1680, 1500}, Side::Bottom) &&
              !tbf::dock::Near(icon, window, {-1633, 1200}, Side::Bottom) && !tbf::dock::Near(icon, window, {-1500, 1569}, Side::Bottom) &&
              !tbf::dock::Near(icon, window, {-1565, 1569}, Side::Bottom) && tbf::dock::Near(icon, window, {-1565, 1569}, Side::Bottom, false),
          "a click on it is told from one elsewhere");
    int icons = 0, lines = 0;
    Check(tbf::dock::Adds(1270 - 650, 0.85f, icons, lines) && icons == 13 && tbf::dock::Adds(-816 + 1745, 1.275f, icons, lines) && icons == 13, "the length of a row that is whole");
    Check(tbf::dock::Adds(786 - 258, 0.85f, icons, lines) && icons == 11 && lines == 1, "and the lines in it");
    Check(!tbf::dock::Adds(1270 - 650 - 20, 0.85f, icons, lines) && !tbf::dock::Adds(10, 0.85f, icons, lines), "one that has been squeezed is known by it");
    // The middle of an icon at rest is on it at any size; a step aside is not sure, and further on it is the next one.
    using tbf::dock::Surely;
    for (const float peak : {1.0f, 1.25f, 1.55f})
        for (int i = 0; i < 13; ++i) {
            const float middle = 12 + 54.0f * i + 22;
            Check(Surely(i, 13, 0, middle, peak, 40) && !Surely(i, 13, 0, middle + 54, peak, 40) && !Surely(i, 13, 0, middle - 54, peak, 40), "the icon under the pointer");
            Check(!Surely(i, 13, 0, middle + 27, peak, 40) && !Surely(i, 13, 0, middle - 27, peak, 40), "between two icons it is neither");
        }
    Check(!Surely(13, 13, 0, 12 + 54.0f * 13 + 22, 1, 40) && !Surely(-1, 13, 0, 0, 1, 40), "an icon there is not");
    // Without room beside it the row's icons move along as they grow, on the real one by 24 units where the pointer is at 88:
    // the second is from 76 to 145 then, and a third of the way to the third icon's place is still on it.
    Check(Surely(1, 11, 1, 88, 1.55f, 0) && Surely(1, 11, 1, 88, 1.55f, 40) && Surely(2, 11, 1, 124, 1.55f, 40) && !Surely(2, 11, 1, 124, 1.55f, 0), "in a row without room for it");
    // editor\\TaskbarSync.cs has it too, and tests\\editor the same number.
    Check(tbf::NumberOf(L"TaskbarFolders.Folder.6C8FA91b25e5.0a23cf57") == -3597649989441720726, "a folder's number, as the editor has it");
    Check(tbf::NumberOf(L"ab12") == tbf::NumberOf(L"TaskbarFolders.Folder.AB12.0badc0de") && tbf::NumberOf(L"ab12") != tbf::NumberOf(L"ab1") &&
              tbf::NumberOf(L"TaskbarFolders.One") != tbf::NumberOf(L"TaskbarFolders.Two") && tbf::NumberOf(L"") != 0, "a folder's number");
    Check(tbf::dock::PeakOf(L"") == 1.55f && tbf::dock::PeakOf(L"highlight") == 1 && tbf::dock::PeakOf(L"subtle") == 1.25f, "how much they grow");
    POINT at = {};
    Check(tbf::dock::Clicked({{{900, 200}, 400}, {{800, 300}, 380}, {{-1633, 1569}, -40}, {{0, 0}, -900}}, at) && at.x == -1633, "the pointer as it was at the click, not as it is");
    Check(!tbf::dock::Clicked({{{900, 200}, 400}, {{800, 300}, 380}}, at) && at.x == 800, "or as near to it as is known");
    Check(tbf::dock::SizeOf(L"") == 0.85f && tbf::dock::SizeOf(L"small") == 0.85f && tbf::dock::SizeOf(L"xlarge") == 1.4f && tbf::dock::SizeOf(L"1.23") == 1.23f &&
              tbf::dock::SizeOf(L"9") == 1.5f,
          "the Dock's size, by name or number");
    Check(tbf::dock::PlainRow(L"dock_size = 1.2\ndock_ignored_apps = \"\"\n") && !tbf::dock::PlainRow(L"dock_pins_left = true\n") &&
              !tbf::dock::PlainRow(L"dock_ignored_apps = \"a.exe\"\n") && tbf::dock::Setting(L"a = [\n    [\n    1,\n],\n]\ndock_size = 1.2\n", L"dock_size") == L"1.2",
          "a layout that is not known is not guessed at; a list within a list is no table");
    tbf::json::Value list;
    const char* pins = "{\"version\":1,\"seeded\":true,\"pins\":[{\"name\":\"Gone\",\"launch\":{\"kind\":\"link\",\"path\":\"gone\"}},{\"name\":\"\"},"
                       "{\"name\":\"Mail\",\"launch\":{\"kind\":\"packaged\",\"id\":\"x\"}},{\"name\":\"A\",\"aumid\":\"taskbarfolders.folder.ab12\",\"launch\":{\"kind\":\"link\",\"path\":\"a\"}},"
                       "{\"name\":\"B\",\"aumid\":\"taskbarfolders.folder.ab1.77\",\"launch\":{\"kind\":\"link\",\"path\":\"b\"}}]}";
    Check(tbf::json::Parse(pins, std::strlen(pins), list, nullptr), "a list to read");
    const auto there = [](const std::wstring& file) { return file != L"gone"; };
    std::vector<std::wstring> shown;
    Check(tbf::dock::ListedIn(list, there, shown) && shown.size() == 3 && tbf::dock::PlaceIn(shown, L"TaskbarFolders.Folder.ab12.0badc0de") == 1 &&
              tbf::dock::PlaceIn(shown, L"TaskbarFolders.Folder.ab1") == 2 && tbf::dock::PlaceIn(shown, L"TaskbarFolders.Folder.ab") == -1,
          "a folder's place, whatever name and picture it has now, without the pins that are not shown");
    tbf::json::Value mirrored;
    const char* fresh = "{\"version\":1,\"seeded\":false,\"pins\":[]}";
    Check(tbf::json::Parse(fresh, std::strlen(fresh), mirrored, nullptr) && !tbf::dock::ListedIn(mirrored, there, shown),
          "a list not begun is not gone by");

    const std::wstring settings = L"dock_enabled = true\r\ndock_bar_app_theme=true # so\ndock_maximized_backdrop = \"blur\"\n"
                                  L"dock_backdrop_always = true\n[later]\ntheme = \"no\"\n";
    Check(tbf::dock::Setting(settings, L"dock_maximized_backdrop") == L"blur" && tbf::dock::Setting(settings, L"dock_bar_app_theme") == L"true" &&
              tbf::dock::Setting(settings, L"dock_bar").empty() && tbf::dock::Setting(settings, L"theme").empty(),
          "a setting is read by its whole name, and only at the top");
    tbf::json::Value theme;
    const char* look = "{\"version\":1,\"theme\":\"light\",\"accent\":\"#29F7FF\",\"colors\":{\"card\":\"#102030\",\"text\":\"#FFFFFF80\"}}";
    Check(tbf::json::Parse(look, std::strlen(look), theme, nullptr), "a look to read");
    tbf::DockRequest request = {};
    tbf::dock::Dress(request, false, L"", &theme);
    Check(!request.light && request.body == 0x1C1C1E && request.ink == 0xFFFFFF && request.accent == tbf::kNoColour,
          "the Dock goes by Windows, whatever the program's own theme");
    Check(request.cards == 100 && !request.middleCloses, "pictures of windows as the Dock comes");
    tbf::dock::Dress(request, false, L"dock_preview_size = 140\ndock_preview_middle_close = true\n", nullptr);
    Check(request.cards == 140 && request.middleCloses, "and as its user has set them");
    tbf::dock::Dress(request, false, L"dock_hover_previews = false\n", nullptr);
    Check(request.cards == 0, "or none");
    tbf::dock::Dress(request, true, L"", nullptr);
    Check(request.light && request.body == 0xF5F5F7 && request.ink == 0x1A1A1A, "light too");
    tbf::dock::Dress(request, false, settings, &theme);
    Check(request.light && request.body == 0x102030 && request.ink == 0x889098 && request.accent == 0x29F7FF,
          "unless its bar is told to follow that; what lets something through is mixed");
    tbf::dock::Dress(request, false, settings, nullptr);
    Check(!request.light && request.body == 0x1C1C1E, "and there is one");
    Check(tbf::dock::ColourOf(L"#12345", 0, 7) == 7 && tbf::dock::ColourOf(L"#12345G", 0, 7) == 7 && tbf::dock::ColourOf(L"red", 0, 7) == 7,
          "no colour is no colour");

    const tbf::Theme system = tbf::MakeTheme(false, false, nullptr), docked = tbf::DockTheme(system, false, 0x1C1C1E, 0xFFFFFF, tbf::kNoColour);
    Check(docked.body == 0x1C1C1E && docked.accent == system.accent && docked.bar == system.bar && docked.edge != system.edge, "the Dock's shade, Windows' accent");
    const tbf::Theme contrast = tbf::ContrastTheme(0, 0xFFFFFF, 0xFF, 0);
    Check(tbf::DockTheme(contrast, true, 1, 2, 3) == contrast, "a contrast theme is the user's own");
}

// Taskbars as another program has styled them. The numbers are off real ones, read from their elements.
void StyledTaskbars() {
    using namespace tbf;
    const auto plain = [](UINT32 colour) { return Paint{Paint::Plain, colour}; };
    const auto mixed = [](UINT32 colour) { return Paint{Paint::Mixed, colour}; };
    const RECT bar = {0, 1032, 1920, 1080}, clock = {1716, 1037, 1916, 1076}, button = {766, 1036, 806, 1076};
    const auto pin = [&](Paint plate, float corner) {
        Button made;
        made.plate = {plate, {}, corner, button};
        return made;
    };
    const auto running = [&](Paint fill, Paint frame, float wide, float tall, float down) {
        Button made = pin({}, 4);
        made.runs = true;
        made.frame = frame;
        made.mark = {fill.colour, wide, tall, 1.5f, down};
        return made;
    };

    Reading reading;  // the whole bar in one shade, round buttons
    reading.bar = {{plain(0xFF171717), {}, 0, bar}, {}, {}};
    reading.buttons = {pin(plain(0x2E767676), 20), running(mixed(0x88AAAABB), {}, 38, 38, 0)};
    Look look = LookOf(reading);
    Check(look.styled && look.body == 0xFF171717 && IsRectEmpty(&look.bare) && EqualRect(&look.bar, &bar) && look.corner < 0 && look.plate == 20,
          "a bar of one colour is that colour");
    Check(look.mark.colour == 0x88AAAABB && look.mark.tall == 3 && look.mark.down == Mark().down, "a mark behind the icon is not laid over it");
    Check(look.mark.plate == 0x88AAAABB && !look.mark.frame && look.mark.corner == 1.5f && !look.mark.bar, "but is a plate, and there is no bar");
    const Theme dark = MakeTheme(false, false, nullptr);
    Theme themed = StyledTheme(dark, look, 0x171717);
    Check(themed.markPlate != kNoColour && themed.markFrame == kNoColour && !themed.markBar && themed.markCorner == 1.5f, "in the panel too");
    reading.buttons[1].mark.colour = 0x22AAAABB;
    Check(!LookOf(reading).mark.colour && LookOf(reading).mark.plate == 0x22AAAABB, "a tint is a plate still, and nothing for a mark of the usual size");
    reading.buttons[1].mark.colour = 0x10171717;
    themed = StyledTheme(dark, LookOf(reading), 0x171717);
    Check(themed.markPlate == kNoColour && themed.markBar, "one that is not to be seen on the panel is a bar there");
    reading.buttons[1].mark = {0xFFFFFFFF, 12, 4, 2, 16};
    Check(!(LookOf(reading).mark == Mark()) && StyledTheme(MakeTheme(false, false, nullptr), LookOf(reading), 0x202020).mark == 0xFFFFFF, "white is a colour");

    reading = {};  // nothing behind the buttons: each is an island, and so is the clock
    reading.bar = {{}, {}, {}};
    reading.tray = {plain(0xFF302D47), {}, 6, clock};
    reading.buttons = {pin(plain(0xFF302D47), 6), running(plain(0), plain(0xFFEBBCBA), 37, 39, 0)};
    look = LookOf(reading);
    Check(look.body == 0xFF302D47 && look.corner == 6 && IsRectEmpty(&look.bar) && look.mark.colour == 0xFFEBBCBA, "islands, and a frame for a mark");
    Check(!look.mark.plate && look.mark.frame == 0xFFEBBCBA && !look.mark.bar, "a frame it is in the panel as well");
    Reading later = reading;
    later.buttons[1].runs = false;  // it is no longer in front, and only then has it a mark
    Check(LookOf(later).mark == Mark() && LookAfter(look, LookOf(later)).mark == look.mark, "a mark that was seen is kept");
    later.tray.fill = plain(0xFF101010);
    Check(LookAfter(look, LookOf(later)).mark == Mark() && LookAfter(look, Look()).mark == Mark(), "but not into another theme");
    reading.tray = {};
    Check(LookOf(reading).body == 0xFF302D47 && LookOf(reading).corner == 6, "or only the buttons");
    reading.buttons.clear();
    look = LookOf(reading);
    Check(look.styled && !look.body && IsRectEmpty(&look.bare) && look.mark == Mark(), "nothing at all to go by");

    reading = {};  // a blur whose tint nobody can tell, in a round frame around it
    reading.bar = {{}, {mixed(0), plain(0x20FFFFFF), 15, {250, 1027, 1670, 1075}}, {}};
    reading.buttons = {running(plain(0x8BFFFFFF), {}, 16, 3, 16), running(plain(0x8BFFFFFF), {}, 6, 3, 17.5f)};
    look = LookOf(reading);
    Check(!look.body && look.bare.left == 250 && look.bar.top == 1027 && look.corner == 15 && look.line == 0x20FFFFFF, "a blur has to be looked at");
    Check(look.mark.wide == 6 && look.mark.down == 17.5f, "the mark of a program that is not in front");
    {
        // The plate every button has, in another colour while its program runs: with a bar, and told by a button that is not in
        // front, which one of our folders never is.
        Reading plates = reading;
        plates.buttons = {pin(plain(0x10FFFFFF), 6), running(plain(0xFFFFFFFF), {}, 16, 3, 16)};
        plates.buttons[1].plate = {plain(0x60804020), {}, 6, button};
        look = LookOf(plates);
        Check(!look.mark.plate && look.mark.bar && !look.sure, "the only one that runs may be the one in front");
        plates.buttons.push_back(running(plain(0xFFFFFFFF), {}, 6, 3, 16));
        plates.buttons[2].plate = {plain(0x50102030), plain(0xFF00FF00), 7, button};
        plates.buttons[2].folder = true;
        look = LookOf(plates);
        Check(look.sure && look.mark.plate == 0x50102030 && look.mark.frame == 0xFF00FF00 && look.mark.corner == 7 && look.mark.bar && look.mark.wide == 6,
              "a folder's button shows how it is");
        Reading pressed = plates;
        pressed.buttons[2].touched = true;
        pressed.buttons[2].plate.fill = plain(0xC0FFFFFF);
        const Look under = LookOf(pressed);
        Check(!under.mark.plate && !under.sure && LookAfter(look, under).mark.plate == 0x50102030, "not while the pointer is on it: then it is what it was");
        pressed.buttons[1] = pressed.buttons[2];
        pressed.buttons[1].mark.colour = pressed.buttons[2].mark.colour = 0xFF123456;
        Check(LookAfter(look, LookOf(pressed)).mark.plate == 0x50102030, "nor when no other runs");
        Reading bare = plates;  // a theme that hides the marks, and only has the plates
        for (Button& one : bare.buttons) one.mark = {0, 38, 38, 0, 0};
        const Look none = LookOf(bare);
        Check(none.mark.plate == 0x50102030 && !none.mark.bar && !StyledTheme(MakeTheme(false, false, nullptr), none, 0x202020).markBar, "no bar where the theme has none");
        Reading blurs = bare;  // plates that are told apart by how much they are tinted, and by nothing else
        blurs.buttons[0].plate.fill = {Paint::Mixed, 0xDD222222, false, 0x33222222};
        blurs.buttons[2].plate = {{Paint::Mixed, 0xDD222222, false, 0xB3000000}, {}, 5, button};
        const Look tinted = LookOf(blurs);
        Check(tinted.sure && tinted.mark.plate == 0x80000000 && !tinted.mark.bar && tinted.mark.corner == 5, "a stronger tint is a plate as well");
        blurs.buttons[2].plate.fill.tint = 0x33000000;
        Check(!LookOf(blurs).mark.plate && LookOf(blurs).mark.bar, "and one like the others is none");
        bare.buttons.pop_back();  // only the one in front is left
        bare.buttons[1].mark.wide = 16;
        bare.buttons[1].mark.tall = 3;
        const Look less = LookOf(bare);
        Check(!less.sure && less.mark.bar && LookAfter(none, less).mark.plate == 0x50102030 && !LookAfter(none, less).mark.bar, "what was seen for sure stays");
        plates.buttons[2].plate = plates.buttons[0].plate;
        look = LookAfter(look, LookOf(plates));
        Check(look.sure && !look.mark.plate && !look.mark.frame, "and none any more once that is seen");
    }
    {
        Reading dots;  // two variants of a style, one with a dot and one without, and nothing else to tell them apart
        dots.bar = {{plain(0xFF2B2B2E), {}, 0, {0, 1032, 1920, 1080}}};
        dots.buttons = {running(plain(0xFF8F8F8F), {}, 2, 2, 0), running(plain(0xFF8F8F8F), {}, 2, 2, 0)};
        dots.buttons[0].folder = true;
        dots.buttons[1].runs = false;
        const Look dotted = LookOf(dots);
        Check(dotted.mark.wide == 2 && dotted.sure, "a dot over a folder with something open");
        dots.buttons[0].mark = {};  // as one is read whose mark has no size
        Check(LookAfter(dotted, LookOf(dots)).mark == Mark(), "gone in the variant without");
        dots.buttons[0].runs = false;
        Check(LookAfter(dotted, LookOf(dots)).mark == dotted.mark, "but not only because nothing is open");
    }
    {
        Reading nowhere = reading;
        const float none = std::numeric_limits<float>::quiet_NaN();
        nowhere.buttons = {running(plain(0xFF8F8F8F), {}, none, none, none)};
        Check(LookOf(nowhere).mark == Mark(), "a mark whose size is not a number is Windows' own");
    }
    const RECT other = {-2560, 0, 0, 72};
    const Look there = LookOn(LookOf([&] {
                                  Reading same = reading;
                                  same.bar[1].at = {0, 1032, 960, 1080};
                                  return same;
                              }()),
                              other);
    Check(there.bare.left == 0, "without the window it was read from it stays where it is");
    Look placed = there;
    placed.tray = bar;
    placed = LookOn(placed, other);
    Check(placed.bare.left == -2560 && placed.bare.right == -1280 && placed.bare.top == 0 && placed.bare.bottom == 72, "on another screen's taskbar");

    reading = {};  // the bar is as Windows has it, and something else is not
    reading.bar = {{{Paint::Mixed, 0xFF1C1C1C, true}, {}, 0, bar}, {}, {}};
    reading.edge = plain(0x66757575);
    reading.buttons = {pin({}, 4), running(plain(0xFFFF8800), {}, 20, 2, 18)};
    look = LookOf(reading);
    Check(!look.body && IsRectEmpty(&look.bare) && EqualRect(&look.bar, &bar) && look.corner < 0 && look.mark.colour == 0xFFFF8800, "only the marks are styled");
    {
        const Theme plainly = MakeTheme(false, false, nullptr);
        Theme only = StyledTheme(plainly, look, kNoColour);
        Check(only.mark == 0xFF8800 && only.body == plainly.body && only.edge == plainly.edge && only.corner == plainly.corner && only.wash == plainly.wash,
              "then all else of the panel is as ever");
        Check(only.markWide == 20 && only.markTall == 2 && only.markRound == 1 && !only.markAbove, "and the bar has the size it has on the taskbar");
        Look odd = look;
        odd.mark.wide = 300, odd.mark.tall = 11, odd.mark.down = -20;
        only = StyledTheme(plainly, odd, kNoColour);
        Check(only.markWide == 44 && only.markTall == 5 && only.markAbove, "as far as there is room for it, and over the icon if it is there");
        odd.mark.wide = odd.mark.tall = 6, odd.mark.round = 3, odd.mark.down = 20;
        only = StyledTheme(plainly, odd, kNoColour);
        Check(only.markWide == 5 && only.markTall == 5 && only.markRound == 2.5f && !only.markAbove, "a dot stays a dot");
        odd.mark.wide = 6, odd.mark.tall = 3;
        Check(StyledTheme(plainly, odd, kNoColour).markWide == 7, "Windows' own size there is the panel's own here");
        odd.mark.wide = 30, odd.mark.colour = 0x08FFFFFF;
        only = StyledTheme(plainly, odd, kNoColour);
        Check(only.markWide == 7 && only.markTall == 3 && !only.markAbove, "one that is not to be seen has the usual size");
    }
    for (const bool light : {false, true})  // the mod is there, and has changed nothing
        for (const bool accent : {false, true}) {
            BYTE palette[32] = {};
            for (int i = 0; i < 32; ++i) palette[i] = static_cast<BYTE>(i * 7);
            const Theme windows = MakeTheme(light, accent, palette);
            Reading same = reading;
            same.bar[0].fill.colour = light ? 0xFFEEEEEE : 0xFF1C1C1C;
            same.buttons = {pin({}, 4), running(plain(windows.bar), {}, 16, 3, 17.5f), running(plain(windows.bar), {}, 6, 3, 17.5f)};
            const Look untouched = LookOf(same);
            Check(StyledTheme(windows, untouched, Told(untouched, windows)) == windows, "a taskbar as Windows has it, the panel as ever");
        }

    reading = {};  // the line along the edge, as tall as the bar, over what Windows has there
    reading.bar = {{mixed(0xFF265FDA), {}, 0, bar}, {mixed(0xFF1C1C1C), {}, 0, bar}, {}, {}};
    reading.buttons = {pin({}, 0)};
    look = LookOf(reading);
    Check(look.body == 0xFF265FDA && look.corner == 2 && look.plate == 0, "the uppermost is what is seen, and corners are corners");

    reading.edge = plain(0x66757575);
    Check(!LookOf(reading).line, "Windows' own grey line says nothing");
    reading.edge = plain(0xFFFF0080);
    Check(LookOf(reading).line == 0xFFFF0080, "one in a colour does");
    reading.bar[0].line = mixed(0);
    reading.bar[1].line = mixed(0x70404040);
    Check(LookOf(reading).line == 0x70404040, "a frame of glass, and the one below it whose colour is known");

    const Theme system = MakeTheme(false, false, nullptr);
    Check(StyledTheme(system, Look(), 0x123456) == system, "Windows' own taskbar, Windows' own look");
    const Theme contrast = ContrastTheme(0, 0xFFFFFF, 0xFF, 0);
    Check(StyledTheme(contrast, look, 0x265FDA) == contrast, "a contrast theme is the user's own");
    Theme styled = StyledTheme(system, look, 0x265FDA);
    Check(styled.body == 0x265FDA && styled.ink == 0xFFFFFF && styled.corner == 2 && styled.wash == 0, "white on a strong blue");
    Check(StyledTheme(system, look, 0xF3F3F3).light && StyledTheme(system, look, 0xF3F3F3).ink < 0x202020, "dark ink on a light bar");
    Check(StyledTheme(system, look, 0xE8C060).ink < 0x202020 && StyledTheme(system, look, 0x800020).ink == 0xFFFFFF, "by how bright a shade is to the eye");
    look.body = 0x33FFFFFF;
    Check((Told(look, system) & 0xFF) > (system.body & 0xFF) && (Told(look, system) & 0xFF) < 0x70, "a little white over it is not white");
    look.body = 0xFF123456;
    Check(Told(look, system) == 0x123456, "all there is of a colour is that colour");
    look.body = 0;
    Check(Told(look, system) == kNoColour, "and no colour is none");
    look.line = 0x66FF0000;
    styled = StyledTheme(system, look, 0x000000);
    Check(styled.lined == 0xFF0000 && styled.edge == 0x660000, "the line around it, and what that comes to");
    look.corner = 60;
    look.plate = 60;
    Check(StyledTheme(system, look, 0).corner == 20 && StyledTheme(system, look, 0).wash == 20, "no rounder than the panel can be");
    look.corner = look.plate = -1;
    Check(StyledTheme(system, look, kNoColour).body == system.body && StyledTheme(system, look, kNoColour).corner == system.corner, "what is not known stays");

    Route route;
    const std::string good = Format(BuiltInRoute());
    Check(Parse(good.c_str(), route) && Format(route) == good, "look.txt reads back as written");
    for (const char* bad : {"", "TBFL2", "TBF1 1 2 3 4 5 6 7 8 9\r\n", "TBFL1 CB8CDBEF 3B5000 235280 1D 12AC50 40\r\n",
                            "TBFL2 CB8CDBEF 3B5000 235280 1D 12AC50 26FC40 1D 1DE3B0\r\n", "TBFL2 CB8CDBEF 3B5000 235280 1D 12AC50 26FC40 1D 1DE3B0 40",
                            "TBFL2 CB8CDBEF 3B5000 3B4FF0 1D 12AC50 26FC40 1D 1DE3B0 40\r\n", "TBFL2 CB8CDBEF 3B5000 235280 1D 12AC50 3B4FF0 1D 1DE3B0 40\r\n",
                            "TBFL2 CB8CDBEF 3B5000 235280 1D 12AC50 26FC40 1D 1DE3B0 41\r\n", "TBFL2 CB8CDBEF 3B5000 235280 1D 12AC50 26FC40 1D 1DE3B0 4000\r\n",
                            "TBFL2 CB8CDBEF 3B5000 235280 1D 3B5000 26FC40 1D 1DE3B0 40\r\n", "TBFL2 CB8CDBEF 3B5000 235280 1D 12AC50 26FC40 1D 0 40\r\n"})
        Check(!Parse(bad, route), "a damaged look.txt is refused");
}

// The Dock's own numbers (rf-win/src/dock/preview.rs in RustyFiles), and what its arithmetic makes of them.
void MenuRows() {
    using namespace tbf::rows;
    using Kind = Row::Kind;
    const std::vector<Row> always = {{Kind::Entry, 1, L"Notepad"}, {Kind::Entry, 2, L"Run"}, {Kind::Line}, {Kind::Entry, 3, L"End"}};
    Check(Height(always, kDocks) == 12 + 3 * 32 + 9 && Height(always, kPanels) == 10 + 3 * 30 + 9, "how tall a menu is");
    Section tasks = {L"Tasks", {{Kind::Entry, 100, L"New window"}, {Kind::Entry, 101, L"New tab"}}}, recent = {L"Recent", {{Kind::Entry, 102, L"a.txt"}}};
    const std::vector<Row> all = Compose({tasks, {L"Empty", {}}, recent}, always, kDocks, 5000);
    Check(all.size() == 3 + 1 + 2 + 1 + 4 && all[0].kind == Kind::Title && all[3].kind == Kind::Line && all[6].kind == Kind::Line && all[7].command == 1,
          "a program's list above what is always there");
    const std::vector<Row> less = Compose({tasks, recent}, always, kDocks, Height(all, kDocks) - 1);
    Check(less.size() == 3 + 1 + 4 && less[2].command == 101, "without room, its end goes first");
    const std::vector<Row> none = Compose({tasks, recent}, always, kDocks, 0);
    Check(none.size() == always.size(), "and what is always there stays");
    Check(At(all, kDocks, 5) == -1 && At(all, kDocks, 7) == -1 && At(all, kDocks, 6 + 26) == 1 && At(all, kDocks, 6 + 26 + 64) == -1 &&
              At(all, kDocks, Height(all, kDocks) - 7) == 10 && At(all, kDocks, 9000) == -1,
          "the entry under the pointer");
    Check(TopOf(all, kDocks, 1) == 32 && TopOf(all, kDocks, 0) == 6, "where a row begins");
    Check(Next(always, -1, true) == 0 && Next(always, -1, false) == 3 && Next(always, 1, true) == 3 && Next(always, 3, true) == 0 &&
              Next(always, 0, false) == 3 && Next({{Kind::Line}}, -1, true) == -1 && Next({}, -1, true) == -1,
          "the arrows step over lines, and round");
    const auto only = Beginning(all, -1, L'e'), two = Beginning(all, 1, L'n');
    Check(only.first == 10 && only.second && two.first == 2 && !two.second && Beginning(all, -1, L'z').first == -1, "a letter finds its entry");
}

// The files in which Windows keeps what a program's list has. These are made here, by the same layout.
void ProgramLists() {
    using namespace tbf::destinations;
    Check(FileName(L"{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\\notepad.exe") == L"9b9cdc69c1c24e2b" &&
              FileName(L"Microsoft.Windows.Explorer") == L"f01b4d95cf55d32a" && FileName(L"microsoft.windows.EXPLORER") == L"f01b4d95cf55d32a",
          "the name of a program's files");
    const auto put = [](Bytes& bytes, const void* what, size_t size) {
        bytes.insert(bytes.end(), static_cast<const unsigned char*>(what), static_cast<const unsigned char*>(what) + size);
    };
    const auto number = [&put](Bytes& bytes, uint32_t value) { put(bytes, &value, 4); };
    Bytes list(32);
    list[0] = 6;
    list[4] = 3;
    const auto noted = [&](int32_t pin, const std::wstring& path, uint32_t extra) {
        const size_t at = list.size();
        list.resize(at + 130, 7);
        const uint16_t letters = static_cast<uint16_t>(path.size());
        std::memcpy(&list[at + 108], &pin, 4);
        std::memcpy(&list[at + 128], &letters, 2);
        put(list, path.data(), path.size() * 2);
        number(list, extra);
        list.resize(list.size() + extra, 9);
    };
    noted(1, L"C:\\second.txt", 0);
    noted(-1, L"C:\\not pinned.txt", 40);
    noted(0, L"C:\\first.txt", 0);
    const std::vector<std::wstring> pins = Pinned(list);
    Check(pins.size() == 2 && pins[0] == L"C:\\first.txt" && pins[1] == L"C:\\second.txt", "pinned files, in their order");
    for (size_t size = 0; size < list.size(); ++size) Pinned(Bytes(list.begin(), list.begin() + size));  // cut short anywhere

    static constexpr unsigned char kLink[] = {1, 0x14, 2, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
    Bytes file;
    const auto link = [&](unsigned char filler, size_t size) {
        put(file, kLink, 16);
        number(file, 0x4C);
        put(file, kLink, 16);
        file.resize(file.size() + size, filler);
    };
    number(file, 2);
    number(file, 3);
    number(file, 0);
    number(file, 0);  // a part of its own
    const uint16_t letters = 4;
    put(file, &letters, 2);
    put(file, L"Mine", 8);
    number(file, 2);
    link(0x11, 60);
    link(0x22, 50);
    number(file, 0xBABFFBAB);  // the same four bytes inside a link end nothing
    file.resize(file.size() + 21, 0x22);
    number(file, 0xBABFFBAB);
    number(file, 1);  // Windows' own "recent"
    number(file, 2);
    number(file, 0xBABFFBAB);
    number(file, 2);  // what it can do
    number(file, 1);
    link(0x33, 70);
    number(file, 0xBABFFBAB);
    const std::vector<Part> parts = Parts(file);
    Check(parts.size() == 3 && parts[0].kind == Part::Kind::Own && parts[0].name == L"Mine" && parts[0].links.size() == 2 &&
              parts[0].links[0].second - parts[0].links[0].first == 96 && parts[0].links[1].second - parts[0].links[1].first == 36 + 50 + 4 + 21,
          "a program's own part, and where each of its links ends");
    Check(parts.size() == 3 && parts[1].kind == Part::Kind::Recent && parts[2].kind == Part::Kind::Tasks && parts[2].links.size() == 1,
          "the parts after it");
    bool within = true;
    const auto check = [&within](const Bytes& bytes) {
        for (const Part& part : Parts(bytes))
            for (const auto& [from, to] : part.links) within = within && from < to && to <= bytes.size();
    };
    for (size_t size = 0; size < file.size(); ++size) check(Bytes(file.begin(), file.begin() + size));
    unsigned seed = 7;
    for (int i = 0; i < 20000; ++i) {
        Bytes wrong = i & 1 ? file : list;
        for (int k = 0; k < 3; ++k) {
            seed = seed * 1103515245 + 12345;
            wrong[(seed >> 8) % wrong.size()] = static_cast<unsigned char>(seed >> 24);
        }
        check(wrong);
        Pinned(wrong);
    }
    Check(within, "damaged files are read no further than they go");
}

void Cards() {
    using tbf::cards::Shape;
    const Shape wide = {1920, 1080}, tall = {500, 2000};
    const auto one = tbf::cards::AsOnTheDock({wide}, 1000, 900, 1);
    Check(one.cards.size() == 1 && one.width == 204 && one.height == 2 * 4 + 3 + 28 + 107 + 3, "one window's card on the Dock");
    Check(one.cards[0].picture.left == 7 && one.cards[0].picture.top == 35 && one.cards[0].picture.right == 197, "its picture under its title");
    const auto seven = tbf::cards::AsOnTheDock(std::vector<Shape>(7, wide), 5000, 5000, 1);
    Check(seven.cards.size() == 7 && seven.width == 8 + 4 * 196 + 3 * 4 && seven.cards[4].all.left == 4 + 100 && seven.cards[4].all.top == 4 + 141 + 4,
          "seven are four and three, the three in the middle");
    Check(tbf::cards::AsOnTheDock(std::vector<Shape>(40, wide), 5000, 5000, 1).cards.size() == 18, "eighteen at most");
    Check(tbf::cards::AsOnTheDock({wide, tall}, 5000, 5000, 1).height == 8 + 34 + 209, "a row is as tall as its tallest picture");
    const auto low = tbf::cards::AsOnTheDock({tall}, 5000, 180, 1);
    Check(low.height == 180 && tbf::cards::AsOnTheDock({tall}, 5000, 20, 1).height == 8 + 34 + 63, "less so where there is less room, down to a third");
    Check(tbf::cards::AsOnTheDock({wide}, 5000, 5000, 1.5f).cards[0].all.right == 4 + 294, "larger if its user likes");
    Check(tbf::cards::AsOnTheDock({}, 500, 500, 1).cards.empty() && tbf::cards::InARow(0, 500).cards.empty(), "none for none");
    const auto ours = tbf::cards::InARow(2, 1900);
    Check(ours.width == 420 && ours.height == 166 && ours.cards[1].all.left == 212, "ours in a row, as the taskbar's");
    Check(tbf::cards::InARow(50, 1900).cards.size() == 16, "narrower, and no more than fit");
}

float Tall(const tbf::Layout& layout) {  // with the callout under it
    return layout.bodyHeight + tbf::metrics::kCalloutHeight;
}

void Layouts() {
    using namespace tbf::metrics;
    const tbf::Limits hd = {1920, 1080, 1000, 0.40f, 0.50f};
    const tbf::Limits portrait = {1080, 1920, 1850, 0.40f, 0.50f};
    for (const tbf::Limits& limits : {hd, portrait}) {
        for (int items : {0, 1, 2, 4, 5, 9, 16, 30, 100, 1000}) {
            const tbf::Layout layout = tbf::LayoutFor(items, 0, limits);
            Check(layout.width <= tbf::WidthLimit(limits), "no wider than the limit");
            Check(Tall(layout) <= tbf::HeightLimit(limits, kCellHeight), "no taller than the limit");
            Check(layout.columns * layout.visibleRows >= items || layout.Scrolls(), "everything shown or scrollable");
            if (items) {
                const float last = layout.MaxScroll();
                const tbf::Box cell = layout.Cell(items - 1, layout.Reveal(items - 1, 0));
                Check(cell.bottom <= layout.gridTop + layout.GridHeight() + 0.01f, "the last item can be revealed");
                Check(layout.Reveal(items - 1, 0) <= last + 0.01f, "without scrolling past the end");
                const tbf::Box first = layout.Cell(0, 0);
                Check(layout.ItemAt(first.left + 1, first.top + 1, 0) == 0, "the first cell is item 0");
                Check(layout.ItemAt(first.left - 1, first.top + 1, 0) == -1, "beside the grid is nothing");
            }
        }
    }
    // Taller cells, for names on two lines and for files.
    for (const bool files : {false, true})
        for (const int lines : {1, 2, 3}) {
            const tbf::Cells cells = tbf::CellsFor(files, lines);
            const tbf::Layout tall = tbf::LayoutFor(200, 0, hd, cells);
            Check(cells.height <= tbf::kTallestCell && Tall(tall) <= tbf::HeightLimit(hd, cells.height) && tall.cellHeight == cells.height,
                  "taller cells, within the same limit");
            Check(tall.LabelTop() + kLabelHeight + (lines - 1) * kSecondLine <= cells.height, "with room for every line");
            const tbf::Box cell = tall.Cell(tall.columns, 0);
            Check(tall.ItemAt(cell.left + 1, cell.top + 1, 0) == tall.columns, "and found where they are");
        }
    // Beside an upright taskbar the callout takes no height, and the width ends at the screen.
    tbf::Limits beside = hd;
    beside.side = tbf::Side::Left;
    beside.roomTall = 1064;
    beside.roomWide = 500;
    beside.widthShare = 0.9f;
    Check(tbf::LayoutFor(200, 0, beside).width <= 500 && tbf::LayoutFor(200, 0, beside).bodyHeight <= tbf::HeightLimit(beside, kCellHeight),
          "beside an upright taskbar");
    Check(tbf::LayoutFor(7, 3, hd).columns == 3, "a folder's own column count");
    Check(tbf::LayoutFor(2, 3, hd).columns == 2, "but no empty columns");
    {
        tbf::Limits large = hd;
        large.leastWide = tbf::LayoutFor(12, 0, hd).width;
        large.leastTall = tbf::LayoutFor(12, 0, hd).bodyHeight;
        const tbf::Layout one = tbf::LayoutFor(1, 0, large), many = tbf::LayoutFor(200, 0, large);
        Check(one.width == large.leastWide && one.bodyHeight == large.leastTall && one.rows == 1 && !one.Scrolls(), "a panel kept as large as it was");
        Check(one.Cell(0, 0).left + one.Cell(0, 0).right == one.width && one.ItemAt(one.width / 2, one.gridTop + 1, 0) == 0 &&
                  one.ItemAt(one.width / 2, one.bodyHeight - 1, 0) == -1, "with its item in the middle and nothing below it");
        Check(many.width == tbf::LayoutFor(200, 0, hd).width && many.bodyHeight == tbf::LayoutFor(200, 0, hd).bodyHeight, "and no smaller for it");
    }
    Check(tbf::LayoutFor(8, 0, hd).columns == 4 && tbf::LayoutFor(8, 0, hd).rows == 2, "eight items are 4 x 2");

    // A folder limited to so many columns and rows.
    tbf::Limits capped = hd;
    capped.maxColumns = 3;
    capped.maxRows = 2;
    tbf::Layout layout = tbf::LayoutFor(30, 0, capped);
    Check(layout.columns == 3 && layout.visibleRows == 2 && layout.Scrolls(), "at most 3 x 2, then it scrolls");
    Check(tbf::LayoutFor(2, 0, capped).columns == 2 && tbf::LayoutFor(2, 0, capped).visibleRows == 1,
          "and no larger than what it holds");
    capped.maxColumns = capped.maxRows = 1;
    layout = tbf::LayoutFor(30, 0, capped);
    Check(layout.columns == 1 && layout.visibleRows == 1 && layout.width == kMinWidth, "as small as one by one");
    capped.maxColumns = capped.maxRows = 1000;
    layout = tbf::LayoutFor(10000, 0, capped);
    Check(layout.width <= 1920 - 2 * kScreenMargin && Tall(layout) <= capped.roomTall,
          "limits beyond the screen stop at the screen");

    // The same, cut into pages.
    capped.maxColumns = 4;
    capped.maxRows = 2;
    capped.paged = true;
    layout = tbf::LayoutFor(30, 0, capped);
    Check(layout.pages == 4 && layout.PerPage() == 8 && !layout.Scrolls(), "30 items are four pages of 8");
    Check(Tall(layout) <= tbf::HeightLimit(capped, kCellHeight), "with room for the dots");
    Check(layout.MaxScroll() == 3 * layout.width, "a page is as wide as the panel");
    const tbf::Box ninth = layout.Cell(8, layout.ScrollOf(1));
    Check(ninth.left == layout.gridLeft && ninth.top == layout.gridTop, "the ninth item starts the second page");
    Check(layout.ItemAt(ninth.left + 1, ninth.top + 1, layout.ScrollOf(1)) == 8, "and is found there");
    Check(layout.ItemAt(ninth.left + 1, ninth.top + 1, 0) == 0, "where the first item is on the first");
    Check(layout.ItemAt(layout.gridLeft + 40, layout.gridTop + 1, -30) == 0 &&
              layout.ItemAt(layout.gridLeft + 1, layout.gridTop + 1, -30) == -1,
          "a page dragged past its end: the items are where they are drawn");
    Check(layout.Reveal(29, 0) == layout.MaxScroll(), "the last item is on the last page");
    Check(layout.PageAt(layout.width * 0.6f) == 1 && layout.PageAt(-50) == 0 && layout.PageAt(1e6f) == 3,
          "the page most in view");
    int first = 0, last = 0;
    layout.InView(layout.ScrollOf(3), first, last);
    Check(first == 24 && last == 30, "what is drawn on the last page");
    for (int page = 0; page < layout.pages; ++page)
        Check(layout.DotAt(layout.DotX(page), layout.DotY()) == page, "each dot can be pressed");
    Check(layout.DotAt(layout.width / 2, layout.gridTop) == -1, "the grid is no dot");
    Check(tbf::LayoutFor(8, 0, capped).pages == 1 && tbf::LayoutFor(8, 0, capped).DotAt(0, 0) == -1,
          "one page has no dots");
    // Pages with no limit of their own: as large as the screen's share, the rest on further pages.
    tbf::Limits shared = hd;
    shared.paged = true;
    layout = tbf::LayoutFor(200, 0, shared);
    Check(layout.pages > 1 && layout.width <= tbf::WidthLimit(shared) && Tall(layout) <= tbf::HeightLimit(shared, kCellHeight),
          "pages within the screen's share");
    Check(layout.PerPage() == layout.columns * layout.visibleRows && layout.pages * layout.PerPage() >= 200,
          "holding everything");
    // A folder asking for more columns than its root allows.
    tbf::Limits narrow = hd;
    narrow.maxColumns = 3;
    Check(tbf::LayoutFor(30, 9, narrow).columns == 3, "the limit wins over the folder's own column count");

    layout = tbf::LayoutFor(2000, 0, capped);
    Check(layout.DotX(0) >= 0 && layout.DotX(layout.pages - 1) <= layout.width, "many dots stay on the panel");
}

// The order in which places are filled. What is checked is what one sees: where the first item is, and which way the others go.
void Fills() {
    using namespace tbf::metrics;
    const tbf::Limits hd = {1920, 1080, 1000, 0.40f, 0.50f};
    struct Middle {
        float x, y;
    };
    const auto middle = [](const tbf::Box& box) { return Middle{(box.left + box.right) / 2, (box.top + box.bottom) / 2}; };
    int bad = 0;
    for (int order = 0; order < 16; ++order)
        for (const bool paged : {false, true})
            for (const bool exact : {false, true})
                for (const int columns : {1, 3, 4})
                    for (const int rows : {1, 2, 3})
                        for (int items = 0; items <= 40; ++items) {
                            tbf::Limits limits = hd;
                            limits.maxColumns = columns;
                            limits.maxRows = rows;
                            limits.exact = exact;
                            limits.paged = paged;
                            tbf::ReadFill(std::wstring(tbf::kFills[order % 8]) + (order >= 8 ? L"-turning" : L""), limits.fill);
                            const tbf::Filling& fill = limits.fill;
                            const tbf::Layout layout = tbf::LayoutFor(items, 0, limits);
                            const auto good = [&](bool holds, const char* what) {
                                if (!holds && ++bad <= 10)
                                    std::printf("  order %d, %s%s %dx%d of %d: ", order, exact ? "exact " : "", paged ? "pages" : "scrolling", columns, rows, items);
                                if (!holds) Check(false, what);
                            };
                            if (exact) good(layout.columns == columns && layout.visibleRows == rows, "an exact page has as many places as asked for");
                            else good(layout.columns <= columns && layout.visibleRows <= rows, "another no more than that");
                            good(layout.Scrolls() || layout.Pages() ? items > columns * rows : items <= columns * rows, "and goes on only if there is more than fits");
                            std::vector<char> taken(static_cast<size_t>(layout.columns) * (paged ? layout.pages * layout.visibleRows : layout.rows));
                            std::vector<char> usedColumn(layout.columns);
                            for (int i = 0; i < items; ++i) {
                                const float scroll = layout.Reveal(i, 0);
                                const tbf::Box cell = layout.Cell(i, scroll);
                                const auto at = middle(cell);
                                good(scroll >= 0 && scroll <= layout.MaxScroll() + 0.01f, "any item can be brought into view");
                                good(cell.left >= layout.gridLeft - 0.01f && cell.right <= layout.gridLeft + layout.columns * kCellWidth + 0.01f &&
                                         cell.top >= layout.gridTop - 0.01f && cell.bottom <= layout.gridTop + layout.GridHeight() + 0.01f, "and is wholly in the grid then");
                                good(layout.ItemAt(at.x, at.y, scroll) == i, "it is found where it is drawn");
                                const tbf::Layout::Spot spot = layout.SpotOf(i);
                                const size_t place = static_cast<size_t>((spot.page * layout.visibleRows + spot.row) * layout.columns + spot.column);
                                good(place < taken.size() && !taken[place], "no two are in one place");
                                if (place < taken.size()) taken[place] = 1;
                                usedColumn[spot.column] = 1;
                                int first = 0, last = 0;
                                layout.InView(scroll, first, last);
                                good(first <= i && i < last, "and it is drawn");
                                if (i < layout.PerPage()) good(layout.Reveal(i, 0) == 0, "the first ones are in view at the start");
                                // The next one: beside it the way the line goes, or in the next line.
                                if (i + 1 == items || (i + 1) % layout.PerPage() == 0) continue;
                                const tbf::Box next = layout.Cell(i + 1, scroll);
                                const float x = (next.left - cell.left) / kCellWidth, y = (next.top - cell.top) / layout.cellHeight;
                                const float along = fill.columns ? y : x, across = fill.columns ? x : y;
                                const bool back = fill.columns ? fill.upward : fill.leftward, other = fill.columns ? fill.leftward : fill.upward;
                                if ((i + 1) % layout.PerLine()) good(across == 0 && (fill.turning ? std::fabs(along) == 1 : along == (back ? -1 : 1)), "the next is beside it");
                                else good(across == (other ? -1 : 1) && (!fill.turning || along == 0), "or begins the next line");
                                const tbf::Layout::Way on = layout.Onward(i);
                                if ((i + 1) % layout.PerLine()) good(on.x == x && on.y == y, "which is the way it goes on");
                                good(layout.Toward(i, on) == i + 1 && layout.Toward(i + 1, {-layout.Onward(i + 1).x, -layout.Onward(i + 1).y}) == i, "the arrows go there and back");
                                // Across the lines an arrow goes to the one it points to.
                                for (const int by : {-1, 1}) {
                                    const tbf::Layout::Way way = fill.columns ? tbf::Layout::Way{by, 0} : tbf::Layout::Way{0, by};
                                    const int to = layout.Toward(i, way);
                                    if (to < 0 || to >= items || to / layout.PerPage() != i / layout.PerPage()) continue;
                                    const tbf::Box beside = layout.Cell(to, scroll);
                                    good(beside.left == cell.left + way.x * kCellWidth && beside.top == cell.top + way.y * layout.cellHeight, "the arrows go where they point");
                                }
                            }
                            if (items) {
                                const tbf::Layout::Spot first = layout.SpotOf(0);
                                good(first.page == 0 && first.column == (fill.leftward ? layout.columns - 1 : 0) &&
                                         first.row == (fill.upward ? (paged ? layout.visibleRows : layout.rows) - 1 : 0), "the first is in its corner");
                                if (!exact && !layout.Scrolls() && !layout.Pages())
                                    good(std::find(usedColumn.begin(), usedColumn.end(), 0) == usedColumn.end(), "no column is empty unless asked for");
                            }
                            // The empty places: nothing is there, and something dropped on one goes to the end.
                            const float end = layout.MaxScroll();
                            for (int row = 0; row < layout.visibleRows; ++row)
                                for (int column = 0; column < layout.columns; ++column) {
                                    const float x = layout.gridLeft + (column + 0.5f) * kCellWidth, y = layout.gridTop + (row + 0.5f) * layout.cellHeight;
                                    if (layout.ItemAt(x, y, end) >= 0) continue;
                                    const tbf::Landing landing = tbf::LandingAt(layout, x, y, end, -1, [](int) { return true; });
                                    good(landing.into < 0 && landing.before == (items ? items : -1), "an empty place is the end");
                                }
                        }
    Check(bad == 0, "every order fills every page as it should");

    // Between two: on the side one comes from, or the other. In the middle, a folder takes it in.
    for (int order = 0; order < 16; ++order) {
        tbf::Limits limits = hd;
        limits.maxColumns = limits.maxRows = 3;
        tbf::ReadFill(std::wstring(tbf::kFills[order % 8]) + (order >= 8 ? L"-turning" : L""), limits.fill);
        const tbf::Layout layout = tbf::LayoutFor(9, 0, limits);
        const auto none = [](int) { return false; };
        for (int i = 0; i < 9; ++i) {
            const auto at = middle(layout.Cell(i, 0));
            const tbf::Layout::Way on = layout.Onward(i);
            const float x = on.x * kCellWidth * 0.4f, y = on.y * layout.cellHeight * 0.4f;
            Check(tbf::LandingAt(layout, at.x - x, at.y - y, 0, -1, none).before == i && tbf::LandingAt(layout, at.x + x, at.y + y, 0, -1, none).before == i + 1,
                  "in front of an item, or after it");
            Check(tbf::LandingAt(layout, at.x, at.y, 0, -1, [](int) { return true; }).into == i, "or into it");
            const tbf::Box bar = layout.Bar(i, 0);
            const auto shown = middle(bar);
            Check(std::fabs(shown.x - (at.x - on.x * kCellWidth / 2)) < 2 && std::fabs(shown.y - (at.y - on.y * layout.cellHeight / 2)) < 2 &&
                      (bar.right - bar.left < bar.bottom - bar.top) == (on.x != 0),
                  "with a bar there");
        }
        const auto last = middle(layout.Cell(8, 0)), bar = middle(layout.Bar(9, 0));
        Check((bar.x - last.x) * layout.Onward(8).x + (bar.y - last.y) * layout.Onward(8).y > 20, "and one after the last");
    }

    // From the lowest row up: it opens at the bottom, and what comes later is above.
    tbf::Limits rising = hd;
    rising.maxColumns = 4;
    rising.maxRows = 2;
    tbf::ReadFill(L"right-up", rising.fill);
    const tbf::Layout tall = tbf::LayoutFor(30, 0, rising);
    Check(tall.Scrolls() && tall.ThumbTop(0) + tall.ThumbHeight() == tall.gridTop + tall.GridHeight() && tall.ThumbTop(tall.MaxScroll()) == tall.gridTop,
          "the scrollbar begins at the bottom");
    Check(tall.Cell(0, 0).bottom == tall.gridTop + tall.GridHeight() && tall.Cell(4, 0).top == tall.gridTop && tall.Cell(8, tall.cellHeight).top == tall.gridTop,
          "the second row is above the first");
    // As one reads: turned round only if it was said which side is meant.
    tbf::Filling own, reading;
    tbf::ReadFill(L"right-down", own);
    Check(!own.Within(false).leftward && own.Within(true).leftward && !reading.Within(true).leftward, "left is the screen's left, in any language");

    // Exactly so many, however few there are; and as many as the screen has room for.
    tbf::Limits whole = hd;
    whole.maxColumns = 6;
    whole.maxRows = 4;
    whole.exact = true;
    const tbf::Layout none = tbf::LayoutFor(0, 0, whole), one = tbf::LayoutFor(1, 0, whole);
    Check(one.columns == 6 && one.visibleRows == 4 && !one.Scrolls() && one.width == 6 * kCellWidth + 2 * kPadding && none.width == one.width && none.bodyHeight == one.bodyHeight,
          "empty or with one item, it is as large as asked for");
    Check(tbf::LayoutFor(24, 0, whole).bodyHeight == one.bodyHeight && tbf::LayoutFor(25, 0, whole).bodyHeight == one.bodyHeight && tbf::LayoutFor(25, 0, whole).Scrolls(), "and stays so");
    whole.maxColumns = whole.maxRows = 100;
    const tbf::Layout most = tbf::LayoutFor(3, 0, whole);
    Check(most.width <= 1920 - 2 * kScreenMargin && Tall(most) <= whole.roomTall, "but not beyond the screen");
    whole.maxColumns = whole.maxRows = 0;
    Check(tbf::LayoutFor(3, 0, whole).columns == 3, "the screen's share is never exact");
}

// The panel hands what was chosen to TbfOpen.exe on its command line.
void CommandLines() {
    const wchar_t* const values[] = {L"", L"plain", L"two words", L"C:\\folder with space\\", L"a \"quoted\" word",
                                     L"ends in slash\\", L"\\\\server\\share\\", L"slash then quote\\\"x",
                                     L"\"", L"\\", L"tab\tand\nline", L"--switch=\"a b\" -x"};
    for (const wchar_t* value : values) {
        const std::wstring line = tbf::run::CommandLine(L"C:\\a b\\TbfOpen.exe", tbf::run::kOpen, value, value, L"");
        int count = 0;
        wchar_t** arguments = CommandLineToArgvW(line.c_str(), &count);
        Check(arguments && count == 6 && wcscmp(arguments[0], L"C:\\a b\\TbfOpen.exe") == 0 &&
                  wcscmp(arguments[1], L"--run") == 0 && wcscmp(arguments[2], L"open") == 0 &&
                  wcscmp(arguments[3], value) == 0 && wcscmp(arguments[4], value) == 0 && arguments[5][0] == L'\0',
              "a command line comes back as it was given");
        LocalFree(arguments);
    }
}

// What a file manager is started with. `reads`: its first argument, as most programs take the line apart.
void FileManagers() {
    const auto reads = [](const std::wstring& line) {
        int count = 0;
        wchar_t** arguments = CommandLineToArgvW((L"x.exe " + line).c_str(), &count);
        const std::wstring first = count == 2 ? arguments[1] : L"(" + std::to_wstring(count - 1) + L" arguments)";
        LocalFree(arguments);
        return first;
    };
    using tbf::manager::Arguments;
    for (const wchar_t* path : {L"C:\\", L"D:\\two words\\100% %1", L"\\\\server\\share", L"C:\\\x0645\x062C\x0644\x062F \xD83D\xDCC1"}) {
        Check(reads(Arguments(L"\"%1\"", path)) == path && reads(Arguments(L"", path)) == path, "a path comes as it is");
        Check(reads(Arguments(L"\"/select,%1\"", path)) == std::wstring(L"/select,") + path, "also after a switch in the same quotes");
        Check(reads(Arguments(L"/L=\"%1\"", path)) == std::wstring(L"/L=") + path, "or before them");
    }
    Check(Arguments(L"-n", L"C:\\a b") == L"-n \"C:\\a b\"", "a pattern without a place for the path gets it at the end");
    Check(Arguments(L"%2 100% %1", L"C:\\a") == L"%2 100% C:\\a", "and nothing else in it stands for something");
    const wchar_t* const json = L"\"{\\\"path\\\":\\\"%j\\\",\\\"n\\\":1}\"";
    Check(reads(Arguments(json, L"C:\\a b\\c.txt")) == L"{\"path\":\"C:\\\\a b\\\\c.txt\",\"n\":1}", "a path within JSON");
    Check(reads(Arguments(json, L"C:\\")) == L"{\"path\":\"C:\\\\\",\"n\":1}", "a drive's root there, too");
}

// Which windows are an item's: the panel's bar, its pictures and the right-click list's count.
void Matching() {
    namespace apps = tbf::apps;
    const auto window = [](int number, const wchar_t* exe, const wchar_t* appId) {
        return apps::Window{reinterpret_cast<HWND>(static_cast<INT_PTR>(number)), exe, appId};
    };
    const std::vector<apps::Window> open = {window(1, L"C:\\b\\browser.exe", L"Browser"),
                                            window(2, L"C:\\b\\browser.exe", L"Browser._crx_mail"),
                                            window(3, L"C:\\t\\tool.exe", L"{6D809377}\\t\\tool.exe"),
                                            window(4, L"C:\\o\\old.exe", L"")};
    const auto of = [&](const wchar_t* exe, const wchar_t* appId) {
        std::wstring numbers;
        for (const HWND found : apps::WindowsOf({exe, appId}, open))
            numbers += std::to_wstring(reinterpret_cast<INT_PTR>(found));
        return numbers;
    };
    Check(of(L"C:\\b\\browser.exe", L"browser") == L"1", "by identity, in any case, and only those");
    Check(of(L"", L"Claude_x!App").empty(), "an installed app that is not open has no windows");
    Check(of(L"C:\\B\\BROWSER.EXE", L"") == L"12", "known only by its program: every window of it");
    Check(of(L"C:\\b\\browser.exe", L"Browser.UserData.Work").empty(),
          "windows that named themselves something else are not claimed");
    Check(of(L"C:\\t\\tool.exe", L"Tool.FromItsShortcut") == L"3", "a window that chose no name is");
    Check(of(L"C:\\o\\old.exe", L"Old.FromItsShortcut") == L"4", "as is one nothing could be asked about");
    Check(of(L"C:\\t\\tool.exe", L"{6D809377}\\elsewhere\\tool.exe") == L"3", "a name made from a path is no choice");

    Check(apps::Derived(L"{1AC14E77}\\notepad.exe") && apps::Derived(L"D:\\x\\y.exe") && !apps::Derived(L"Chrome") &&
              !apps::Derived(L""),
          "which names are made from a path");
    Check(apps::Filed(L"C:\\b.exe", L"Web.App", true).exe.empty(), "a web app is not its browser");
    Check(apps::Filed(L"C:\\b.exe", L"Browser", false).exe == L"C:\\b.exe", "a program is itself");
    Check(apps::Filed(L"C:\\b.exe", L"D:\\b.exe", true).exe == L"C:\\b.exe", "as is one with arguments and no name");

    tbf::Item item;
    item.target = L"C:\\b.exe";
    Check(apps::Key(item) == item.target, "an item's line is named by its target");
    item.args = L"--app=1\t2";
    Check(apps::Key(item) == L"C:\\b.exe\x1f--app=1 2", "and its arguments, without tabs");
}

}  // namespace

// The thread pool has one persistent thread for the whole process, explorer's included. Whatever
// sits on it must not hang the panel, and the windows must still be named.
void CALLBACK SitOn(PTP_CALLBACK_INSTANCE, void* release, PTP_WORK) {
    WaitForSingleObject(release, 3000);
}

void BusyPoolThread() {
    namespace apps = tbf::apps;
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM, as on the panel's thread");
    const std::vector<apps::Window> idle = apps::OpenWindows();
    const HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    TP_CALLBACK_ENVIRON environment;
    InitializeThreadpoolEnvironment(&environment);
    SetThreadpoolCallbackPersistent(&environment);
    const PTP_WORK sitter = CreateThreadpoolWork(SitOn, release, &environment);
    SubmitThreadpoolWork(sitter);
    Sleep(100);
    const ULONGLONG start = GetTickCount64();
    const std::vector<apps::Window> busy = apps::OpenWindows();
    const ULONGLONG took = GetTickCount64() - start;
    SetEvent(release);
    WaitForThreadpoolWorkCallbacks(sitter, FALSE);
    CloseThreadpoolWork(sitter);
    DestroyThreadpoolEnvironment(&environment);
    CloseHandle(release);
    Check(took < 1500, "a busy pool thread does not hang the caller");
    int named = 0, differ = 0;
    for (const apps::Window& was : idle)
        for (const apps::Window& now : busy)
            if (was.handle == now.handle && !was.appId.empty()) {
                ++named;
                if (now.appId != was.appId) ++differ;
            }
    Check(named > 0 && differ == 0, "and every window keeps its name");
    CoUninitialize();
}

// A helper that gets no answer ends; one that goes on does not. In processes of their own, being about ending.
void Patience() {
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    for (const bool stuck : {true, false}) {
        std::wstring line = L"\"" + std::wstring(self) + (stuck ? L"\" --stuck" : L"\" --slow");
        STARTUPINFOW startup = {sizeof(startup)};
        PROCESS_INFORMATION process = {};
        if (!CreateProcessW(self, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return Check(false, "start itself");
        DWORD code = 0;
        Check(WaitForSingleObject(process.hProcess, 20000) == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &code) && code == (stuck ? 9u : 0u),
              stuck ? "a stuck helper ends itself" : "a slow one is let finish");
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

// Which button a thing is held on that the taskbar could pin, for which it opens a gap under the pointer.
void HeldOn() {
    const HWND bar = reinterpret_cast<HWND>(1), other = reinterpret_cast<HWND>(2);
    constexpr LONG kWide = 1920, kButton = 44;
    // Five of them from `from` on, with a gap in front of the one numbered `gap` (5: after the last; 6: none).
    const auto row = [&](LONG from, int gap) {
        std::vector<tbf::Spot> spots;
        for (int i = 0; i < 5; ++i) {
            const LONG left = from + (i + (i >= gap ? 1 : 0)) * kButton;
            tbf::Spot spot = {bar, {left, 0, left + kButton, 48}};
            spot.appId[0] = static_cast<wchar_t>(L'a' + i);
            spots.push_back(spot);
        }
        spots.push_back({other, {900, 0, 944, 48}, L"x"});
        return spots;
    };
    const auto at = [&](const std::vector<tbf::Spot>& spots, LONG x, bool edge) {
        const tbf::Spot* const meant = tbf::drag::MeantAt(spots, bar, kWide, {x, 20}, edge);
        return meant ? meant->appId[0] : L'-';
    };
    bool plain = true, middle = true, left = true, right = true;
    for (int i = 0; i < 5; ++i) {
        const wchar_t name = static_cast<wchar_t>(L'a' + i);
        for (LONG in = 1; in < kButton; in += 6) {
            plain = plain && at(row(850, 6), 850 + i * kButton + in, false) == name && at(row(12, 6), 12 + i * kButton + in, true) == name;
            // From the middle the gap moves both sides by half of it; whether it is in front of the button or after it, the button is meant.
            const LONG held = 850 + i * kButton + in;
            for (const int gap : {i, i + 1})
                if (at(row(850 - kButton / 2, gap), held, false) != name) middle = middle && (in < kButton / 2) == (gap == i + 1);
            left = left && at(row(12, i), 12 + i * kButton + in, true) == name;
            // Mirrored: the last of these is the first there, and those on the left of the gap have moved.
            const LONG from = kWide - 12 - 5 * kButton;
            right = right && at(row(from - kButton, i + 1), from + i * kButton + in, true) == name;
        }
    }
    Check(plain, "a button that something is held on");
    Check(middle, "one that has made room for it, on a taskbar with its icons in the middle");
    Check(left, "and at the left edge");
    Check(right, "and at the right edge, as in Arabic");
    Check(at(row(12, 6), 700, true) == L'-' && at(row(850, 6), 600, false) == L'-' && at({}, 600, false) == L'-', "and nothing where there is none");
}

// Setup replaces TbfShell.dll while explorer still has it mapped, and the loader loads the new one beside it.
void SpareFiles() {
    namespace spare = tbf::spare;
    Check(spare::Ours(L"tbfshell.DLL") && spare::Ours(L"TbfShell-2.dll") && spare::Ours(L"TbfShell-17.dll"), "the DLL and its copies are ours");
    Check(!spare::Ours(L"TbfShell-.dll") && !spare::Ours(L"TbfShell-2.old") && !spare::Ours(L"TbfShellTest_d.dll") && !spare::Ours(L"TbfShell-2x.dll"),
          "and nothing else is");

    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, ARRAYSIZE(system));
    const std::wstring directory = spare::Temporary() + L"\\tbf-unit-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(directory.c_str(), nullptr);
    const std::wstring dll = directory + L"\\TbfShell.dll";
    Check(spare::Free(directory), "where there is none, nothing is in the way");
    // Any small DLL will do.
    Check(CopyFileW((std::wstring(system) + L"\\version.dll").c_str(), dll.c_str(), TRUE) && spare::Free(directory), "one that nobody uses is free");
    Check(spare::Find(directory, L"*").size() == 1, "and stays as it is");

    const HMODULE old = LoadLibraryW(dll.c_str());
    Check(old && !spare::IsFree(dll), "a mapped one is not free");
    const std::wstring second = spare::Another(dll, [](const wchar_t*) { return false; });
    const std::wstring third = spare::Another(dll, [](const wchar_t* name) { return _wcsicmp(name, L"TbfShell-2.dll") == 0; });
    Check(second == directory + L"\\TbfShell-2.dll" && third == directory + L"\\TbfShell-3.dll", "a copy gets the first name nobody has");
    const HMODULE beside = LoadLibraryW(second.c_str());
    Check(beside && beside != old, "and is a DLL of its own beside the old one");
    spare::Tidy(directory);
    Check(spare::Find(directory, L"TbfShell-*").size() == 1, "a copy in use stays, one that is not goes");

    const size_t before = spare::Find(spare::Temporary(), L"TbfShell-*.old").size();  // an update on this computer may have left one
    Check(spare::Free(directory) && spare::ComesFree(dll), "Setup gets a free file in place of the mapped one");
    Check(spare::Find(directory, L"*").size() == 1, "with the copies out of its way");
    const HMODULE fresh = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);
    Check(fresh && FindResourceW(fresh, MAKEINTRESOURCEW(1), RT_VERSION), "and the content it had");
    if (fresh) FreeLibrary(fresh);
    if (beside) FreeLibrary(beside);
    if (old) FreeLibrary(old);
    spare::Tidy(directory);
    Check(spare::Find(spare::Temporary(), L"TbfShell-*.old").size() <= before, "what was moved aside goes once nothing has it any more");

    // Held open by a program that lets nobody have it: it cannot be moved either.
    const HANDLE held = CreateFileW(dll.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    Check(!spare::Free(directory) && spare::Find(directory, L"*").size() == 1, "one that cannot be moved is left where it is");
    CloseHandle(held);
    DeleteFileW(dll.c_str());
    Check(RemoveDirectoryW(directory.c_str()) != FALSE, "nothing is left behind");
}

int main(int argc, char** argv) {
    if (argc == 2 && (std::strcmp(argv[1], "--stuck") == 0 || std::strcmp(argv[1], "--slow") == 0)) {
        tbf::patience::Watch(700);
        for (int i = 0; i < (argv[1][3] == 'l' ? 12 : 200); ++i) {
            Sleep(150);
            if (argv[1][3] == 'l') tbf::patience::Beat();
        }
        return 0;
    }
    Patience();
    SpareFiles();
    Matching();
    // Wants windows of other programs to look at, which a build server has none of.
    if (argc < 2 || std::strcmp(argv[1], "--no-desktop") != 0) BusyPoolThread();
    CopyWindows();
    ListsOfButtons();
    HeldOn();
    CommandLines();
    FileManagers();
    Json();
    Configuration();
    Colours();
    Offsets();
    KnownPlaces();
    JumpPlaces();
    Anchors();
    OnTheDock();
    StyledTaskbars();
    Cards();
    MenuRows();
    ProgramLists();
    Layouts();
    Fills();
    FolderChecks();
    std::printf(g_failed ? "%d check(s) failed\n" : "all checks passed\n", g_failed);
    return g_failed != 0;
}
