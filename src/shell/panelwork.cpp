// What can be done in the panel besides opening one thing: looking for something in a folder, opening
// everything in one, changing the folders, and showing what is in a directory.
#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "../common/run.h"
#include "../common/words.h"
#include "dragout.h"
#include "launch.h"
#include "log.h"
#include "panelwindow.h"
#include "search.h"

using tbf::words::Say;

namespace tbf::panel {
namespace {

constexpr size_t kLongestSearch = 60, kLongestName = 120;

std::wstring Trimmed(const std::wstring& text) {
    const size_t from = text.find_first_not_of(L' ');
    return from == std::wstring::npos ? L"" : text.substr(from, text.find_last_not_of(L' ') - from + 1);
}

std::wstring Pasted(HWND window) {
    std::wstring text;
    if (!OpenClipboard(window)) return text;
    if (const HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* const from = static_cast<const wchar_t*>(GlobalLock(data))) {
            const size_t most = GlobalSize(data) / sizeof(wchar_t);
            for (size_t i = 0; i < most && from[i] && from[i] != L'\r' && from[i] != L'\n' && text.size() < 1000; ++i)
                if (from[i] >= L' ') text += from[i];
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return text;
}

}  // namespace

// ---- typing ------------------------------------------------------------------------------------

// A letter, or what a control key sends as one. False if it means nothing here.
bool Panel::TypeInto(Typing& typing, wchar_t character, size_t most, HWND window) {
    constexpr wchar_t kSelectAll = 1, kErase = 8, kPaste = 22, kEraseWord = 127;
    if (character == kSelectAll) {
        typing.all = !typing.text.empty();
        typing.caret = typing.text.size();
        return true;
    }
    const std::wstring text = character == kPaste ? Pasted(window) : character >= L' ' && character != kEraseWord
                                                                         ? std::wstring(1, character)
                                                                         : std::wstring();
    if (text.empty() && character != kErase && character != kEraseWord) return character == kPaste;
    if (typing.all) {
        typing = Typing();
    } else if (text.empty() && typing.caret) {
        size_t from = typing.caret - 1;
        if (from && IS_LOW_SURROGATE(typing.text[from])) --from;
        while (character == kEraseWord && from && (typing.text[from] == L' ' || typing.text[from - 1] != L' ')) --from;
        typing.text.erase(from, typing.caret - from);
        typing.caret = from;
    }
    const std::wstring fits = text.substr(0, most > typing.text.size() ? most - typing.text.size() : 0);
    typing.text.insert(typing.caret, fits);
    typing.caret += fits.size();
    return true;
}

// The keys that move about in a line of text.
bool Panel::MoveIn(Typing& typing, WPARAM key) {
    if (key == VK_LEFT || key == VK_RIGHT) {
        const bool on = (key == VK_RIGHT) != WrittenRightToLeft(typing.text);
        if (typing.all) typing.caret = on ? typing.text.size() : 0;
        else if (on && typing.caret < typing.text.size()) typing.caret += IS_HIGH_SURROGATE(typing.text[typing.caret]) ? 2 : 1;
        else if (!on && typing.caret) typing.caret -= typing.caret > 1 && IS_LOW_SURROGATE(typing.text[typing.caret - 1]) ? 2 : 1;
    } else if (key == VK_HOME) {
        typing.caret = 0;
    } else if (key == VK_END) {
        typing.caret = typing.text.size();
    } else if (key == VK_DELETE) {
        if (typing.all) typing = Typing();
        else if (typing.caret < typing.text.size()) typing.text.erase(typing.caret, IS_HIGH_SURROGATE(typing.text[typing.caret]) ? 2 : 1);
    } else {
        return false;
    }
    typing.caret = (std::min)(typing.caret, typing.text.size());
    typing.all = false;
    return true;
}

void Panel::Character(wchar_t character) {
    if (!open_ || Current().kind == Kind::Question) return;
    if (character == 8 && erased_) return;
    if (renaming_ >= 0) {
        if (TypeInto(name_, character, kLongestName, window_)) Repaint();
        return;
    }
    if (Current().kind != Kind::Results) {
        if (character > L' ' && character != 127) StartSearch(character);
        return;
    }
    if (character == 8 && search_.text.empty()) return EndSearch();
    if (TypeInto(search_, character, kLongestSearch, window_)) Look();
}

// ---- looking for something ------------------------------------------------------------------------

void Panel::StartSearch(wchar_t first) {
    if (!open_ || !config_ || Current().kind != Kind::Folder) return;
    StopSlide();
    EndDrag();
    EndNotice();
    Page page;
    page.kind = Kind::Results;
    page.own = std::make_shared<Item>();
    page.own->isFolder = true;
    page.own->name = Say(L"Search");
    page.folder = page.own.get();
    if (const Item* const files = Current().own.get()) {  // a live folder: what is on the disk, not in the configuration
        page.own->live = files->live;
        page.own->byName = files->byName;
        page.own->most = files->most;
        page.own->size = files->size;  // for the directories among them; what is found is shown as ever
        page.own->fill = files->fill;
    } else {
        page.within = Current().at;
    }
    page.place = Current().place;
    page.layout = Current().layout;
    page.callout = Current().callout;
    Current().hover = kNothing;
    pages_.push_back(std::move(page));
    over_ = Part::None;
    search_ = Typing();
    if (first) TypeInto(search_, first, kLongestSearch, window_);
    Log(L"panel: looking for something");
    Look();
    if (!Current().within.Any()) {  // the reading of the directory can begin, whatever else is typed
        KillTimer(window_, kFindTimer);
        AskForFound(Current());
    }
}

void Panel::FillResults(Page& page) {
    page.known = live::Known::Listed;
    if (page.within.Any()) {
        page.found = search::Find(*config_, search_.text, page.within, kMostFound);
        page.own->items.clear();
    } else {
        FillFound(page);
    }
    for (const edit::Address& at : page.found) {
        const Item& item = *edit::At(*config_, at);
        Item shown;  // without what is inside, which can be a great deal
        shown.isFolder = item.isFolder;
        shown.name = item.name;
        shown.target = item.target;
        shown.args = item.args;
        shown.workingDir = item.workingDir;
        shown.icon = item.icon;
        shown.runAsAdmin = item.runAsAdmin;
        shown.live = item.live;
        if (item.icon.empty())  // its picture is then drawn from the first few
            for (size_t i = 0; i < item.items.size() && i < 4; ++i) shown.items.push_back(item.items[i]);
        shown.note = edit::Way(*config_, at, mirrored_ ? L" \x2039 " : L" \x203A ", page.within);
        page.own->items.push_back(std::move(shown));
    }
    ++generation_;
    reader_.Renew();
    page.selected = page.own->items.empty() ? kNothing : 0;
    page.hover = kNothing;
    page.scroll = 0;
}

// Among the files of a live folder. TbfOpen.exe looks through all there are in the directory and in those
// inside it, and says what it finds. Until it has, what is known here already is gone through: the files
// that were found so far, and those the folder shows.
void Panel::FillFound(Page& page) {
    KillTimer(window_, kFindTimer);
    const std::wstring typed = Trimmed(search_.text);
    const std::vector<Item> before = std::move(page.own->items);
    page.own->items.clear();
    if (page.own->live.empty()) return;
    SetTimer(window_, kFindTimer, kFindAfterMs, nullptr);
    if (typed.empty()) return;
    page.known = live::ReadFound(options_.dataDirectory, *page.own, typed);
    if (page.known != live::Known::Nothing) return;  // as on the way back from a directory that was found
    std::vector<std::pair<int, const Item*>> fits;
    const auto look = [&](const std::vector<Item>& items) {
        for (const Item& item : items) {
            const int fit = search::Fit(item.name, typed);
            const bool there = std::any_of(fits.begin(), fits.end(), [&item](const auto& other) {
                return other.second->target == item.target && other.second->live == item.live;
            });
            if (fit >= 0 && !there) fits.push_back({fit, &item});
        }
    };
    look(before);
    std::vector<Item> shown;
    if (const Item* const folder = pages_[pages_.size() - 2].own.get()) shown = folder->items;
    if (!shown.empty()) shown.pop_back();  // what opens the whole of it
    look(shown);
    std::stable_sort(fits.begin(), fits.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [fit, item] : fits)
        if (page.own->items.size() < kMostFound) page.own->items.push_back(*item);
}

// Tells the TbfOpen.exe that is looking what is typed now, or starts one.
void Panel::AskForFound(Page& page) {
    if (page.kind != Kind::Results || page.within.Any() || page.own->live.empty()) return;
    const std::wstring typed = Trimmed(search_.text);
    if (page.look && page.finder) {
        COPYDATASTRUCT data = {kFindRequest, static_cast<DWORD>(typed.size() * sizeof(wchar_t)), const_cast<wchar_t*>(typed.c_str())};
        DWORD_PTR taken = 0;
        if (SendMessageTimeoutW(page.finder, WM_COPYDATA, reinterpret_cast<WPARAM>(window_), reinterpret_cast<LPARAM>(&data),
                                SMTO_ABORTIFHUNG | SMTO_BLOCK, 200, &taken) && taken)
            return;
    }
    // One that has only just been started is told once it says that it is there.
    if (page.look && !page.finder && GetTickCount64() - page.askedAt < kFindWaitMs) return;
    page.finder = nullptr;
    page.askedAt = GetTickCount64();
    page.look = ++lookToken_;
    launch::Request request;
    request.verb = launch::Verb::List;
    request.command = {run::kFind,
                       options_.dataDirectory,
                       std::to_wstring(reinterpret_cast<INT_PTR>(window_)),
                       std::to_wstring(page.look),
                       page.own->live,
                       std::to_wstring(kMostFound),
                       typed,
                       std::to_wstring(std::lround(metrics::kLiveIcon * scale_)),
                       words::Language()};
    launch::Post(std::move(request));
}

void Panel::Look() {
    const Bubble before = Shape();
    HideLayers();
    DropList();
    FillResults(Current());
    Lay(Current());
    Mark(Current());
    Reshape(before);
    Attend();
}

void Panel::EndSearch() {
    if (open_ && Current().kind == Kind::Results) Back(true);
}

// ---- everything in a folder at once ----------------------------------------------------------------

// What shows a directory that is opened from here: its name, which is empty for File Explorer, or nothing if that is up to
// Windows.
const wchar_t* Panel::Manager() const {
    if (docked_) return L"RustyFiles";
    return !config_ || config_->settings.fileManager.program.empty() ? nullptr : config_->settings.fileManager.name.c_str();
}

int Panel::Startable(const Item& folder) {
    return static_cast<int>(std::count_if(folder.items.begin(), folder.items.end(),
                                          [](const Item& item) { return !item.isFolder && !item.target.empty(); }));
}

std::wstring Panel::Question() const {
    return words::Count(L"Open the one item in it?|Open all {0} items in it?", Startable(*pages_.back().folder));
}

void Panel::OpenAll(const edit::Address& at, int index) {
    if (!open_ || !config_ || Current().kind == Kind::Question) return;
    const Item* const folder = edit::At(*config_, at);
    if (!folder || !folder->isFolder || !folder->live.empty() || !Startable(*folder)) return;
    if (folder->unasked) return StartAll(at);
    StopSlide();
    EndDrag();
    EndNotice();
    DropList();
    HideLayers();
    const Bubble before = Shape();
    const POINT centre = index >= 0 ? MiddleOf(Current(), index)
                                    : ClientPoint(Current(), Current().layout.width / 2, metrics::kHeader / 2);
    Current().hover = kNothing;
    Page page;
    page.kind = Kind::Question;
    page.folder = folder;
    page.at = at;
    page.openedFrom = index;
    Lay(page);
    pages_.push_back(std::move(page));
    ++generation_;
    reader_.Renew();
    over_ = Part::None;
    ticked_ = false;
    focus_ = Part::Open;
    Place(Current());
    Log(L"panel: asking before opening everything in a folder");
    Transition(before, centre, true);
    Attend();
}

void Panel::StartAll(const edit::Address& at) {
    Log(L"panel: opening everything in a folder");
    AllowSetForegroundWindow(ASFW_ANY);  // while we still have the foreground to give
    launch::Request request;
    request.verb = launch::Verb::OpenAll;
    request.command = {run::kOpenAll, options_.dataDirectory, edit::Text(*config_, at)};
    request.docked = docked_;
    launch::Post(std::move(request));
    Leave(L"everything in it opened");
}

// One of the buttons, by the pointer, the keyboard or a screen reader.
void Panel::Press(Part part) {
    if (!open_) return;
    switch (part) {
        case Part::Back:
        case Part::Cancel: return Back(false);
        case Part::Search: return StartSearch(0);
        case Part::Settings: return Edit(kNothing);
        case Part::Action: return Undo();
        case Part::Keep:
            kept_ = !kept_;
            Log(L"panel: %s", kept_ ? L"stays open" : L"no longer stays open");
            Repaint();
            Attend();
            return;
        case Part::Check:
            ticked_ = !ticked_;
            Repaint();
            return;
        case Part::Open: {
            const edit::Address at = Current().at;
            edit::Address landed;
            edit::Change change = {edit::Change::Kind::Unask};
            change.item = at;
            if (ticked_) Commit(change, landed);
            return StartAll(at);
        }
        default: return;
    }
}

Part Panel::PartAt(POINTF point) {
    const Page& page = Current();
    if (page.kind == Kind::Results) return Part::None;
    if (page.kind == Kind::Folder && pages_.size() > 1 && BackBox().Has(point.x, point.y)) return Part::Back;
    if (page.kind == Kind::Question) {
        const Asking ask = AskingFor();
        if (ask.check.Has(point.x, point.y)) return Part::Check;
        if (ask.open.Has(point.x, point.y)) return Part::Open;
        return ask.cancel.Has(point.x, point.y) ? Part::Cancel : Part::None;
    }
    if (noticeAction_) return painter_.ActionButton(noticeAction_, page.layout).Has(point.x, point.y) ? Part::Action : Part::None;
    if (!notice_.empty()) return Part::None;
    if (Painter::KeepButton(page.layout).Has(point.x, point.y)) return Part::Keep;
    if (Painter::SettingsButton(page.layout).Has(point.x, point.y)) return Part::Settings;
    return Painter::SearchButton(page.layout).Has(point.x, point.y) ? Part::Search : Part::None;
}

// ---- changing the folders ------------------------------------------------------------------------

bool Panel::Editable(const Page& page) const {
    return page.kind == Kind::Folder && page.at.Any() && !page.own && config_;
}

// Made here, in what is shown, and by TbfOpen.exe in the file.
bool Panel::Commit(edit::Change change, edit::Address& landed) {
    Item item;
    if (change.kind == edit::Change::Kind::PutBack) item = removed_.item;
    const std::wstring what = edit::Text(*config_, change.item), where = edit::Text(*config_, change.folder);
    const std::shared_ptr<const Config> edited = edit::Apply(*config_, change, item, landed);
    if (!edited) return false;
    if (change.kind == edit::Change::Kind::Remove) removed_ = {std::move(item), change.item.Parent(), change.item.steps.back(), true};
    // What was dropped here may be in another place now, or have others among it.
    if (added_.any && change.kind != edit::Change::Kind::Rename && change.kind != edit::Change::Kind::Unask) {
        added_.any = false;
        EndNotice();
    }
    changedAt_ = GetTickCount64();
    config_ = edited;
    store_.Take(edited);
    for (Page& page : pages_)
        if (page.at.Any() && !page.own) page.folder = edit::At(*config_, page.at);
    launch::Request request;
    request.verb = launch::Verb::Edit;
    request.command = {run::kEdit, options_.dataDirectory, edit::kNames[static_cast<int>(change.kind)], what, where,
                       std::to_wstring(change.index), change.name};
    launch::Post(std::move(request));
    if (change.kind != edit::Change::Kind::Unask) edited_ = true;
#ifdef TBF_TEST
    if (g_leakOnPurpose == 13) CoTaskMemAlloc(64);
#endif
    return true;
}

void Panel::Changed(const Bubble& before) {
    ++generation_;
    reader_.Renew();
    HideLayers();
    Lay(Current());
    Mark(Current());
    Reshape(before);
}

void Panel::MoveTo(int item, const Landing& landing) {
    if (!open_ || !Editable(Current()) || item < 0 || item >= ItemCount()) return;
    const Bubble before = Shape();
    const edit::Address home = Current().at;
    edit::Change change = {edit::Change::Kind::Move};
    change.item = home.Child(item);
    change.folder = landing.into >= 0 ? home.Child(landing.into) : home;
    change.index = landing.into >= 0 ? -1 : landing.before;
    const std::wstring into = landing.into >= 0 ? Current().folder->items[landing.into].name : std::wstring();
    edit::Address landed;
    if ((landing.into < 0 && (landing.before < 0 || landing.before == item || landing.before == item + 1)) ||
        !Commit(change, landed))
        return Repaint();
    Page& page = Current();
    page.selected = landing.into >= 0 ? kNothing : landed.steps.back();
    Changed(before);
    Log(L"panel: moved an item");
    if (landing.into >= 0) reader_.Say(Say(L"Moved into {0}", {into}));
    else reader_.Say(Say(L"Moved to place {0} of {1}", {std::to_wstring(page.selected + 1), std::to_wstring(ItemCount())}));
}

void Panel::MoveBy(int by) {
    const int item = Current().selected, count = ItemCount();
    if (item < 0 || !Editable(Current())) return;
    const int to = std::clamp(item + by, 0, count - 1);
    if (to == item) return;
    Landing landing;
    landing.before = to > item ? to + 1 : to;
    MoveTo(item, landing);
    if (open_ && Current().selected >= 0) Select(Current().selected);  // kept in view
}

void Panel::StartRename(int item) {
    if (!open_ || !Editable(Current()) || item < 0 || item >= ItemCount()) return;
    EndNotice();
    HideLayers();
    DropList();
    Select(item);
    name_.text = Current().folder->items[item].name;
    name_.caret = name_.text.size();
    name_.all = true;
    renaming_ = item;
    Repaint();
}

void Panel::EndRename(bool keep) {
    if (renaming_ < 0) return;
    const int item = renaming_;
    renaming_ = kNothing;
    const std::wstring name = Trimmed(name_.text);
    if (!keep || name.empty() || item >= ItemCount() || name == Current().folder->items[item].name) return Repaint();
    const Bubble before = Shape();
    edit::Change change = {edit::Change::Kind::Rename};
    change.item = Current().at.Child(item);
    change.name = name;
    edit::Address landed;
    if (!Commit(change, landed)) return Repaint();
    Changed(before);
    Log(L"panel: renamed an item");
    reader_.Say(Say(L"Renamed to {0}", {name}));
}

void Panel::Remove(int item) {
    if (!open_ || !Editable(Current()) || item < 0 || item >= ItemCount()) return;
    const Bubble before = Shape();
    const std::wstring name = Current().folder->items[item].name;
    edit::Change change = {edit::Change::Kind::Remove};
    change.item = Current().at.Child(item);
    edit::Address landed;
    if (!Commit(change, landed)) return;
    Page& page = Current();
    page.hover = kNothing;
    if (page.selected >= 0) page.selected = (std::min)(item, ItemCount() - 1);
    Notice(Say(L"Removed \x201C{0}\x201D", {name}), Say(L"Undo"));
    Changed(before);
    Log(L"panel: removed an item");
    reader_.Say(notice_);
}

void Panel::PutBack() {
    if (!open_ || !removed_.any || !config_) return;
    const Bubble before = Shape();
    edit::Change change = {edit::Change::Kind::PutBack};
    change.folder = removed_.folder;
    change.index = removed_.index;
    edit::Address landed;
    EndNotice();
    if (!Commit(change, landed)) return Repaint();
    removed_ = {};
    Page& page = Current();
    if (Editable(page) && page.at == landed.Parent()) page.selected = landed.steps.back();
    Changed(before);
    Log(L"panel: put an item back");
    reader_.Say(Say(L"Put back"));
}

// Whichever was the last: something taken away, or something dropped here.
void Panel::Undo() {
    if (added_.any) TakeOut();
    else PutBack();
}

void Panel::Notice(const std::wstring& text, const wchar_t* action) {
    notice_ = text;
    noticeAction_ = action;
    SetTimer(window_, kNoticeTimer, kNoticeMs, nullptr);
}

void Panel::EndNotice() {
    if (window_) KillTimer(window_, kNoticeTimer);
    notice_.clear();
    noticeAction_ = nullptr;
}

bool Panel::ParentTakes() {
    if (pages_.size() < 2 || !Editable(Current())) return false;
    const Page& parent = pages_[pages_.size() - 2];
    return Editable(parent) && !Current().at.steps.empty() && parent.at == Current().at.Parent();
}

void Panel::Lift(POINTF point) {
    Page& page = Current();
    lift_.at = point;
    lift_.back = ParentTakes() && BackBox().Has(point.x, point.y);
    lift_.landing = Landing();
    // Reaching for the edge, where the page goes on, is not leaving.
    constexpr float kOut = 28.0f;
    lift_.out = point.x < -kOut || point.y < -kOut || point.x > page.layout.width + kOut || point.y > page.layout.bodyHeight + kOut;
    if (!lift_.back && !lift_.out)
        lift_.landing = LandingAt(page.layout, point.x, point.y, page.scroll, lift_.item, [&page](int i) {
            return page.folder->items[i].isFolder && page.folder->items[i].live.empty();
        });
    // Where it is already is nowhere to go.
    if (lift_.landing.before == lift_.item || lift_.landing.before == lift_.item + 1) lift_.landing.before = -1;
    Repaint();
}

void Panel::LiftOn() {
    if (!open_ || !lift_.moving) {
        KillTimer(window_, kLiftTimer);
        return;
    }
    if (!lift_.out && GoOn(lift_.at, lift_.edge)) Lift(lift_.at);
}

// Held near the top or bottom the folder scrolls on: true if it has. At a side of a paged one it turns the page, after a
// moment: `edge` is since when it is held there.
bool Panel::GoOn(POINTF at, ULONGLONG& edge) {
    const Layout& layout = Current().layout;
    constexpr float kEdge = 16.0f;
    const float top = layout.gridTop, bottom = top + layout.GridHeight();
    if (layout.Scrolls()) {
        const float by = at.y < top + kEdge ? -9.0f : at.y > bottom - kEdge ? 9.0f : 0.0f;
        const float was = Current().scroll;
        if (by != 0.0f) ScrollDown(by);
        return Current().scroll != was;
    }
    if (!layout.Pages() || slide_.running) return false;
    const int by = at.x < kEdge ? -1 : at.x > layout.width - kEdge ? 1 : 0;
    if (!by) {
        edge = 0;
    } else if (!edge) {
        edge = GetTickCount64();
    } else if (static_cast<LONGLONG>(GetTickCount64() - edge) > 450) {
        edge = GetTickCount64() + 250;  // the next one takes a little longer
        SlideTo(PageWanted() + by);
    }
    return false;
}

void Panel::Drop() {
    const auto lift = lift_;
    EndLift();
    if (!open_ || !lift.moving) return;
    if (lift.out) return Remove(lift.item);
    if (!lift.back) return MoveTo(lift.item, lift.landing);
    // Beside the folder it was in.
    const Bubble before = Shape();
    edit::Change change = {edit::Change::Kind::Move};
    change.item = Current().at.Child(lift.item);
    change.folder = pages_[pages_.size() - 2].at;
    change.index = Current().openedFrom + 1;
    const std::wstring into = pages_[pages_.size() - 2].folder->name;
    edit::Address landed;
    if (!Commit(change, landed)) return Repaint();
    Current().selected = kNothing;
    Changed(before);
    Log(L"panel: moved an item to the folder above");
    reader_.Say(Say(L"Moved into {0}", {into}));
}

// The capture goes with it, however it ends.
void Panel::EndLift() {
    const bool moving = lift_.moving;
    lift_ = {};
    if (!moving) return;
    KillTimer(window_, kLiftTimer);
    ReleaseCapture();
}

// ---- live folders ----------------------------------------------------------------------------------

void Panel::AskForFiles(Page& page) {
    if (!page.own || page.kind != Kind::Folder) return;
    page.look = ++lookToken_;
    launch::Request request;
    request.verb = launch::Verb::List;
    request.command = {run::kList,
                       options_.dataDirectory,
                       std::to_wstring(reinterpret_cast<INT_PTR>(window_)),
                       std::to_wstring(page.look),
                       page.own->live,
                       std::to_wstring(page.own->most),
                       page.own->byName ? L"name" : L"newest",
                       std::to_wstring(std::lround(metrics::kLiveIcon * scale_)),
                       words::Language()};
    launch::Post(std::move(request));
}

void Panel::DragOut() {
    const std::wstring path = std::move(carried_);
    carried_.clear();
    pressed_ = kNothing;
    HideLayers();
    draggingOut_ = true;
    const bool taken = dragout::Drag(path, options_.dryLaunch);
    draggingOut_ = false;
    Log(L"panel: a file was dragged out%s", taken ? L"" : L", and let go of again");
    if (!open_) return;
    if (taken) return Leave(L"a file was dragged out");
    if (options_.takeFocus && GetForegroundWindow() != window_) SetForegroundWindow(window_);
}

// Read again from what TbfOpen.exe has written, what is selected kept. True if there is something else to say.
bool Panel::ReadFiles(Page& page) {
    const auto name = [&page](int index) {
        return index >= 0 && index < static_cast<int>(page.own->items.size()) ? page.own->items[index].name : std::wstring();
    };
    const std::wstring selected = name(page.selected), hover = name(page.hover);
    const std::vector<Item> before = page.own->items;
    const live::Known known = page.known;
    if (page.kind == Kind::Results) {
        if (const live::Known now = live::ReadFound(options_.dataDirectory, *page.own, Trimmed(search_.text)); now != live::Known::Nothing)
            page.known = now;
    } else {
        page.known = live::Read(options_.dataDirectory, *page.own, Manager());
    }
    icons_.TryAgain();
#ifdef TBF_TEST
    if (g_leakOnPurpose == 14) CoTaskMemAlloc(64);
#endif
    const std::vector<Item>& now = page.own->items;
    const bool same = std::equal(before.begin(), before.end(), now.begin(), now.end(), [](const Item& a, const Item& b) {
        return a.name == b.name && a.target == b.target && a.live == b.live;
    });
    const auto find = [&now](const std::wstring& wanted) {
        const auto at = std::find_if(now.begin(), now.end(), [&](const Item& item) { return item.name == wanted; });
        return wanted.empty() || at == now.end() ? kNothing : static_cast<int>(at - now.begin());
    };
    if (!same) {
        page.selected = find(selected);
        page.hover = find(hover);
        if (page.kind == Kind::Results && page.selected == kNothing && !now.empty()) page.selected = 0;
    }
    return !same || page.known != known;
}

// TbfOpen.exe has something new to show for the page that asked with this token.
LRESULT Panel::Files(WPARAM token, LPARAM what) {
    if (!open_ || !token) return 0;
    for (Page& page : pages_) {
        if (!page.own || page.look != token) continue;
        if (what) {  // it only asks, or says where it hears
            if (what != 1 && page.kind == Kind::Results) {
                page.finder = reinterpret_cast<HWND>(what);
                if (&page == &Current()) SetTimer(window_, kFindTimer, USER_TIMER_MINIMUM, nullptr);  // more may have been typed since it was started
            }
            return 1;
        }
        if (&page != &Current()) return 1;  // read again on the way back to it
        const Bubble before = Shape();
        if (ReadFiles(page)) {
            ++generation_;
            reader_.Renew();
        }
        Lay(page);
        Mark(page);
        Reshape(before);
        return 1;
    }
    return 0;
}

}  // namespace tbf::panel
