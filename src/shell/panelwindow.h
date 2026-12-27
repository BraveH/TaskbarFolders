// The panel's window: what it shows, what it holds and what it does. panel.cpp has opening and closing,
// drawing, going into folders and the messages; paneldrag.cpp what is dragged in from outside, and staying open meanwhile;
// panelwork.cpp the rest.
#pragma once
#include "panel.h"
#include "pins.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "../common/run.h"
#include "apps.h"
#include "chrome.h"
#include "config.h"
#include "draw.h"
#include "edit.h"
#include "launch.h"
#include "layout.h"
#include "live.h"
#include "marks.h"
#include "menu.h"
#include "motion.h"
#include "preview.h"
#include "reader.h"

namespace tbf::panel {

using Microsoft::WRL::ComPtr;

constexpr UINT kToggleMessage = WM_APP + 1;
constexpr UINT kQuitMessage = WM_APP + 2;
constexpr UINT kRefocusMessage = WM_APP + 4;  // WM_APP + 3 is kQueryMessage
constexpr UINT_PTR kOpenTimer = 1;    // the open waits until the taskbar has finished the click
constexpr UINT_PTR kWatchTimer = 4;   // clicks elsewhere while the panel does not have the focus
constexpr UINT_PTR kNoticeTimer = 5;  // what was said in the title's place is taken away
constexpr UINT_PTR kProbeTimer = 6;   // records whether an auto-hidden taskbar stayed up
constexpr UINT_PTR kHoverTimer = 7;   // the pointer has rested on a program: show its windows
constexpr UINT_PTR kLingerTimer = 8;  // while they are shown: has the pointer left them?
constexpr UINT_PTR kJumpTimer = 9;    // the right-click list was asked for: did it come?
constexpr UINT_PTR kLiftTimer = 13;   // an item is being moved: near an edge, the page goes on
constexpr UINT_PTR kFindTimer = 15;   // a letter was typed among files: the directory is looked through
constexpr UINT kFindAfterMs = 60;     // unless another follows
constexpr ULONGLONG kFindWaitMs = 4000;  // for TbfOpen.exe to say that it is there
constexpr UINT kJumpWaitMs = 2500;    // then the plain menu is shown instead
constexpr ULONGLONG kListGoneMs = 1000;  // a list that was up, and has not been in front for this long
constexpr UINT kPinMessage = WM_APP + 11;  // wParam 0: the pins asked for are waiting
constexpr float kOpenFrom = 0.6f;        // a folder opens from this much of its size
constexpr double kUnfoldSeconds = 0.18;
constexpr UINT kFollowAfterMs = 400;     // after the opening animation, and not for a passing look
constexpr double kFollowSeconds = 0.22;  // the callout's slide after the button
constexpr size_t kMostPinsWaiting = 64;
constexpr UINT_PTR kPinTimer = 16;      // a pin whose files something else had to itself: another try
constexpr UINT kPinAgainMs = 300;
constexpr ULONGLONG kSettlesMs = 1500;  // after a drop: whose window is in front
constexpr UINT kDragBegan = WM_APP + 24;  // something has the mouse for a drag: which window
constexpr UINT_PTR kDragTimer = 17;     // something is being dragged from elsewhere
constexpr int kMostPinTries = 10;       // the editor waits a second longer than all of them take
constexpr UINT kUseMessage = WM_APP + 14;  // wParam: what a screen reader has pressed; lParam: on which page
constexpr UINT kMenuMessage = WM_APP + 10;  // the list could not be had: the plain menu
// The list sits right on the icon it belongs to, as on the taskbar, so the pointer has no way to
// go. It draws itself this far above the point it is given; in units.
constexpr float kListMargin = 13.0f;
constexpr float kListGap = 4.0f;  // between the list and the icon's top
constexpr UINT kNextPreviewMs = 90;   // moving on to another program while some are shown
constexpr ULONGLONG kLingerMs = 300;
constexpr UINT kDockHoverMs = 80, kDockNextMs = 200;  // the same two as the Dock of RustyFiles has them
constexpr int kNothing = -1;
constexpr int kMostFaults = 3;
constexpr double kOpenSeconds = 0.60;   // a folder's page growing out of its icon, the bubble with it
constexpr double kCloseSeconds = 0.50;  // and drawing back in
constexpr UINT kSettleMs = 700;         // after the longest of a step's animations
constexpr float kSeed = 20.0f;          // the disc's radius at the icon, in units
constexpr int kSlideFrames = 18;        // a page's slide: this many steps, 15 ms apart
constexpr UINT kSwipeQuietMs = 130;     // a sideways swipe is over after this long without more of it
constexpr ULONGLONG kFlickMs = 300;     // a drag this short turns the page however far it went

constexpr double kReshapeSeconds = 0.18;  // the bubble's way to another size as its contents change
constexpr UINT kNoticeMs = 8000;           // long enough to read, and to want it undone
constexpr size_t kMostFound = 60;          // of a search: more is a reason to type another letter

#ifdef TBF_TEST
// TBF_TEST_LEAK: 1 surface, 2 bytes, 3 icon bitmap, 4 handle, 5 pages (each per open), 8 animation (per step),
// 9 a window picture never given back, 11 a block for every pin asked for, 12 for every move of a button,
// 13 for every change to the folders, 14 for every look at a directory, 15 for every answer about the
// taskbar's buttons, 16 for every time a screen reader asks, 17 for every window that stands in for a folder,
// 18 for every answer about a program's list, 21 for every drop
extern int g_leakOnPurpose;
#endif
extern std::atomic<int> g_faults;  // so many that the panel has survived

enum class Kind {
    Folder,    // one from the configuration, or a directory
    Results,   // what a search has found
    Question,  // whether to open everything in a folder
};

struct Page {
    Kind kind = Kind::Folder;
    const Item* folder = nullptr;
    // What the configuration does not hold: the files of a live folder, or what was found.
    std::shared_ptr<Item> own;
    edit::Address at;                  // the folder's place in the configuration, if it is there
    edit::Address within;              // Results: the folder that was looked through, if the configuration has it
    std::vector<edit::Address> found;  // and where each item is in it
    live::Known known = live::Known::Nothing;  // live folders, and what was found in one
    WPARAM look = 0;                   // live folders: what TbfOpen.exe answers with
    HWND finder = nullptr;             // in a search for files, what hears what is typed next, once it has said that it is there
    ULONGLONG askedAt = 0;             // when it was started
    int openedFrom = kNothing;  // the parent's item this page came from
    float scroll = 0;
    int hover = kNothing;
    int selected = kNothing;
    Layout layout;
    RECT place = {};     // of the page's picture, in the window
    float callout = 0;  // along the taskbar, from the body's corner
    std::vector<std::wstring> labels;
    std::vector<char> running;  // per item: its program, or one in it, has a window open
};

// A folder to open: from the taskbar, or from the Dock of RustyFiles, which says more.
struct Opening : OpenRequest {
    bool docked = false;
    DockRequest dock = {};
    bool dragged = false;  // for what is being dragged, whose pointer rests on the pin
    RECT avoid = {};       // the Start menu, then: the panel goes beside it
};

struct Slot {  // one of the two page pictures; two, so that one can fade into the other
    ComPtr<IDCompositionVisual2> visual;  // at the page's place; fades and zooms as one
    ComPtr<IDCompositionEffectGroup> fade;
    ComPtr<IDCompositionScaleTransform> zoom;
    // Only ever replaced by a larger one. Folders differ in size, and making a surface for each
    // step left freed video memory piling up.
    ComPtr<IDCompositionSurface> surface;
    UINT width = 0, height = 0;
    POINT at = {};  // where the picture is, in the window
};

class Panel : reader::Host {
public:
    explicit Panel(const Options& options) : options_(options) {}

    bool CreateDevices(HWND window);
    void ReleaseDevices();
    void Begin();  // once there is all it needs
    LRESULT Handle(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void Fault(DWORD code, UINT message);

private:
    static bool IsFile(const Item& item);
    bool CanRunAsAdmin(int index);
    std::wstring WhereAt(int index);
    void Edit(int index);  // in Settings: this item, or with none the folder shown
    Page& Current() { return pages_.back(); }
    // A page of a folder, laid out but not yet placed.
    Page PageOf(const Item& folder, const edit::Address& at);
    void Lay(Page& page);
    // The item itself: what a search has found is shown as a copy without what is inside.
    const Item* ItemAt(const Page& page, int index) const;
    edit::Address AddressOf(const Page& page, int index) const;
    // After what the current page shows has changed: laid out, placed and drawn again, the bubble going
    // from where it was to its new size.
    void Reshape(const Bubble& before);
    void OnToggle();
    void Open(const Opening& request);
    void Abandon();
    void StandDown(const wchar_t* why);
    bool Remake();
    bool Show(const Opening& request);
    RECT BodyOf(float width, float bodyHeight) const;  // on the screen, beside the pin
    void Place(Page& page);
    POINT Tip() const;  // where the callout touches the pin, in the window
    bool Paint(Slot& slot, Page& page);
    void Repaint();
    void SetRegion(const RECT& area);
    bool Animate(IDCompositionVisual2* visual, float fromScale, float toScale, float fromOpacity, float toOpacity,
                 POINT centre, double seconds);
    ComPtr<IDCompositionAnimation> Ease(float from, float to, double seconds);
    void Close(const wchar_t* reason);
    void FinishClosing();
    void Step(int into, bool keyboard);  // into a folder
    void Back(bool keyboard);
    // The animation from the page that was on screen, with the bubble at `before`, to the
    // current one. `centre` is the folder's icon.
    void Transition(const Bubble& before, const POINT& centre, bool forward);
    void EndTransition();
    void Settle();
    void StartFollowing();
    LRESULT Follow(WPARAM token, LPARAM where);  // TbfOpen.exe saying where the pin's button is
    void ApplyFollow();
    HRESULT CreateSlot(Slot& slot);
    void Fade(Slot& slot, float from, float to, const motion::Timing& timing);
    void Zoom(Slot& slot, float from, float to, const POINT& centre, const motion::Timing& timing);
    Bubble BubbleOf(const Page& page) const;  // the body around a page that has been placed
    Bubble Shape() const;                     // the bubble as it is right now, mid-step or not
    void Activate(int item, bool keyboard, launch::Verb verb = launch::Verb::Open);
    void OpenMenu(int item, POINT screen);
    void DropMenu();
    void MenuChosen(int command, unsigned token);
    void AskForEntries(const Item& item);
    LRESULT TakeEntries(const COPYDATASTRUCT& data);
    std::wstring PictureOf(const Item& item) const;
    static bool HasList(const Item& item);
    // The taskbar's own right-click list, for a program. TbfOpen.exe shows it, and says how it went.
    bool OpenList(int item, bool plain);
    LRESULT List(WPARAM token, run::Jump what);
    void DropList();
    void ScrollTo(float scroll);
    void ScrollDown(float by);  // or up, by less than nothing
    void EndDrag();
    // A paged folder. The page being slid to counts as the one shown.
    int PageWanted() const;
    void SlideTo(int page);
    void SlideOn();                    // one step of the slide
    void StopSlide();                  // straight to its end
    // The pages under the pointer or finger: a page either way of where the drag began, and a
    // little past the ends.
    void Drag(float from, float scroll);
    void LetGo(float from, bool flick);  // to the page a drag that began at `from` has earned
    void Select(int item);
    void Key(WPARAM key);
    void Character(wchar_t character);
    static bool TypeInto(Typing& typing, wchar_t character, size_t most, HWND window);
    static bool MoveIn(Typing& typing, WPARAM key);

    // Typing looks in the folder shown and in all there is inside it.
    void StartSearch(wchar_t first);
    void Look();  // for what is typed now
    void FillResults(Page& page);
    void FillFound(Page& page);  // among files
    void AskForFound(Page& page);
    void EndSearch();

    // Everything in a folder at once, after a question that can be answered for good.
    static int Startable(const Item& folder);
    void OpenAll(const edit::Address& folder, int index);
    const wchar_t* Manager() const;
    void StartAll(const edit::Address& folder);
    void Press(Part part);

    // Changes to the folders (edit.h). With Ctrl held, items are dragged; a menu and keys do the rest.
    bool Editable(const Page& page) const;
    bool Commit(edit::Change change, edit::Address& landed);
    void Changed(const Bubble& before);  // the folder shown: laid out and drawn again
    void MoveTo(int item, const Landing& landing);
    void MoveBy(int by);
    void StartRename(int item);
    void EndRename(bool keep);
    void Remove(int item);
    void PutBack();
    void Lift(POINTF point);  // the item being moved is here
    void Drop();
    void EndLift();
    void LiftOn();  // near an edge
    bool GoOn(POINTF point, ULONGLONG& edge);
    void Undo();

    // What is dragged in from outside, which TbfOpen.exe takes (common\product.h, DragRequest), and staying open.
    void Listen(bool on);  // to Windows, which says when a drag begins
    void LookForDrag();
    void DragOn();  // every moment while something is
    LRESULT TakeDrag(const COPYDATASTRUCT& data);
    void OpenForDrag(const Opening& request);
    LRESULT DragAt(DWORD token, LPARAM where);
    void Aim(POINTF point);  // where it would go
    std::wstring AimName();
    LRESULT TellWhere(DWORD token);
    LRESULT TakeDropped(const COPYDATASTRUCT& data);
    void TakeOut();  // again, what was added
    void TellPlace();
    void EndOutside(bool dropped);
    bool Behind(const Page& page) const;  // the Start menu
    bool Staying() const { return kept_ || outside_.token; }
    void Leave(const wchar_t* reason);  // closes, unless it is kept open
    bool Reread();   // the configuration, if it has changed; true if so
    void Freshen();  // one that is kept open, when the pointer comes back
    void Notice(const std::wstring& text, const wchar_t* action);
    void EndNotice();
    bool ParentTakes();  // the page this one was opened from is a folder that can take an item back

    // Live folders.
    void AskForFiles(Page& page);
    void DragOut();  // the file that was pressed
    LRESULT Files(WPARAM token, LPARAM what);
    bool ReadFiles(Page& page);

    Part PartAt(POINTF point);
    std::wstring Question() const;
    void SetOwner(HWND owner);
    void ShareInput(HWND tray);
    LRESULT TakeStandIn(HWND window, DWORD token);
    void LeaveStandIn();
    LRESULT TakeHelper(HWND helper);
    void TellHelper();
    void Deactivated();
    LRESULT Answer(Query question, LPARAM extra);
    LRESULT TakePin(const COPYDATASTRUCT& data);  // the editor asking for a folder to be pinned
    void PinsWaiting();
    void NotePin(const wchar_t* appId, pins::Result result);
    LRESULT OutcomeOfPin(LPARAM folder) const;
    // The open windows of the folder's programs: found afresh, and marked under the icons.
    void LookForWindows();
    void FindTargets();
    bool Mark(Page& page);  // true if the marks changed
    void Hover(int item);
    int ShowPreview(int item);  // how many windows it shows
    void HideLayers();  // the pictures of windows, and the menu
    void Switch(HWND chosen);

    bool IsOpen(const Item& item) const;  // a window of its own, or for a folder of anything in it
    void MarkPins();                      // the bars under the folders' buttons on the taskbar

    // For screen readers (reader.h). Items go by their place, buttons after them.
    static constexpr int kParts = 1 << 20, kRows = 1 << 21;  // the parts of the head and the question; a menu's rows
    std::wstring Title() override;
    std::vector<int> Elements() override;
    bool Describe(int id, reader::Element& element) override;
    int Focused() override;
    int At(POINT screen) override;
    void Choose(int id) override;
    void Use(int id) override;
    void Attend() { reader_.Attend(Focused()); }  // what the keyboard is on may have changed

    // Positions: from a mouse message to panel units of the current page, and back.
    POINTF PagePoint(LPARAM lParam);
    POINT ClientPoint(const Page& page, float x, float y);
    POINT MiddleOf(const Page& page, int index);  // of its icon; of the head's if there is no such item
    RECT OnScreen(const Page& page, const Box& box);
    int ItemCount() { return Current().kind == Kind::Question ? 0 : static_cast<int>(Current().folder->items.size()); }
    Box BackBox() { return painter_.BackButton(pages_[pages_.size() - 2].folder->name.c_str(), Current().layout); }

    const Options options_;
    HWND window_ = nullptr;

    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<IWICImagingFactory> wic_;
    ComPtr<IDCompositionDesktopDevice> composition_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual2> root_;
    Chrome chrome_;
    Slot slots_[2];
    Slot* held_ = nullptr;  // the page that is on the disc, not yet back in the bubble
    struct {
        Bubble from, to;
        ULONGLONG started = 0;
        double seconds = 0;  // 0: at rest at `to`
    } morph_;
    RECT region_ = {};  // the part of the window that is there
    Painter painter_;
    IconCache icons_;

    ConfigStore store_;
    std::shared_ptr<const Config> config_;  // held while open, so the items pointed at stay put
    Item missing_;                          // shown for a pin whose folder no longer exists
    std::vector<Page> pages_;               // the root folder first
    std::wstring appId_;
    bool open_ = false;
    int presses_ = 0;  // Presses() since the click that opened the folder
    bool pressedMeanwhile_ = false;  // a button went down while an opening waited for the taskbar
    bool deviceLost_ = false;
    int unmade_ = 0;  // how many times in a row the graphics could not be set up
    bool listOpen_ = false;  // the taskbar's right-click list is up, or asked for
    unsigned listToken_ = 0;
    int listItem_ = kNothing;
    bool listShown_ = false;    // TbfOpen.exe has said the list is up
    ULONGLONG listGone_ = 0;    // since when something else has been in front of it; 0: nothing has
    bool deaf_ = false;         // open, but the focus could not be had back after a list
    bool escapeArmed_ = false;  // Esc has been seen up since
    ULONGLONG lookedAt_ = 0;    // when targets.tsv was last looked at
    POINT listClick_ = {};  // where the plain menu goes, should there be no list
    Typing search_, name_;      // what is looked for; the new name of item renaming_
    int renaming_ = kNothing;
    bool ticked_ = false;       // "don't ask again"
    Part focus_ = Part::None;   // what the keyboard is on, in the question
    Part over_ = Part::None, pressedPart_ = Part::None;
    bool holding_ = false;      // Ctrl: items can be moved
    bool erased_ = false;       // Backspace has gone back: the letter it comes with is not for the search there
    struct {
        int item = kNothing;    // pressed with Ctrl
        bool moving = false;
        POINTF from = {}, at = {};
        Landing landing;
        bool back = false;      // over the way back: into the folder above
        bool out = false;       // well outside the panel: out of the folder
        ULONGLONG edge = 0;     // since when it is at a side of a paged folder
    } lift_;
    struct {
        DWORD token = 0;        // 0: nothing is dragged in from outside
        HWND helper = nullptr;  // TbfOpen.exe's window, once it has said that it is there
        ULONGLONG asked = 0;    // when it was started
        bool opened = false;    // the panel, for this
        bool over = false;      // the panel
        bool pin = false;       // or rather the folder's pin, which stands for what is shown (Windows 10)
        POINTF at = {};
        DropOn on = DropOn::Nothing;
        edit::Address folder;   // where to
        int index = 0;
        std::wstring directory;
        DWORD serial = 0;       // another one for another directory
        Landing landing;
        bool back = false;
        int resting = kNothing;  // on this folder of the page, or kOnBack
        float wide = 0, tall = 0;  // the body has been this large: a smaller folder must not open away from under the pointer
        ULONGLONG since = 0, edge = 0, away = 0;
    } outside_;
    static constexpr int kOnBack = -2;
    Opening wanted_;            // the folder its pointer rests on
    DWORD dragToken_ = 0;
    HWND dragger_ = nullptr;    // has the mouse while something is dragged (common\drag.h)
    HWINEVENTHOOK dragHook_ = nullptr;
    bool dragSpent_ = false;    // this drag has had its TbfOpen.exe
    struct {
        edit::Address folder;
        int index = 0, count = 0;
        std::wstring name;      // of the folder
        bool any = false;
    } added_;
    bool kept_ = false;         // open until its button, its pin or Esc is pressed
    ULONGLONG freshAt_ = 0, changedAt_ = 0;
    RECT avoid_ = {};           // on the screen: the Start menu
    int beside_ = 0;            // it, left -1 or right 1
    std::wstring notice_;       // said in the title's place
    const wchar_t* noticeAction_ = nullptr;
    struct {
        Item item;
        edit::Address folder;
        int index = 0;
        bool any = false;
    } removed_;
    std::wstring carried_;      // the path of a file pressed in a live folder: moved, it is dragged out
    bool draggingOut_ = false;
    bool edited_ = false;       // Settings is to draw the pictures again once the panel has closed
    WPARAM lookToken_ = 0;
    bool mirrored_ = false;     // in a language written right to left
    Side side_ = Side::Bottom;
    Box around_ = Around(Side::Bottom);
    bool dragging_ = false;
    struct {
        float from = 0, to = 0;
        int frame = 0;
        bool running = false;
    } slide_;
    bool mayPage_ = false;  // a press that becomes a swipe if it moves sideways
    bool swiping_ = false;
    float swipeStart_ = 0, swipeFrom_ = 0;
    ULONGLONG swipeStarted_ = 0;
    int wheel_ = 0;         // wheel travel that has not yet made a notch
    bool sweeping_ = false;  // the sideways wheel is moving the pages
    float sweepFrom_ = 0;
    bool trackingMouse_ = false;
    bool probed_ = false;
    int active_ = 0;  // the slot showing the current page
    int pressed_ = kNothing;
    int refocused_ = 0;
    DWORD sharedWith_ = 0;  // the thread whose input queue is ours too
    ULONGLONG droppedAt_ = 0;
    unsigned generation_ = 0;  // bumped by every open and step, to notice changes under a menu
    float dragOffset_ = 0;
    float scale_ = 1;
    Limits limits_ = {};
    RECT monitor_ = {};
    RECT anchor_ = {};  // the pin's button, where the callout points
    tbf::Look look_;    // of a taskbar that another program has styled
    UINT32 BodyOn(const Opening& request, const Theme& system);
    RECT pin_ = {};     // the button where it was when the panel opened
    RECT bounds_ = {};  // the window, screen pixels
    ULONGLONG openedAt_ = 0;
    ULONGLONG closedAt_ = 0;
    WPARAM followToken_ = 0;      // which opening the answers about the button belong to
    bool followWaiting_ = false;  // heard of a move that is not yet shown
    LONG followedBy_ = 0;         // how far the button has gone since the panel opened
    bool following_ = false;      // TbfOpen.exe has been asked to watch for this opening
    long follows_ = 0;            // times it has been, since the panel started
    int followAt_ = 0;            // the button's middle along the bar, then
    ULONGLONG waitingSince_ = 0;
    ULONGLONG ignoreUntil_ = 0;
    std::wstring ignoreAppId_;
    LPARAM askAll_ = 0;       // the folder that is to be opened with the question whether to open everything in it: its number
    ULONGLONG askAllAt_ = 0;  // when that was said
    Opening waiting_ = {};
    bool docked_ = false;      // opened from the Dock of RustyFiles
    DWORD cards_ = 100;        // and what is set there for the pictures of a program's windows (DockRequest)
    bool middleCloses_ = false;
    DWORD dockToken_ = 0;      // which opening from there
    HWND standIn_ = nullptr;   // the window that has the folder's identity meanwhile (common\product.h)
    HWND helper_ = nullptr;    // the one to tell of what is open, if the Dock is there
    bool waitingToOpen_ = false;
    struct PinWait {
        PinRequest request;
        int tries;
    };
    struct PinAnswer {
        LPARAM folder;  // NumberOf its identity
        pins::Result result;
    };
    std::vector<PinWait> pinsWaiting_;  // asked for, not yet done
    PinAnswer pinAnswers_[kMostPinsWaiting] = {};  // what came of those asked for last, one for each folder
    size_t nextPinAnswer_ = 0;
    WORD pinsMade_ = 0, pinsNot_ = 0;
    unsigned long paints_ = 0;
    apps::Targets targets_;
    std::vector<apps::Window> windows_;
    apps::Running open_programs_;  // the same, to ask about many items
    Preview preview_;
    Menu menu_;
    struct {  // what it was opened for
        int index = kNothing;
        edit::Address at;
        std::wstring target, directory;
        std::vector<HWND> windows;
        std::vector<Item> entries;
        unsigned generation = 0;
    } asked_;
    Marks marks_;
    reader::Reader reader_;
    int previewItem_ = kNothing;  // the item whose windows are wanted or shown
    ULONGLONG leftAt_ = 0;        // when the pointer left the preview and its icon; 0: it is there
    unsigned long long resolvedFor_ = 0;  // the config.json whose shortcuts TbfOpen.exe was asked to read
};

}  // namespace tbf::panel
