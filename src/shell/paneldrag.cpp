// What is dragged in from outside, from File Explorer, the desktop, the Start menu or a browser, and a panel that is kept
// open. Nothing of what is dragged is looked at here: TbfOpen.exe is there for as long as the drag lasts, is what it is
// dropped on, and says where the pointer is (open\drop.h).
#include <algorithm>
#include <cmath>

#include "../common/drag.h"
#include "../common/run.h"
#include "../common/words.h"
#include "launch.h"
#include "log.h"
#include "panelwindow.h"

using tbf::words::Say;

namespace tbf::panel {
namespace {

constexpr UINT kDragMs = 40, kOnTheWayMs = 100;
#ifdef TBF_TEST
constexpr ULONGLONG kRestMs = 60;        // so that it can be done each time
#else
constexpr ULONGLONG kRestMs = 650;       // on a folder in the panel, and it opens
#endif
constexpr ULONGLONG kAwayMs = 2000;      // a panel that was opened for the drag, once the pointer has gone elsewhere
constexpr ULONGLONG kComeMs = 6000;      // for TbfOpen.exe to say that it is there

HWND g_told;  // the panel, on whose thread it is told

void CALLBACK Captured(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD) {
    if (g_told && drag::Drags(window)) PostMessageW(g_told, kDragBegan, reinterpret_cast<WPARAM>(window), 0);
}

}  // namespace

void Panel::Listen(bool on) {
    if (on && !dragHook_) {
        g_told = window_;
        dragHook_ = SetWinEventHook(EVENT_SYSTEM_CAPTURESTART, EVENT_SYSTEM_CAPTURESTART, nullptr, Captured, 0, 0, WINEVENT_OUTOFCONTEXT);
    } else if (!on && dragHook_) {
        UnhookWinEvent(dragHook_);
        dragHook_ = nullptr;
        g_told = nullptr;
    }
}

// While something is dragged, until the pointer comes to a taskbar, or for a panel that is kept open at once. Most drags are
// over without that, and start nothing.
void Panel::LookForDrag() {
    if (outside_.token) return;
    if (dragSpent_ || draggingOut_ || g_faults >= kMostFaults || !drag::UnderWay(dragger_)) {
        KillTimer(window_, kDragTimer);
        return;
    }
    POINT cursor = {};
    GetCursorPos(&cursor);
    if (!(open_ && kept_) && !drag::TaskbarAt(cursor)) {
        SetTimer(window_, kDragTimer, kOnTheWayMs, nullptr);
        return;
    }
    if (!++dragToken_) ++dragToken_;
    outside_ = {};
    outside_.token = dragToken_;
    outside_.asked = GetTickCount64();
    launch::Request request;
    request.verb = launch::Verb::Drop;
    request.command = {run::kDrop, options_.dataDirectory, std::to_wstring(reinterpret_cast<INT_PTR>(window_)), std::to_wstring(dragToken_),
                       std::to_wstring(reinterpret_cast<INT_PTR>(dragger_))};
    launch::Post(std::move(request));
    SetTimer(window_, kDragTimer, kDragMs, nullptr);
    Log(L"panel: something is being dragged");
}

void Panel::DragOn() {
    if (!outside_.token) return LookForDrag();
    const ULONGLONG now = GetTickCount64();
    // It says itself when it is over. Should it have ended without a word, or never have come:
    if (outside_.helper ? !IsWindow(outside_.helper) : now - outside_.asked > kComeMs) return EndOutside(false);
    if (!open_) return;
    if (outside_.over) {
        if (!outside_.pin && GoOn(outside_.at, outside_.edge)) Aim(outside_.at);
        const Page& page = Current();
        const int into = outside_.landing.into;
        const int resting = outside_.back ? kOnBack : into >= 0 && into < ItemCount() && page.folder->items[into].isFolder ? into : kNothing;
        if (resting != outside_.resting || held_) {
            outside_.resting = resting;
            outside_.since = now;
        } else if (resting != kNothing && now - outside_.since > kRestMs) {
            outside_.resting = kNothing;
            outside_.landing = {};
            outside_.back = false;
            outside_.wide = (std::max)(outside_.wide, page.layout.width);
            outside_.tall = (std::max)(outside_.tall, page.layout.bodyHeight);
            if (resting == kOnBack) Back(false);
            else Step(resting, false);
            if (open_) Aim(outside_.at);
        }
        outside_.away = 0;
        return;
    }
    outside_.resting = kNothing;
    if (!outside_.opened || kept_) return;
    // The way there from the pin leads over the taskbar, and past the Start menu if that is there.
    POINT cursor = {};
    GetCursorPos(&cursor);
    if (drag::TaskbarAt(cursor)) {
        outside_.away = 0;
    } else if (!outside_.away) {
        outside_.away = now;
    } else if (now - outside_.away > kAwayMs) {
        Close(L"the drag went elsewhere");
    }
}

// From TbfOpen.exe: that it is there, or that the pointer has rested on a folder's pin.
LRESULT Panel::TakeDrag(const COPYDATASTRUCT& data) {
    if (data.cbData != sizeof(DragRequest) || !data.lpData || g_faults >= kMostFaults) return 0;
    const DragRequest& asked = *static_cast<const DragRequest*>(data.lpData);
    wchar_t name[64] = {};
#ifdef TBF_TEST
    if (!outside_.token && GetClassNameW(asked.window, name, ARRAYSIZE(name)) && wcscmp(name, kDropClass) == 0 &&
        GetEnvironmentVariableW(L"TBF_TEST_DRAG", nullptr, 0)) {
        outside_.token = dragToken_ = asked.token;
        SetTimer(window_, kDragTimer, kDragMs, nullptr);
    }
#endif
    if (!asked.token || asked.token != outside_.token || !GetClassNameW(asked.window, name, ARRAYSIZE(name)) || wcscmp(name, kDropClass) != 0)
        return 0;
    outside_.helper = asked.window;
    if (!asked.appId[0]) return TellPlace(), 1;
    Opening opening;
    opening.dragged = true;
    opening.anchorX = asked.anchorX;
    opening.anchorY = asked.anchorY;
    opening.avoid = asked.avoid;
    memcpy(opening.appId, asked.appId, sizeof(opening.appId));
    opening.appId[ARRAYSIZE(opening.appId) - 1] = L'\0';
    wanted_ = opening;
    PostMessageW(window_, kToggleMessage, 1, 0);  // answered first
    return 1;
}

void Panel::OpenForDrag(const Opening& request) {
    if (!outside_.token) return;  // let go meanwhile
    if (open_ && appId_ == request.appId) return TellPlace();
    KillTimer(window_, kOpenTimer);
    waitingToOpen_ = false;
    ignoreUntil_ = 0;
    const bool was = open_ && kept_;
    Open(request);
    presses_ = 0;
    outside_.over = false;
    outside_.opened = open_ && !was;
    TellPlace();
}

// The body alone: beside it, and on the callout, there is nothing to drop on.
void Panel::TellPlace() {
    if (!outside_.helper) return;
    WPARAM from = 0;
    LPARAM to = 0;
    if (open_ && !pages_.empty()) {
        const Bubble body = BubbleOf(Current());
        const auto pack = [this](float x, float y) {
            return static_cast<ULONGLONG>(static_cast<DWORD>(bounds_.top + std::lround(y))) << 32 | static_cast<DWORD>(bounds_.left + std::lround(x));
        };
        from = static_cast<WPARAM>(pack(body.left, body.top));
        to = static_cast<LPARAM>(pack(body.right, body.bottom));
    }
    PostMessageW(outside_.helper, kDropPlace, from, to);
}

bool Panel::Behind(const Page& page) const {
    RECT at = page.place, both;
    OffsetRect(&at, bounds_.left, bounds_.top);
    InflateRect(&at, -std::lround(around_.left * scale_), 0);  // its shadow may be
    return IntersectRect(&both, &at, &avoid_) != FALSE;
}

LRESULT Panel::DragAt(DWORD token, LPARAM where) {
    if (!token || token != outside_.token) return 0;
    if (where == kDragOver || where == kDragDropped) return EndOutside(where == kDragDropped), 1;
    if (!open_) return 0;
    if (where == kDragAway || where == kDragAsking) {
        // While it asks what to do with it, the pointer is on that menu, and the panel is there until it has been answered.
        if (where == kDragAsking) outside_.opened = false;
        outside_.over = false;
        outside_.on = DropOn::Nothing;
        outside_.landing = {};
        outside_.back = false;
        Repaint();
        return 0;
    }
    if (!outside_.over) {
        HideLayers();
        EndNotice();
        Current().hover = Current().selected = kNothing;
        over_ = Part::None;
        outside_.over = true;
        outside_.edge = 0;
        Repaint();
    }
    const POINTS at = MAKEPOINTS(where);
    outside_.at = PagePoint(MAKELPARAM(at.x - bounds_.left, at.y - bounds_.top));
    const Bubble body = BubbleOf(Current());
    outside_.pin = !Box{body.left, body.top, body.right, body.bottom}.Has(static_cast<float>(at.x - bounds_.left), static_cast<float>(at.y - bounds_.top));
    Aim(outside_.at);
    return static_cast<LRESULT>(outside_.on) | static_cast<LRESULT>(outside_.serial & 0xFFFFFF) << 8;
}

// Into a folder of the configuration as an item, in front of the one it is held at, or at the end; into a directory as
// itself. A folder under the pointer takes it in, as the way back does for the one above.
void Panel::Aim(POINTF point) {
    const Page& page = Current();
    const std::vector<Item>& items = page.folder->items;
    const auto was = outside_;
    outside_.on = DropOn::Nothing;
    outside_.landing = {};
    outside_.folder = {};
    outside_.directory.clear();
    outside_.index = -1;
    outside_.back = !outside_.pin && page.kind == Kind::Folder && pages_.size() > 1 && BackBox().Has(point.x, point.y);
    const auto to = [this](const Page& there) {
        if (there.own) outside_.directory = there.own->live;
        else if (Editable(there)) outside_.folder = there.at;
    };
    if (outside_.back) {
        const Page& parent = pages_[pages_.size() - 2];
        if (parent.kind == Kind::Folder) to(parent);
    } else if (page.kind == Kind::Folder) {
        // The last of a directory's is the way to all of it, not a folder in it.
        const int count = ItemCount(), folders = page.own ? count - 1 : count;
        if (!outside_.pin) outside_.landing = LandingAt(page.layout, point.x, point.y, page.scroll, kNothing, [&](int i) { return i < folders && items[i].isFolder; });
        const int into = outside_.landing.into;
        if (page.own) outside_.landing.before = -1;  // they have an order of their own
        else if (into < 0 && outside_.landing.before < 0 && count) outside_.landing.before = count;
        if (into < 0) {
            to(page);
            outside_.index = outside_.landing.before;
        } else if (!items[into].live.empty()) {
            outside_.directory = items[into].live;
        } else if (Editable(page)) {
            outside_.folder = page.at.Child(into);
        }
    }
    outside_.on = !outside_.directory.empty() ? DropOn::Directory : outside_.folder.Any() ? DropOn::Folder : DropOn::Nothing;
    if (outside_.directory != was.directory) ++outside_.serial;
    if (outside_.on != was.on || outside_.back != was.back || !(outside_.landing == was.landing)) Repaint();
}

std::wstring Panel::AimName() {
    if (outside_.back) return pages_[pages_.size() - 2].folder->name;
    const int into = outside_.landing.into;
    return into >= 0 && into < ItemCount() ? Current().folder->items[into].name : Current().folder->name;
}

// TbfOpen.exe is waiting for the answer to its question meanwhile, and takes this before that.
LRESULT Panel::TellWhere(DWORD token) {
    if (!open_ || !token || token != outside_.token || outside_.on == DropOn::Nothing || !config_) return 0;
    const std::wstring text = outside_.on == DropOn::Directory ? outside_.directory : edit::Text(*config_, outside_.folder);
    DropInto into = {outside_.on, outside_.index};
    if (text.empty() || text.size() >= ARRAYSIZE(into.text)) return 0;
    wcscpy_s(into.text, text.c_str());
    added_ = {outside_.folder, outside_.index, 0, AimName(), false};
    COPYDATASTRUCT data = {kDropInto, sizeof(into), &into};
    DWORD_PTR taken = 0;
    return SendMessageTimeoutW(outside_.helper, WM_COPYDATA, reinterpret_cast<WPARAM>(window_), reinterpret_cast<LPARAM>(&data),
                               SMTO_ABORTIFHUNG | SMTO_BLOCK, 500, &taken) &&
           taken;
}

// Let go: here, or somewhere else.
void Panel::EndOutside(bool dropped) {
    const bool leave = outside_.opened && !dropped && open_ && !kept_;
    const bool over = outside_.over, larger = outside_.wide > 0;
    outside_ = {};
    dragSpent_ = true;
    KillTimer(window_, kDragTimer);
    presses_ = 0;
    if (leave) return Close(L"what was dragged went elsewhere");
    if (!open_) return;
    if (larger && !dropped) Changed(Shape());  // what has been dropped changes it anyway
    else if (over) Repaint();
    if (dropped) droppedAt_ = GetTickCount64(), refocused_ = 0;
    // So that the next press elsewhere closes it, and Esc. Where it cannot be had, the watch timer sees to that.
    if (dropped && options_.takeFocus && GetForegroundWindow() != window_) SetForegroundWindow(window_);
}

// It is in the file, or in the directory. The panel may have been closed meanwhile.
LRESULT Panel::TakeDropped(const COPYDATASTRUCT& data) {
    if (data.cbData != sizeof(Dropped) || !data.lpData) return 0;
    const Dropped& what = *static_cast<const Dropped*>(data.lpData);
    if (!what.token || what.token != dragToken_) return 0;
    const std::wstring name(what.name, wcsnlen(what.name, ARRAYSIZE(what.name)));
#ifdef TBF_TEST
    if (g_leakOnPurpose == 21) CoTaskMemAlloc(64);
#endif
    Log(L"panel: %d dropped here", what.count);
    const bool folder = what.on == DropOn::Folder, any = what.count > 0;
    if (folder && any) edited_ = true;
    if (!open_ || pages_.empty()) {
        if (folder && any) {
            edited_ = false;
            launch::Post({options_.moduleDirectory + L"\\TbfSettings.exe", L"--after-edit", L"", launch::Verb::Open});
        }
        return 1;
    }
    const Bubble before = Shape();
    EndNotice();
    if (folder) {
        Reread();
        if (!open_) return 1;
        const Item* const into = config_ ? edit::At(*config_, added_.folder) : nullptr;
        const int count = into ? static_cast<int>(into->items.size()) : 0;
        if (added_.index < 0 || added_.index > count - what.count) added_.index = count - what.count;
        added_.count = what.count;
        added_.any = any && into && added_.index >= 0;
        removed_.any = false;
        if (added_.any && Editable(Current()) && Current().at == added_.folder) Current().selected = added_.index;
        Notice(!any ? Say(L"It could not be put in") : what.count == 1 ? Say(L"Added \x201C{0}\x201D", {name})
                                                                       : words::Count(L"Added {0} item|Added {0} items", what.count),
               added_.any ? Say(L"Undo") : nullptr);
    } else {
        if (any)
            Notice(what.count == 1 ? Say(L"\x201C{0}\x201D is in {1} now", {name, added_.name}) : Say(L"All of it is in {0} now", {added_.name}), nullptr);
        if (Current().own) AskForFiles(Current());
    }
    Changed(before);
    if (added_.any && Current().selected >= 0) Select(Current().selected);  // brought into view
    if (!notice_.empty()) reader_.Say(notice_);
    return 1;
}

void Panel::TakeOut() {
    if (!open_ || !added_.any || !config_) return;
    const Bubble before = Shape();
    edit::Change change = {edit::Change::Kind::TakeOut};
    change.item = added_.folder.Child(added_.index);
    change.index = added_.count;
    edit::Address landed;
    EndNotice();
    const bool done = Commit(change, landed);
    added_.any = false;
    if (!done) return Repaint();
    Current().selected = Current().hover = kNothing;
    Changed(before);
    Log(L"panel: took out again what was dropped");
    reader_.Say(Say(L"Taken out again"));
}

// ---- kept open -------------------------------------------------------------------------------------

void Panel::Leave(const wchar_t* reason) {
    if (!kept_) return Close(reason);
    if (!open_) return;
    HideLayers();
    DropList();
    if (Current().kind == Kind::Question) return Back(false);
    Repaint();
}

// The pages stay in the folders they show, as far as those are still there: another program, or a drop, may have changed
// what is in them.
bool Panel::Reread() {
    const std::shared_ptr<const Config> now = store_.Load(options_.dataDirectory);
    if (!now || now == config_ || !config_) return false;
    const std::shared_ptr<const Config> before = config_;  // what the pages point into until then
    const Folder* const root = now->Find(appId_.c_str());
    size_t good = 0;
    for (; good < pages_.size(); ++good) {
        Page& page = pages_[good];
        if (page.kind != Kind::Folder) break;
        if (!page.at.Any()) {
            if (!page.own) break;  // of a folder that was not there
            continue;
        }
        if (root) page.at.root = static_cast<int>(root - now->folders.data());
        const Item* const folder = root ? edit::At(*now, page.at) : nullptr;
        if (!folder || !folder->isFolder || folder->live != (page.own ? page.own->live : std::wstring()) ||
            (good && folder->name != page.folder->name))
            break;
        if (!page.own) page.folder = folder;
    }
    if (!good) {
        Close(L"the folder has changed");
        return false;
    }
    pages_.erase(pages_.begin() + static_cast<ptrdiff_t>(good), pages_.end());
    config_ = now;
    for (Page& page : pages_) {
        page.hover = kNothing;
        page.selected = (std::min)(page.selected, static_cast<int>(page.folder->items.size()) - 1);
    }
    if (removed_.any) removed_.any = false, EndNotice();
    icons_.TryAgain();
    return true;
}

void Panel::Freshen() {
    const ULONGLONG now = GetTickCount64();
    // What was changed here a moment ago may not be in the file yet.
    if (now - freshAt_ < 1500 || now - changedAt_ < 4000 || renaming_ >= 0 || lift_.item >= 0 || Current().kind != Kind::Folder) return;
    freshAt_ = now;
    const Bubble before = Shape();
    if (Reread()) Changed(before);
    if (open_ && Current().own) AskForFiles(Current());
}

}  // namespace tbf::panel
