// How the DLL in explorer asks TbfOpen.exe to start something, or to read what the folders'
// shortcuts stand for:
//
//   TbfOpen.exe --run <open|runas|show|properties> <target> <arguments> <working directory>
//   TbfOpen.exe --resolve <data directory>
//
// and for the taskbar's right-click list of an item (its jump list), which TbfOpen.exe shows:
//
//   TbfOpen.exe --jump <data directory> <panel window> <token> <x> <y> <name> <target> <arguments> <working directory>
//
// x, y are screen pixels: the list's bottom edge sits there, centred on x. TbfOpen.exe stays while
// the list is up, and says what became of it by sending kJumpMessage to the panel window, with the
// token as wParam and a Jump as lParam. The panel answers 0 if it no longer wants the list.
#pragma once
#include <string>

namespace tbf::run {

// Where Settings is to open (editor\Place.cs): the identity of the folder's pin, then a step for each
// folder gone into and perhaps the item picked, each as its place in the folder above, a bar, its name.
constexpr wchar_t kAtFolder[] = L"--at-folder", kAtStep[] = L"--at-step", kAtItem[] = L"--at-item";
constexpr wchar_t kTake[] = L"--take";  // and a file to put into the folder; as often as there are files

constexpr wchar_t kSwitch[] = L"--run";
constexpr wchar_t kOpen[] = L"open";
constexpr wchar_t kRunAsAdmin[] = L"runas";
constexpr wchar_t kShow[] = L"show";  // show the target in its directory
constexpr wchar_t kProperties[] = L"properties";  // Windows' own window about it
// Last of all, after --run or --open-all: chosen in a folder that was opened from the Dock of RustyFiles, whose own file
// manager is then to show what is a folder.
constexpr wchar_t kFromDock[] = L"--from-dock";
constexpr wchar_t kResolve[] = L"--resolve";
constexpr wchar_t kTargetsFile[] = L"targets.tsv";  // what --resolve writes into the data directory
// A change to the folders made in the panel (open\change.h): --edit, the data directory, what kind, the item,
// the folder it goes to, its place there, and its new name; what a kind has no use for is empty.
constexpr wchar_t kEdit[] = L"--edit";
constexpr int kEditArguments = 8;  // the program's name included
// Everything in a folder, started one after another: --open-all, the data directory, the folder (edit::Text).
constexpr wchar_t kOpenAll[] = L"--open-all";
constexpr int kOpenAllArguments = 4;
// The same for a folder on the taskbar, chosen in the list Windows shows for a right click on its pin: --all, the pin's
// identity. Unlike --open-all it asks first, in the panel, unless the folder is set not to.
constexpr wchar_t kAll[] = L"--all";
// What is in a directory (open\list.h): --list, the data directory, the panel's window and a token, the
// directory, how many files at most, "newest" or "name", the pictures' side in pixels, the language. It tells
// the panel each time there is more to show, with the token as wParam; the panel answers 0 once it has no
// more use for it. With an lParam of 1 it only asks whether the panel still has.
// Or what in it, and in the directories inside it, has a name that fits: --find, with what was typed in
// place of the order. That goes on until the panel has no more use for it, and hears what else is typed: its
// first message has a window of its own as lParam, for WM_COPYDATA messages of kFindRequest (common\product.h).
constexpr wchar_t kList[] = L"--list", kFind[] = L"--find";
constexpr int kListArguments = 10;
constexpr unsigned kListMessage = 0x8000 + 13;  // WM_APP + 13
// Where the taskbar's buttons for the folders are (open\spots.h): --spots, the panel's window, a token. The
// answers are WM_COPYDATA messages of kSpots (common\product.h).
constexpr wchar_t kFindSpots[] = L"--spots";
constexpr wchar_t kJump[] = L"--jump";
// Something is being dragged (open\drop.h): --drop, the data directory, the panel's window, a token and the window that has the
// mouse meanwhile (common\drag.h). It asks for the folder whose pin the pointer rests on, and takes what is dropped on the
// panel (common\product.h, kDropClass).
constexpr wchar_t kDrop[] = L"--drop";
constexpr int kDropArguments = 6;  // the program's name included
// What the taskbar's list of a program has in it, for the panel's own menu (open\entries.h): --entries, the data directory,
// the panel's window and a token, the pictures' side in pixels, the language, the item's target, arguments and working
// directory. The answer is a WM_COPYDATA message of kEntriesFound (common\product.h).
constexpr wchar_t kEntries[] = L"--entries";
constexpr int kEntriesArguments = 10;
// Ends the programs that have these windows, without asking them: --end, then <window>:<process> for each.
constexpr wchar_t kEnd[] = L"--end";
constexpr int kJumpArguments = 11;  // the program's name included
constexpr unsigned kJumpMessage = 0x8000 + 9;  // WM_APP + 9
constexpr wchar_t kListClass[] = L"Windows.UI.Core.CoreWindow";  // the class of the list's window
// While a folder is shown, TbfOpen.exe says where its pin's button is (--follow panel token appId x y,
// the point being somewhere on the panel's monitor): the message's lParam holds the button's middle in
// screen pixels, both parts kNowhere if it cannot be seen. The panel answers 0 once it has no more use
// for it.
// TbfLoader.exe, beside the Dock of RustyFiles (loader\helper.h). The tests add the process that has the panel, and its
// data directory.
constexpr wchar_t kDock[] = L"--dock";
constexpr wchar_t kFollow[] = L"--follow";
constexpr int kFollowArguments = 7;  // the program's name included
constexpr unsigned kFollowMessage = 0x8000 + 12;  // WM_APP + 12
constexpr short kNowhere = -32768;
// Shown: the list is up. Failed: this item has none here. Chosen: a row was pressed. Escaped: closed
// with Esc. Away: something else was pressed.
enum class Jump { Shown = 1, Failed, Chosen, Escaped, Away };

// Asks Windows, and Windows the user, for a folder's first pin (open\pinask.h): --pin, the pin's identity, and the settings'
// window as a number. The answer is the exit code, and editor\TaskbarSync.cs has the same list.
constexpr wchar_t kPin[] = L"--pin";
constexpr int kPinArguments = 4;  // the program's name included
enum class PinAnswer {
    Yes = 10,
    No,           // or the question was put away
    Unsupported,  // this Windows has no such question
    NotAllowed,   // not for this program, or not now: the user has not been asked
    NotInStart,   // it does not find the folder's shortcut in the Start menu
    Failed,
    None,         // nobody answered
};

// Appends `value` so that CommandLineToArgvW gives it back unchanged, whatever is in it.
inline void Append(std::wstring& line, const std::wstring& value) {
    line += L" \"";
    size_t slashes = 0;
    for (const wchar_t c : value) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        // Backslashes are literal, except before a quote, where each one has to be doubled.
        line.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        line += c;
    }
    line.append(slashes * 2, L'\\');  // these come before our closing quote
    line += L'"';
}

inline std::wstring CommandLine(const std::wstring& helper, const wchar_t* verb, const std::wstring& target,
                                const std::wstring& arguments, const std::wstring& workingDir) {
    std::wstring line = L"\"" + helper + L"\"";  // a path cannot hold a quote
    Append(line, kSwitch);
    Append(line, verb);
    Append(line, target);
    Append(line, arguments);
    Append(line, workingDir);
    return line;
}

}  // namespace tbf::run
