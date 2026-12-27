#include "drop.h"

#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <algorithm>

#include "../common/drag.h"
#include "../common/product.h"
#include "../common/util.h"
#include "../common/words.h"
#include "../shell/log.h"
#include "change.h"
#include "files.h"
#include "spots.h"

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using tbf::words::Say;

namespace tbf::drop {
namespace {

constexpr UINT kTickMs = 30;
constexpr int kCoveredTicks = 20;
constexpr UINT kWork = WM_APP + 2;        // to itself: what was dropped is to be made into items, or has been copied
constexpr ULONGLONG kRestMs = 450;        // on a pin
constexpr ULONGLONG kUncoveredMs = 500;   // for the taskbar to take back a button it has made, once that is covered
constexpr ULONGLONG kLetGoMs = 200;       // then nobody drops it here any more
constexpr ULONGLONG kLongestDropMs = 3000;  // unless it was over the panel: the drop comes from the other program
constexpr size_t kMostThings = 200, kLongestTarget = 2048;

CLIPFORMAT Format(const wchar_t* name) {
    return static_cast<CLIPFORMAT>(RegisterClipboardFormatW(name));
}

bool Has(IDataObject* data, CLIPFORMAT format) {
    FORMATETC wanted = {format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return data->QueryGetData(&wanted) == S_OK;
}

std::vector<BYTE> Bytes(IDataObject* data, CLIPFORMAT format) {
    FORMATETC wanted = {format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium = {};
    std::vector<BYTE> bytes;
    if (data->GetData(&wanted, &medium) != S_OK) return bytes;
    if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal) {
        const SIZE_T size = GlobalSize(medium.hGlobal);
        if (const auto* const from = static_cast<const BYTE*>(GlobalLock(medium.hGlobal))) {
            if (size <= (4 << 20)) bytes.assign(from, from + size);
            GlobalUnlock(medium.hGlobal);
        }
    }
    ReleaseStgMedium(&medium);
    return bytes;
}

std::wstring TextOf(const std::vector<BYTE>& bytes) {
    const auto* const text = reinterpret_cast<const wchar_t*>(bytes.data());
    return std::wstring(text, wcsnlen(text, bytes.size() / sizeof(wchar_t)));
}

bool Starts(const std::wstring& text, const wchar_t* with) {
    return _wcsnicmp(text.c_str(), with, wcslen(with)) == 0;
}

bool IsWeb(const std::wstring& text) {
    return (Starts(text, L"http://") || Starts(text, L"https://")) && text.size() < kLongestTarget &&
           text.find_first_of(L" \t\r\n") == std::wstring::npos;
}

std::wstring Address(IDataObject* data) {
    std::wstring address = TextOf(Bytes(data, Format(CFSTR_INETURLW)));
    if (address.empty()) address = TextOf(Bytes(data, CF_UNICODETEXT));
    const size_t from = address.find_first_not_of(L" \t\r\n");
    address = from == std::wstring::npos ? L"" : address.substr(from, address.find_last_not_of(L" \t\r\n") - from + 1);
    return IsWeb(address) ? address : L"";
}

// A browser offers the link as a file too, named after the page; else the address's own name.
std::wstring TitleOf(IDataObject* data, const std::wstring& address) {
    const std::vector<BYTE> bytes = Bytes(data, Format(CFSTR_FILEDESCRIPTORW));
    if (bytes.size() >= sizeof(FILEGROUPDESCRIPTORW)) {
        const auto* const group = reinterpret_cast<const FILEGROUPDESCRIPTORW*>(bytes.data());
        std::wstring name(group->fgd[0].cFileName, wcsnlen(group->fgd[0].cFileName, MAX_PATH));
        name = name.substr(0, name.rfind(L'.'));
        if (group->cItems && !name.empty()) return name;
    }
    const size_t host = address.find(L"://") + 3;
    return address.substr(host, address.find_first_of(L"/?#", host) - host);
}

std::wstring NameOf(IShellItem* item, SIGDN form) {
    PWSTR text = nullptr;
    std::wstring name;
    if (SUCCEEDED(item->GetDisplayName(form, &text)) && text) name = text;
    CoTaskMemFree(text);
    return name;
}

// As Settings names what is dropped there (editor\Incoming.cs, Library.FromPath): a file by its name without the ending, and
// something of the shell's that is no file by what the shell calls it.
bool ThingOf(IShellItem* item, Thing& thing) {
    const std::wstring path = NameOf(item, SIGDN_FILESYSPATH);
    if (!path.empty() && !PathIsRelativeW(path.c_str())) {
        thing.target = path;
        const bool directory = PathIsDirectoryW(path.c_str()) != FALSE;
        std::wstring name = path.substr(path.find_last_of(L'\\') + 1);
        if (!directory && name.rfind(L'.') != std::wstring::npos && name.rfind(L'.')) name.erase(name.rfind(L'.'));
        thing.name = name.empty() ? path : name;
        return list::There(path);
    }
    std::wstring parsing = NameOf(item, SIGDN_DESKTOPABSOLUTEPARSING);
    constexpr wchar_t kApps[] = L"::{4234d49b-0245-4df3-b780-3893943456e1}\\";
    thing.name = NameOf(item, SIGDN_NORMALDISPLAY);
    if (Starts(parsing, kApps)) parsing.erase(0, ARRAYSIZE(kApps) - 1);
    else if (Starts(parsing, L"::")) return thing.target = L"shell:" + parsing, !thing.name.empty();
    else if (parsing.find(L"://") != std::wstring::npos) return thing.target = parsing, !thing.name.empty();
    else if (!PathIsRelativeW(parsing.c_str())) return false;  // in an archive: there is no such file
    // An installed app is named by its identity alone, so whether it is one has to be asked.
    ComPtr<IShellItem> app;
    thing.target = L"shell:AppsFolder\\" + parsing;
    return !parsing.empty() && !thing.name.empty() && SUCCEEDED(SHCreateItemFromParsingName(thing.target.c_str(), nullptr, IID_PPV_ARGS(&app)));
}

std::vector<std::wstring> Paths(IDataObject* data) {
    std::vector<std::wstring> paths;
    FORMATETC wanted = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM medium = {};
    if (data->GetData(&wanted, &medium) != S_OK) return paths;
    const HDROP files = static_cast<HDROP>(medium.hGlobal);
    const UINT count = (std::min)(DragQueryFileW(files, 0xFFFFFFFF, nullptr, 0), 5000u);
    for (UINT i = 0; i < count; ++i) {
        std::wstring path(DragQueryFileW(files, i, nullptr, 0), L'\0');
        DragQueryFileW(files, i, path.data(), static_cast<UINT>(path.size() + 1));
        if (!PathIsRelativeW(path.c_str())) paths.push_back(std::move(path));
    }
    ReleaseStgMedium(&medium);
    return paths;
}

bool Offers(IDataObject* data) {
    return Has(data, CF_HDROP) || Has(data, Format(CFSTR_SHELLIDLIST)) || !Address(data).empty();
}

// ---- pictures --------------------------------------------------------------------------------------

bool Extract(IWICImagingFactory* wic, const std::wstring& file, int index, const std::wstring& to) {
    HICON icon = nullptr;
    if (file.empty() || SHDefExtractIconW(file.c_str(), index, 0, &icon, nullptr, 96) != S_OK || !icon) return false;
    ComPtr<IWICBitmap> bitmap;
    const HRESULT hr = wic->CreateBitmapFromHICON(icon, &bitmap);
    DestroyIcon(icon);
    return SUCCEEDED(hr) && list::WritePicture(wic, bitmap.Get(), 96, to);
}

std::wstring Whole(const wchar_t* path) {  // with the variables in it filled in
    wchar_t whole[2048] = {};
    const DWORD length = ExpandEnvironmentStringsW(path, whole, ARRAYSIZE(whole));
    return length && length <= ARRAYSIZE(whole) ? whole : path;
}

// An app from the Store as the taskbar shows it. The shell gives it on a plate of colour, made for the tiles of Windows 8;
// the picture without is beside it in the app's package, named after its size: AppList.targetsize-96_altform-unplated.png.
bool OfApp(IWICImagingFactory* wic, const std::wstring& target, const std::wstring& to) {
    constexpr PROPERTYKEY kInstallPath = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 15};
    constexpr PROPERTYKEY kSmallLogo = {{0x86D40B4D, 0x9069, 0x443C, {0x81, 0x9A, 0x2A, 0x54, 0x09, 0x0D, 0xCC, 0xEC}}, 2};
    if (!Starts(target, L"shell:AppsFolder\\")) return false;
    ComPtr<IShellItem2> item;
    PWSTR package = nullptr, logo = nullptr;
    std::wstring file;
    if (SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&item))) && SUCCEEDED(item->GetString(kInstallPath, &package)) &&
        SUCCEEDED(item->GetString(kSmallLogo, &logo)) && *package && *logo)
        file = std::wstring(package) + L"\\" + logo;
    CoTaskMemFree(package);
    CoTaskMemFree(logo);
    if (file.empty() || file.rfind(L'.') == std::wstring::npos) return false;
    DWORD light = 0, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", RRF_RT_REG_DWORD,
                 nullptr, &light, &size);
    const std::wstring stem = file.substr(0, file.rfind(L'.')), directory = stem.substr(0, stem.rfind(L'\\') + 1);
    WIN32_FIND_DATAW found;
    const HANDLE find = FindFirstFileW((stem + L"*unplated*.png").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE) return false;
    int best = 0;
    do {
        const std::wstring name = found.cFileName;
        const size_t at = name.find(L"targetsize-");
        const int side = at == std::wstring::npos ? 0 : _wtoi(name.c_str() + at + 11);
        if (side <= 0 || side > 256 || name.find(L"contrast") != std::wstring::npos) continue;
        // The one for this theme, if there are two; then the smallest that is large enough, or else the largest.
        const bool forLight = name.find(L"lightunplated") != std::wstring::npos;
        const int worth = (side >= 96 ? 1000 - side : side) + (forLight == (light != 0) ? 2000 : forLight ? 0 : 1);
        if (worth > best) best = worth, file = directory + name;
    } while (FindNextFileW(find, &found));
    FindClose(find);
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    return best && SUCCEEDED(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
           SUCCEEDED(decoder->GetFrame(0, &frame)) && list::WritePicture(wic, frame.Get(), 96, to);
}

// A shortcut's own picture, or that of what it leads to: the shell would lay its arrow over it, and shows a blank page for one
// that leads to an app without a file.
bool OfShortcut(IWICImagingFactory* wic, const std::wstring& path, const std::wstring& to) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    wchar_t text[2048] = {};
    int index = 0;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&file)) ||
        FAILED(file->Load(path.c_str(), STGM_READ)))
        return false;
    if (SUCCEEDED(link->GetIconLocation(text, ARRAYSIZE(text), &index)) && text[0]) return Extract(wic, Whole(text), index, to);
    text[0] = L'\0';
    if (link->GetPath(text, ARRAYSIZE(text), nullptr, SLGP_RAWPATH) == S_OK && text[0]) return Extract(wic, Whole(text), 0, to);
    ComPtr<IShellItem2> item;
    PWSTR target = nullptr;
    constexpr PROPERTYKEY kTargetParsingPath = {{0xB9B4B3FC, 0x2B51, 0x4A42, {0xB5, 0xD8, 0x32, 0x41, 0x46, 0xAF, 0xCF, 0x25}}, 2};
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) || FAILED(item->GetString(kTargetParsingPath, &target)))
        return false;
    const std::wstring app = std::wstring(L"shell:AppsFolder\\") + target;
    CoTaskMemFree(target);
    return OfApp(wic, app, to) || list::SavePicture(wic, app, 96, true, to);
}

bool OfBrowser(IWICImagingFactory* wic, const std::wstring& to) {
    wchar_t program[260] = {}, icon[1024] = {};
    DWORD size = sizeof(program);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\https\\UserChoice", L"ProgId",
                     RRF_RT_REG_SZ, nullptr, program, &size) != ERROR_SUCCESS)
        return false;
    size = sizeof(icon);
    if (RegGetValueW(HKEY_CLASSES_ROOT, (std::wstring(program) + L"\\DefaultIcon").c_str(), nullptr, RRF_RT_REG_SZ, nullptr, icon, &size) != ERROR_SUCCESS)
        return false;
    const int index = PathParseIconLocationW(icon);
    PathUnquoteSpacesW(icon);
    return Extract(wic, Whole(icon), index, to);
}

// ---- the window ------------------------------------------------------------------------------------

// Whether what is dropped may be fetched after the other program has gone on with its own things.
bool CanWait(IDataObject* data) {
    ComPtr<IDataObjectAsyncCapability> able;
    BOOL can = FALSE;
    return SUCCEEDED(data->QueryInterface(IID_PPV_ARGS(&able))) && SUCCEEDED(able->GetAsyncMode(&can)) && can;
}

// Then the shell copies on threads that end with this program, and says to nobody when they are done. Without, it is done
// when it returns.
void DoNotWait(IDataObject* data) {
    ComPtr<IDataObjectAsyncCapability> able;
    if (SUCCEEDED(data->QueryInterface(IID_PPV_ARGS(&able)))) able->SetAsyncMode(FALSE);
}

// These files as the shell would put them on a drag of its own.
ComPtr<IDataObject> DataFor(const std::vector<std::wstring>& paths) {
    std::vector<PIDLIST_ABSOLUTE> lists;
    for (const std::wstring& path : paths) {
        PIDLIST_ABSOLUTE list = nullptr;
        if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &list, 0, nullptr))) lists.push_back(list);
    }
    ComPtr<IShellItemArray> items;
    ComPtr<IDataObject> data;
    if (!lists.empty() && lists.size() == paths.size() &&
        SUCCEEDED(SHCreateShellItemArrayFromIDLists(static_cast<UINT>(lists.size()), const_cast<PCIDLIST_ABSOLUTE*>(lists.data()), &items)))
        items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data));
    for (const PIDLIST_ABSOLUTE list : lists) CoTaskMemFree(list);
    return data;
}

// Where the folders' pins are, asked for on a thread of its own: the answer can take a while, and what is dragged over the
// panel is not to wait for it.
class Pins {
public:
    void Start(HWND panel) {
        panel_ = panel;
        DWORD aligned = 1, size = sizeof(aligned);  // in the middle, unless it says otherwise
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"TaskbarAl", RRF_RT_REG_DWORD, nullptr, &aligned, &size);
        atTheEdge_ = aligned == 0;
        wanted_ = CreateEventW(nullptr, FALSE, TRUE, nullptr);
        const auto run = [](void* self) -> DWORD { return static_cast<Pins*>(self)->Run(), 0; };
        if (wanted_)
            if (const HANDLE thread = CreateThread(nullptr, 0, run, this, 0, nullptr)) CloseHandle(thread);
    }
    void Look() { SetEvent(wanted_); }
    // The folder's at a point of this bar: its identity, and its place on the screen. Windows 10 makes a button for what it
    // could pin where it is held, as if it were pinned there already, which looks no different from an app that is: then the
    // folder's is the one after it, `perhaps`.
    bool At(HWND bar, POINT point, std::wstring& appId, RECT& button, bool& perhaps) {
        RECT all = {};
        if (!GetWindowRect(bar, &all)) return false;
        point.x -= all.left;
        point.y -= all.top;
        Lock lock(lock_);
        const Spot* const meant = drag::MeantAt(spots_, bar, all.right - all.left, point, atTheEdge_);
        const Spot* folder = meant;
        if (meant && wcscmp(meant->appId, spots::kIdle) == 0 && ++folder == spots_.data() + spots_.size()) folder = nullptr;
        if (!folder || folder->bar != bar || !IsFolderAppId(folder->appId)) return false;
        perhaps = folder != meant;
        appId = folder->appId;
        button = meant->at;
        OffsetRect(&button, all.left, all.top);
        return true;
    }

private:
    void Run() {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
        spots::Reader reader;
        if (!reader.Start(panel_)) return Log(L"drop: the taskbar has nothing to ask");
        while (WaitForSingleObject(wanted_, INFINITE) == WAIT_OBJECT_0) {
            std::vector<Spot> now = reader.ReadAll();
            {
                Lock lock(lock_);
                spots_.swap(now);
            }
            Sleep(90);
        }
    }
    HWND panel_ = nullptr;
    bool atTheEdge_ = false;
    HANDLE wanted_ = nullptr;
    SRWLOCK lock_ = SRWLOCK_INIT;
    std::vector<Spot> spots_;
};

// The part of the screen that the Start menu, or the search beside it, takes up. Its window has all of the screen, the most
// of it with nothing there, so what is under a grid of points is looked at.
RECT StartMenu() {
    RECT all = {}, found = {};
    const HWND front = GetForegroundWindow();
    wchar_t name[64] = {};
    if (!front || !GetClassNameW(front, name, ARRAYSIZE(name)) || wcscmp(name, L"Windows.UI.Core.CoreWindow") != 0 || !GetWindowRect(front, &all))
        return found;
    constexpr LONG kAcross = 16, kDown = 32;
    for (LONG y = all.top + kDown / 2; y < all.bottom; y += kDown)
        for (LONG x = all.left + kAcross / 2; x < all.right; x += kAcross) {
            const HWND under = WindowFromPoint({x, y});
            if (!under || GetAncestor(under, GA_ROOT) != front) continue;
            const RECT around = {x - kAcross, y - kDown, x + kAcross, y + kDown};
            UnionRect(&found, &found, &around);
        }
    IntersectRect(&found, &found, &all);
    return found;
}

class Taker : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IDropTarget> {
public:
    explicit Taker(const Request& request) : request_(request) {}

    void Run() {
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        WNDCLASSEXW windowClass = {sizeof(windowClass)};
        windowClass.lpfnWndProc = Heard;
        windowClass.hInstance = instance;
        windowClass.lpszClassName = kDropClass;
        RegisterClassExW(&windowClass);
        const auto make = [&] {
            const HWND window = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kDropClass, L"", WS_POPUP, 0, 0, 1,
                                                1, nullptr, nullptr, instance, this);
            if (window) SetLayeredWindowAttributes(window, 0, 1, LWA_ALPHA);  // nothing to be seen, but there for the pointer
            return window;
        };
        window_ = make();
        if (!window_) return;
        // Windows 10's taskbar takes files that are dropped on a pin, and puts them in the list of its right-click menu.
        if (Windows10()) onPin_ = make();
        if (onPin_) RegisterDragDrop(onPin_, this);
        CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&picture_));
        const HRESULT hr = RegisterDragDrop(window_, this);
        if (SUCCEEDED(hr) && Ask(L"", {}) == Answer::Yes) {
            pins_.Start(request_.panel);
            SetTimer(window_, 1, kTickMs, nullptr);
            MSG message;
            while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        } else if (FAILED(hr)) {
            Log(L"drop: cannot be dropped on (0x%08lX)", hr);
        }
        LetGoOfShell();
        for (const HWND window : {onPin_, window_})
            if (window) RevokeDragDrop(window), DestroyWindow(window);
    }

    IFACEMETHODIMP DragEnter(IDataObject* data, DWORD keys, POINTL at, DWORD* effect) override {
        data_ = data;
        offers_ = Offers(data);
        const HRESULT hr = Over(keys, at, effect);
        POINT point = {at.x, at.y};
        if (picture_) picture_->DragEnter(window_, data, &point, *effect);
        return hr;
    }
    IFACEMETHODIMP DragOver(DWORD keys, POINTL at, DWORD* effect) override {
        const HRESULT hr = Over(keys, at, effect);
        POINT point = {at.x, at.y};
        if (picture_) picture_->DragOver(&point, *effect);
        return hr;
    }
    IFACEMETHODIMP DragLeave() override {
        if (picture_) picture_->DragLeave();
        LetGoOfShell();
        Describe(false);
        data_.Reset();
        Tell(kDragAway);
        return S_OK;
    }
    IFACEMETHODIMP Drop(IDataObject* data, DWORD keys, POINTL at, DWORD* effect) override {
        POINT point = {at.x, at.y};
        const DWORD allowed = *effect;
        data_ = data;
        Over(keys, at, effect);
        const DropOn on = on_;
        const bool taken = *effect != DROPEFFECT_NONE && (on == DropOn::Directory ? shell_ != nullptr : Where());
        if (picture_) picture_->Drop(data, &point, *effect);
        done_ = true;
        Hide();  // what is pressed next is for the panel
        if (!taken) {
            *effect = DROPEFFECT_NONE;
            LetGoOfShell();
            Finish(false);
            return S_OK;
        }
        if (on == DropOn::Folder) {
            things_ = Read(data);  // while the other program is there to be asked; the rest can wait until it is let go
            Finish(true);
        } else {
            const std::wstring directory = list::PathOf(into_.text);
            const std::vector<std::wstring> paths = Paths(data);
            for (const std::wstring& path : paths) {
                std::wstring there = directory + (directory.empty() || directory.back() == L'\\' ? L"" : L"\\") + path.substr(path.find_last_of(L'\\') + 1);
                if (!list::There(there)) coming_.push_back(std::move(there));
            }
            if (dragKeys_ & MK_RBUTTON) {
                asks_ = true;
                Tell(kDragAsking);
                SetForegroundWindow(window_);  // or the menu would not go away again
            }
            if (CanWait(data)) files_ = DataFor(paths);
            if (files_) {
                // The window it came from is let go of at once, however long this takes. It is told of no move, or it
                // could take away what has been moved.
                shell_->DragLeave();
                allowed_ = allowed;
                keys_ = keys | dragKeys_;
                at_ = at;
                if (*effect == DROPEFFECT_MOVE) *effect = DROPEFFECT_NONE;
            } else {
                DoNotWait(data);
                *effect = allowed;
                shell_->Drop(data, keys, at, effect);
                shell_.Reset();
                asks_ = false;
            }
            if (!asks_) Finish(true);
        }
        data_.Reset();
        result_.on = on;
        result_.token = request_.token;  // Work has something to do from here on, and not while the shell was waited for
        PostMessageW(window_, kWork, 0, 0);
        return S_OK;
    }

private:
    enum class Answer { Yes, No, Nobody };

    static LRESULT CALLBACK Heard(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE)
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        auto* const self = reinterpret_cast<Taker*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!self) return DefWindowProcW(window, message, wParam, lParam);
        switch (message) {
            case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
            case WM_TIMER: return self->Tick(), 0;
            case kDropPlace: return self->Place(wParam, lParam), 0;
            case kWork: return self->Work(), 0;
            case WM_EXITMENULOOP:
                if (self->asks_) self->Finish(true);  // answered: how long it takes from here on is not the panel's concern
                return 0;
            case WM_COPYDATA: {
                const auto* const data = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
                if (reinterpret_cast<HWND>(wParam) != self->request_.panel || data->dwData != kDropInto || data->cbData != sizeof(DropInto)) return 0;
                self->into_ = *static_cast<const DropInto*>(data->lpData);
                self->into_.text[ARRAYSIZE(self->into_.text) - 1] = L'\0';
                return 1;
            }
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    // Over the panel, or away with it.
    void Place(WPARAM from, LPARAM to) {
        const auto x = [](ULONGLONG both) { return static_cast<LONG>(static_cast<DWORD>(both)); };
        const auto y = [](ULONGLONG both) { return static_cast<LONG>(static_cast<DWORD>(both >> 32)); };
        const RECT at = {x(from), y(from), x(static_cast<ULONGLONG>(to)), y(static_cast<ULONGLONG>(to))};
        if (done_ || at.right <= at.left || at.bottom <= at.top) return Hide();
        if (!IsRectEmpty(&button_)) Cover();
        SetWindowPos(window_, HWND_TOPMOST, at.left, at.top, at.right - at.left, at.bottom - at.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        int looked = 0;
        for (HWND above = window_; (above = GetWindow(above, GW_HWNDPREV)) != nullptr && looked < 1000; ++looked)
            if (above == request_.panel) return PutPanelUnder();
    }

    // To the very top goes only who may take the foreground, which is not always given to this program: then it is where it
    // was, under the panel. The other way round nobody has to be asked.
    void PutPanelUnder() {
        SetWindowPos(request_.panel, window_, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    }

    void Cover() {
        if (onPin_)
            SetWindowPos(onPin_, HWND_TOPMOST, button_.left, button_.top, button_.right - button_.left, button_.bottom - button_.top,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    void Hide() {
        ShowWindow(window_, SW_HIDE);
        if (onPin_) ShowWindow(onPin_, SW_HIDE);
    }

    void Tick() {
        if (done_) return Work();
        const ULONGLONG now = GetTickCount64();
        if (!IsWindow(request_.panel)) return PostQuitMessage(0);
        if (!drag::UnderWay(request_.dragger)) {
            if (!letGo_) letGo_ = now;
            if (now - letGo_ > (data_ ? kLongestDropMs : kLetGoMs)) {
                Finish(false);
                PostQuitMessage(0);
            }
            return;
        }
        letGo_ = 0;
        POINT cursor = {};
        GetCursorPos(&cursor);
        RECT here = {}, button = {};
        if (IsWindowVisible(window_) && GetWindowRect(window_, &here) && PtInRect(&here, cursor) && WindowFromPoint(cursor) == request_.panel) {
            if (++covered_ == kCoveredTicks) Log(L"drop: the panel stays above the window that things are dropped on");
            PutPanelUnder();
        } else {
            covered_ = 0;
        }
        std::wstring pin;
        bool perhaps = false;
        if (const HWND bar = coveredSince_ ? bar_ : drag::TaskbarAt(cursor)) {
            bar_ = bar;
            pins_.Look();  // they make room for what is dragged from the Start menu, and move
            pins_.At(bar, cursor, pin, button, perhaps);
        }
        if (coveredSince_) {
            // Covered, it is not held over the taskbar any more, which takes its button away again. An app's stays.
            const bool there = PtInRect(&button_, cursor) != FALSE;
            if (there && (perhaps || pin != pin_) && now - coveredSince_ < kUncoveredMs) return;
            coveredSince_ = 0;
            if (!there || perhaps || pin != pin_ || Ask(pin_.c_str(), {button_.left, button_.top}) != Answer::Yes) ShowWindow(onPin_, SW_HIDE);
            return;
        }
        if (pin != pin_ || perhaps != perhaps_ || (perhaps && !EqualRect(&button, &button_))) {
            pin_ = pin;
            perhaps_ = perhaps;
            if (perhaps) button_ = button;
            restsSince_ = now;
            asked_ = false;
        }
        if (pin_.empty() || asked_ || now - restsSince_ < kRestMs) return;
        button_ = button;
        if (perhaps) {
            asked_ = true;
            coveredSince_ = now;
            return Cover();
        }
        const Answer answer = Ask(pin_.c_str(), {button.left, button.top});
        asked_ = answer != Answer::Nobody;
        if (answer == Answer::No) PostQuitMessage(0);
    }

    Answer Ask(const wchar_t* appId, POINT corner) {
        DragRequest wanted = {window_, request_.token, corner.x, corner.y};
        if (*appId) wanted.avoid = StartMenu();
        wcsncpy_s(wanted.appId, appId, _TRUNCATE);
        COPYDATASTRUCT data = {kDragRequest, sizeof(wanted), &wanted};
        DWORD_PTR taken = 0;
        if (!SendMessageTimeoutW(request_.panel, WM_COPYDATA, reinterpret_cast<WPARAM>(window_), reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG,
                                 1000, &taken))
            return Answer::Nobody;
        return taken ? Answer::Yes : Answer::No;
    }

    LRESULT Tell(LPARAM where) {
        DWORD_PTR answer = 0;
        return SendMessageTimeoutW(request_.panel, kDragMessage, request_.token, where, SMTO_ABORTIFHUNG, 500, &answer) ? static_cast<LRESULT>(answer) : 0;
    }

    bool Where() {
        DWORD_PTR told = 0;
        into_ = {};
        return SendMessageTimeoutW(request_.panel, kDropAsk, request_.token, 0, SMTO_ABORTIFHUNG, 1000, &told) && told && into_.text[0];
    }

    // The panel says what is there, and draws where it would go. A directory is the shell's own business.
    HRESULT Over(DWORD keys, POINTL at, DWORD* effect) {
        const DWORD allowed = *effect;
        *effect = DROPEFFECT_NONE;
        if (keys & (MK_LBUTTON | MK_RBUTTON)) dragKeys_ = keys & (MK_LBUTTON | MK_RBUTTON);
        const LRESULT there = coveredSince_ ? 0 : Tell(MAKELPARAM(at.x, at.y));
        on_ = static_cast<DropOn>(there & 0xFF);
        Describe(on_ == DropOn::Folder && offers_);
        if (on_ != DropOn::Directory) {
            LetGoOfShell();
            if (on_ == DropOn::Folder && offers_)
                *effect = allowed & DROPEFFECT_LINK ? DROPEFFECT_LINK : allowed & DROPEFFECT_COPY ? DROPEFFECT_COPY : DROPEFFECT_NONE;
            return S_OK;
        }
        const LRESULT which = there >> 8;
        *effect = allowed;
        if (!shell_ || which != which_) {
            LetGoOfShell();
            which_ = which;
            const std::wstring path = Where() && into_.on == DropOn::Directory ? list::PathOf(into_.text) : std::wstring();
            ComPtr<IShellItem> item;
            if (!path.empty() && SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
                // With the right button it asks what to do, in a menu, which has to be some window's.
                ComPtr<IParentAndItem> both;
                ComPtr<IShellFolder> parent;
                PITEMID_CHILD child = nullptr;
                if (dragKeys_ & MK_RBUTTON && SUCCEEDED(item.As(&both)) && SUCCEEDED(both->GetParentAndItem(nullptr, &parent, &child)) && parent && child) {
                    PCUITEMID_CHILD one = child;
                    parent->GetUIObjectOf(window_, 1, &one, __uuidof(IDropTarget), nullptr, reinterpret_cast<void**>(shell_.GetAddressOf()));
                } else {
                    item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&shell_));
                }
                CoTaskMemFree(child);
            }
            const std::vector<std::wstring> paths = Paths(data_.Get());
            isThere_ = !paths.empty() && std::all_of(paths.begin(), paths.end(), [&path](const std::wstring& one) {
                const size_t end = one.find_last_of(L'\\');
                return _wcsicmp(one.substr(0, end + (end == 2)).c_str(), path.c_str()) == 0;
            });
            if (!shell_ || FAILED(shell_->DragEnter(data_.Get(), keys, at, effect))) shell_.Reset(), *effect = DROPEFFECT_NONE;
        } else {
            shell_->DragOver(keys, at, effect);
        }
        if (isThere_ && !(keys & MK_CONTROL)) *effect = DROPEFFECT_NONE;  // it is in there already
        return S_OK;
    }

    void LetGoOfShell() {
        if (shell_) shell_->DragLeave();
        shell_.Reset();
    }

    // What Windows writes beside the picture that is dragged. Taken back before a directory writes something else there.
    void Describe(bool on) {
        if (!data_ || on == described_) return;
        described_ = on;
        const HGLOBAL memory = GlobalAlloc(GHND, sizeof(DROPDESCRIPTION));
        auto* const text = memory ? static_cast<DROPDESCRIPTION*>(GlobalLock(memory)) : nullptr;
        if (!text) return static_cast<void>(GlobalFree(memory));
        text->type = on ? DROPIMAGE_LINK : DROPIMAGE_INVALID;
        if (on) wcsncpy_s(text->szMessage, Say(L"Add"), _TRUNCATE);
        GlobalUnlock(memory);
        FORMATETC format = {Format(CFSTR_DROPDESCRIPTION), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium = {TYMED_HGLOBAL};
        medium.hGlobal = memory;
        if (FAILED(data_->SetData(&format, &medium, TRUE))) GlobalFree(memory);
    }

    // The drag is over. The panel may take the keyboard now, if it was this program's turn to.
    void Finish(bool here) {
        asks_ = false;
        if (finished_) return;
        finished_ = true;
        DWORD explorer = 0;
        GetWindowThreadProcessId(request_.panel, &explorer);
        AllowSetForegroundWindow(explorer);
        Hide();
        Tell(here ? kDragDropped : kDragOver);
        done_ = true;
        if (!here) PostQuitMessage(0);
    }

    // What was dropped has become items, or files. The panel hears of it once it is so.
    void Work() {
        if (!result_.token || working_) return;
        if (result_.on == DropOn::Directory) {
            working_ = true;
            if (files_ && shell_) {
                DoNotWait(files_.Get());
                DWORD effect = allowed_;
                if (SUCCEEDED(shell_->DragEnter(files_.Get(), keys_, at_, &effect))) {
                    effect = allowed_;
                    shell_->Drop(files_.Get(), keys_ & ~(MK_LBUTTON | MK_RBUTTON), at_, &effect);  // with the right button it asks what to do
                }
                shell_.Reset();
                if (asks_) Finish(true);
            }
            for (const std::wstring& path : coming_)
                if (list::There(path) && !result_.count++)
                    wcsncpy_s(result_.name, list::ShownName(path, path.substr(path.find_last_of(L'\\') + 1)).c_str(), _TRUNCATE);
        } else {
            working_ = true;
            change::Request made = {L"add", L"", into_.text, into_.index};
            for (const Thing& thing : things_) made.add.push_back({thing.name, thing.target, Picture(request_.data, thing.target)});
            if (!made.add.empty() && change::Make(request_.data, made)) {
                result_.count = static_cast<int>(made.add.size());
                wcsncpy_s(result_.name, made.add[0].name.c_str(), _TRUNCATE);
            }
        }
        Log(L"drop: %d of %zu are there", result_.count, result_.on == DropOn::Directory ? coming_.size() : things_.size());
        COPYDATASTRUCT data = {kDropped, sizeof(result_), &result_};
        DWORD_PTR taken = 0;
        SendMessageTimeoutW(request_.panel, WM_COPYDATA, reinterpret_cast<WPARAM>(window_), reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 3000, &taken);
        result_ = {};
        PostQuitMessage(0);
    }

    const Request& request_;
    HWND window_ = nullptr, onPin_ = nullptr;  // on the panel, and on the button of its folder
    Pins pins_;
    std::wstring pin_;  // under the pointer
    RECT button_ = {};  // of the folder that was asked for last, or may be
    HWND bar_ = nullptr;
    bool perhaps_ = false;
    int covered_ = 0;  // times in a row that the panel was found above window_
    ULONGLONG coveredSince_ = 0;
    ULONGLONG restsSince_ = 0, letGo_ = 0;
    bool asked_ = false;
    ComPtr<IDropTargetHelper> picture_;
    ComPtr<IDataObject> data_;  // while it is over the panel
    bool offers_ = false, described_ = false;
    DropOn on_ = DropOn::Nothing;
    ComPtr<IDropTarget> shell_;  // the directory's own
    LRESULT which_ = -1;
    bool isThere_ = false;
    DropInto into_ = {};
    bool done_ = false, working_ = false;
    Dropped result_ = {};
    std::vector<Thing> things_;
    std::vector<std::wstring> coming_;  // files that were not in the directory before
    ComPtr<IDataObject> files_;         // to be copied or moved there, and how
    DWORD allowed_ = 0, keys_ = 0, dragKeys_ = 0;
    bool asks_ = false, finished_ = false;
    POINTL at_ = {};
};

}  // namespace

std::vector<Thing> Read(IDataObject* data) {
    std::vector<Thing> things;
    ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (SUCCEEDED(SHCreateShellItemArrayFromDataObject(data, IID_PPV_ARGS(&items))) && SUCCEEDED(items->GetCount(&count)))
        for (DWORD i = 0; i < count && things.size() < kMostThings; ++i) {
            ComPtr<IShellItem> item;
            Thing thing;
            if (SUCCEEDED(items->GetItemAt(i, &item)) && ThingOf(item.Get(), thing) && thing.target.size() < kLongestTarget) things.push_back(std::move(thing));
        }
    if (things.empty())
        if (const std::wstring address = Address(data); !address.empty()) things.push_back({TitleOf(data, address), address});
    return things;
}

std::wstring Picture(const std::wstring& data, const std::wstring& target) {
    ComPtr<IWICImagingFactory> wic;
    GUID id = {};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || FAILED(CoCreateGuid(&id))) return L"";
    wchar_t name[48];
    swprintf_s(name, L"%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x.png", id.Data1, id.Data2, id.Data3, id.Data4[0], id.Data4[1], id.Data4[2],
               id.Data4[3], id.Data4[4], id.Data4[5], id.Data4[6], id.Data4[7]);
    CreateDirectoryW((data + L"\\icons").c_str(), nullptr);
    const std::wstring to = data + L"\\icons\\" + name;
    const bool shortcut = target.size() > 4 && _wcsicmp(target.c_str() + target.size() - 4, L".lnk") == 0;
    const bool made = target.find(L"://") != std::wstring::npos ? OfBrowser(wic.Get(), to)
                      : (shortcut ? OfShortcut(wic.Get(), target, to) : OfApp(wic.Get(), target, to) || Extract(wic.Get(), target, 0, to)) ||
                            list::SavePicture(wic.Get(), target, 96, true, to);
    return made ? name : L"";
}

void Take(const Request& request) {
    const ComPtr<Taker> taker = Make<Taker>(request);
    if (taker) taker->Run();
}

}  // namespace tbf::drop
