#include "reader.h"

#include <delayimp.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <wrl/ftm.h>
#include <wrl/implements.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <utility>

#include "log.h"

using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

// UIAutomationCore.dll is loaded at the first call into it (build.ps1 says why), from System32 and nowhere else. It is
// not let go of again.
static FARPROC WINAPI LoadLate(unsigned what, DelayLoadInfo* info) {
    if (what != dliNotePreLoadLibrary) return nullptr;
    return reinterpret_cast<FARPROC>(LoadLibraryExA(info->szDll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
}
ExternC const PfnDliHook __pfnDliNotifyHook2 = LoadLate;

namespace tbf::reader {

// One question for the panel, and its answer.
struct Asked {
    enum class What { Describe, Elements, Selection, At, Choose, Use };
    What what = What::Describe;
    int id = kWhole;
    unsigned set = 0;
    POINT at = {};

    bool there = false;
    Element element;
    int focused = kNone, found = kNone;
    unsigned setNow = 0;
    std::vector<int> all;
};

struct Thing;

// Between the panel and the objects that were handed out, which can outlive what they are about.
//
// Windows uses those objects on threads of its own, and they bring what they have to ask to the panel's thread by a
// sent message, with a time limit. COM could do that for them (ProviderOptions_UseComThreading), but does it by
// posted ones: those pass through the hooks that other programs have in every process, and COM does not send one
// again. After a single one that is lost the thread never gets another call, and all who ask wait for ever.
struct Link {
    HWND window = nullptr;
    DWORD thread = 0;
    std::atomic<bool> closed = false;  // the panel is leaving, and answers no more questions
    std::atomic<bool> gone = false;    // and has taken back what it could: its window goes too

    // The panel's thread only.
    Host* host = nullptr;  // null once the panel is leaving
    unsigned set = 1;      // changes whenever the numbers of the elements mean something else

    SRWLOCK lock = SRWLOCK_INIT;  // over what follows, and over every object's last moment
    std::vector<Thing*> handed;   // not held: each takes itself off
    std::map<WPARAM, std::shared_ptr<Asked>> open;  // by number, so that a late message finds nothing to write to
    WPARAM last = 0;
};

namespace {

constexpr UINT kAskMs = 1000;

std::atomic<long> g_handed;

struct Locked {
    explicit Locked(SRWLOCK& which) : lock(which) { AcquireSRWLockExclusive(&lock); }
    ~Locked() { ReleaseSRWLockExclusive(&lock); }
    SRWLOCK& lock;
};

// On the panel's thread.
void Find(Link& link, Asked& asked) {
    Host* const host = link.host;
    if (!host || (asked.id != kWhole && asked.set != link.set)) return;
    asked.there = host->Describe(asked.id, asked.element);
    if (!asked.there) return;
    asked.setNow = link.set;
    asked.focused = host->Focused();
    switch (asked.what) {
        case Asked::What::Describe: break;
        case Asked::What::Elements: asked.all = host->Elements(); break;
        case Asked::What::Selection: {
            Element on;
            if (asked.focused != kNone && host->Describe(asked.focused, on) && on.role == Role::Item) asked.found = asked.focused;
            break;
        }
        case Asked::What::At: asked.found = host->At(asked.at); break;
        case Asked::What::Choose: host->Choose(asked.id); break;
        case Asked::What::Use: host->Use(asked.id); break;
    }
}

HRESULT Ask(Link& link, const std::shared_ptr<Asked>& asked) {
    if (link.closed) return UIA_E_ELEMENTNOTAVAILABLE;
    if (GetCurrentThreadId() == link.thread) {
        Find(link, *asked);
    } else {
        WPARAM number = 0;
        {
            Locked locked(link.lock);
            link.open[number = ++link.last] = asked;
        }
        DWORD_PTR answered = 0;
        const LRESULT sent = SendMessageTimeoutW(link.window, kAskMessage, number, 0, SMTO_ABORTIFHUNG, kAskMs, &answered);
        {
            Locked locked(link.lock);
            link.open.erase(number);
        }
        // UI Automation's own thread fails at something of its own at every reading, and notes that as the thread's
        // error, each with the one before it. A call that comes to an object ends with none, as is the custom with
        // COM; without that they would add up for as long as someone reads.
        SetErrorInfo(0, nullptr);
        if (!sent || !answered) return link.closed ? UIA_E_ELEMENTNOTAVAILABLE : UIA_E_TIMEOUT;
    }
    return asked->there ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
}

ComPtr<IRawElementProviderSimple> Handle(const std::shared_ptr<Link>& link, int id, unsigned set);

BSTR Text(const std::wstring& text) {
    return SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
}

}  // namespace

// One class for the panel itself and for what is in it. It says of itself that any thread may use it (FtmBase), or
// COM would put a proxy to the panel's thread between when Windows hands it from one of its threads to another.
struct Thing : RuntimeClass<RuntimeClassFlags<ClassicCom>, IRawElementProviderSimple, IRawElementProviderFragment,
                            IRawElementProviderFragmentRoot, IInvokeProvider, IToggleProvider, ISelectionItemProvider,
                            ISelectionProvider, Microsoft::WRL::FtmBase> {
    Thing(std::shared_ptr<Link> to, int which, unsigned ofSet) : link(std::move(to)), id(which), set(ofSet) {
        ++g_handed;
        Locked locked(link->lock);
        link->handed.push_back(this);
    }
    ~Thing() {  // under the lock, see Release
        auto& handed = link->handed;
        handed.erase(std::remove(handed.begin(), handed.end(), this), handed.end());
    }

    // The last one is let go of under the lock, so that Stop never takes hold of an object that is on its way out;
    // and it counts as gone when there is nothing left to do here, since after that this DLL may leave.
    IFACEMETHODIMP_(ULONG) Release() override {
        std::shared_ptr<Link> keep = link;
        ULONG left = 0;
        {
            Locked locked(keep->lock);
            left = RuntimeClass::Release();
        }
        keep.reset();
        if (!left) --g_handed;
        return left;
    }

    const std::shared_ptr<Link> link;
    const int id;
    const unsigned set;

    HRESULT Question(std::shared_ptr<Asked>& asked, Asked::What what = Asked::What::Describe, POINT at = {}) const {
        asked = std::make_shared<Asked>();
        asked->what = what;
        asked->id = id;
        asked->set = set;
        asked->at = at;
        return Ask(*link, asked);
    }
    template <class Interface>
    HRESULT Give(int which, unsigned ofSet, Interface** out) const {
        *out = nullptr;
        if (link->closed) return UIA_E_ELEMENTNOTAVAILABLE;
        ComPtr<IRawElementProviderSimple> thing = Handle(link, which, ofSet);
        return thing ? thing.CopyTo(__uuidof(Interface), reinterpret_cast<void**>(out)) : S_OK;
    }

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* options) override {
        *options = ProviderOptions_ServerSideProvider;  // from any thread: see Link
        return S_OK;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID pattern, IUnknown** out) override {
        *out = nullptr;
        std::shared_ptr<Asked> asked;
        if (const HRESULT hr = Question(asked); FAILED(hr)) return hr;
        const Element& element = asked->element;
        const bool item = element.role == Role::Item;
        IUnknown* found = nullptr;
        if (pattern == UIA_InvokePatternId && (item || element.role == Role::Button || element.role == Role::Row)) found = static_cast<IInvokeProvider*>(this);
        if (pattern == UIA_TogglePatternId && element.role == Role::Check) found = static_cast<IToggleProvider*>(this);
        if (pattern == UIA_SelectionItemPatternId && item) found = static_cast<ISelectionItemProvider*>(this);
        if (pattern == UIA_SelectionPatternId && element.role == Role::Whole) found = static_cast<ISelectionProvider*>(this);
        if (found) (*out = found)->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID property, VARIANT* out) override {
        VariantInit(out);
        std::shared_ptr<Asked> asked;
        if (const HRESULT hr = Question(asked); FAILED(hr)) return hr;
        const Element& element = asked->element;
        const auto text = [out](const std::wstring& said) {
            if (said.empty()) return;
            out->vt = VT_BSTR;
            out->bstrVal = Text(said);
        };
        const auto number = [out](long said) {
            out->vt = VT_I4;
            out->lVal = said;
        };
        const auto truth = [out](bool said) {
            out->vt = VT_BOOL;
            out->boolVal = said ? VARIANT_TRUE : VARIANT_FALSE;
        };
        const bool whole = element.role == Role::Whole, words = element.role == Role::Text;
        switch (property) {
            case UIA_NamePropertyId: text(element.name); break;
            case UIA_ItemStatusPropertyId: text(element.status); break;
            case UIA_LocalizedControlTypePropertyId: text(element.kind); break;
            case UIA_ControlTypePropertyId:
                number(whole                         ? UIA_ListControlTypeId
                       : element.role == Role::Item  ? UIA_ListItemControlTypeId
                       : element.role == Role::Check ? UIA_CheckBoxControlTypeId
                       : element.role == Role::Row   ? UIA_MenuItemControlTypeId
                       : words                       ? UIA_TextControlTypeId
                                                     : UIA_ButtonControlTypeId);
                break;
            case UIA_AutomationIdPropertyId: text(whole ? L"Panel" : std::to_wstring(id)); break;
            case UIA_IsControlElementPropertyId:
            case UIA_IsContentElementPropertyId:
            case UIA_IsEnabledPropertyId: truth(true); break;
            case UIA_IsKeyboardFocusablePropertyId: truth(!words); break;
            case UIA_HasKeyboardFocusPropertyId: {
                truth(whole ? asked->focused == kNone : asked->focused == id);
                break;
            }
            case UIA_IsOffscreenPropertyId: truth(!element.seen); break;
            case UIA_PositionInSetPropertyId:
                if (element.of) number(element.place);
                break;
            case UIA_SizeOfSetPropertyId:
                if (element.of) number(element.of);
                break;
        }
        return S_OK;
    }
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** out) override {
        *out = nullptr;
        return id == kWhole && !link->gone ? UiaHostProviderFromHwnd(link->window, out) : S_OK;
    }

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection direction, IRawElementProviderFragment** out) override {
        *out = nullptr;
        std::shared_ptr<Asked> asked;
        if (const HRESULT hr = Question(asked, Asked::What::Elements); FAILED(hr)) return hr;
        const std::vector<int>& all = asked->all;
        const unsigned now = asked->setNow;
        if (id == kWhole) {
            if (all.empty() || (direction != NavigateDirection_FirstChild && direction != NavigateDirection_LastChild)) return S_OK;
            return Give(direction == NavigateDirection_FirstChild ? all.front() : all.back(), now, out);
        }
        if (direction == NavigateDirection_Parent) return Give(kWhole, now, out);
        const auto at = std::find(all.begin(), all.end(), id);
        if (at == all.end()) return S_OK;
        if (direction == NavigateDirection_NextSibling && at + 1 != all.end()) return Give(*(at + 1), now, out);
        if (direction == NavigateDirection_PreviousSibling && at != all.begin()) return Give(*(at - 1), now, out);
        return S_OK;
    }
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** out) override {
        *out = nullptr;
        if (id == kWhole) return S_OK;  // the window's own
        int parts[] = {UiaAppendRuntimeId, static_cast<int>(set), id};
        SAFEARRAY* const array = SafeArrayCreateVector(VT_I4, 0, ARRAYSIZE(parts));
        if (!array) return E_OUTOFMEMORY;
        for (LONG i = 0; i < static_cast<LONG>(ARRAYSIZE(parts)); ++i) SafeArrayPutElement(array, &i, &parts[i]);
        *out = array;
        return S_OK;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* out) override {
        *out = {};
        std::shared_ptr<Asked> asked;
        if (const HRESULT hr = Question(asked); FAILED(hr)) return hr;
        const Element& element = asked->element;
        const RECT& at = element.at;
        *out = {static_cast<double>(at.left), static_cast<double>(at.top), static_cast<double>(at.right - at.left),
                static_cast<double>(at.bottom - at.top)};
        return S_OK;
    }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
        *out = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() override {
        std::shared_ptr<Asked> asked;
        return Question(asked, id == kWhole ? Asked::What::Describe : Asked::What::Choose);
    }
    // Also while the panel is leaving (closed), as the window above: UiaDisconnectProvider asks for both to find what it
    // is to take back. Told that there is none, it takes back nothing, and whoever has an object keeps this DLL in.
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
        *out = nullptr;
        if (link->gone) return UIA_E_ELEMENTNOTAVAILABLE;
        const ComPtr<IRawElementProviderSimple> whole = Handle(link, kWhole, set);
        return whole ? whole.CopyTo(__uuidof(IRawElementProviderFragmentRoot), reinterpret_cast<void**>(out)) : E_OUTOFMEMORY;
    }

    // IRawElementProviderFragmentRoot
    IFACEMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** out) override {
        *out = nullptr;
        std::shared_ptr<Asked> asked;
        if (const HRESULT hr = Question(asked, Asked::What::At, {static_cast<LONG>(x), static_cast<LONG>(y)}); FAILED(hr)) return hr;
        return asked->found == kNone ? S_OK : Give(asked->found, asked->setNow, out);
    }
    IFACEMETHODIMP GetFocus(IRawElementProviderFragment** out) override {
        *out = nullptr;
        std::shared_ptr<Asked> asked;
        if (const HRESULT hr = Question(asked); FAILED(hr)) return hr;
        return asked->focused == kNone ? S_OK : Give(asked->focused, asked->setNow, out);
    }

    // What can be done with it. Not at once: it can close the panel, and whoever asked is waiting.
    HRESULT Press() {
        std::shared_ptr<Asked> asked;
        return Question(asked, Asked::What::Use);
    }
    IFACEMETHODIMP Invoke() override { return Press(); }
    IFACEMETHODIMP Toggle() override { return Press(); }
    IFACEMETHODIMP get_ToggleState(ToggleState* out) override {
        std::shared_ptr<Asked> asked;
        if (const HRESULT hr = Question(asked); FAILED(hr)) return hr;
        const Element& element = asked->element;
        *out = element.ticked ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }
    IFACEMETHODIMP Select() override { return SetFocus(); }
    IFACEMETHODIMP AddToSelection() override { return SetFocus(); }
    IFACEMETHODIMP RemoveFromSelection() override { return UIA_E_INVALIDOPERATION; }
    IFACEMETHODIMP get_IsSelected(BOOL* out) override {
        std::shared_ptr<Asked> asked;
        if (const HRESULT hr = Question(asked); FAILED(hr)) return hr;
        const Element& element = asked->element;
        *out = element.selected;
        return S_OK;
    }
    IFACEMETHODIMP get_SelectionContainer(IRawElementProviderSimple** out) override { return Give(kWhole, set, out); }
    IFACEMETHODIMP GetSelection(SAFEARRAY** out) override {
        *out = nullptr;
        std::shared_ptr<Asked> asked;
        if (const HRESULT hr = Question(asked, Asked::What::Selection); FAILED(hr)) return hr;
        const bool any = asked->found != kNone && !link->closed;
        SAFEARRAY* const array = SafeArrayCreateVector(VT_UNKNOWN, 0, any ? 1 : 0);
        if (!array) return E_OUTOFMEMORY;
        if (any) {
            const ComPtr<IRawElementProviderSimple> thing = Handle(link, asked->found, asked->setNow);
            LONG first = 0;
            SafeArrayPutElement(array, &first, thing.Get());
        }
        *out = array;
        return S_OK;
    }
    IFACEMETHODIMP get_CanSelectMultiple(BOOL* out) override { return *out = FALSE, S_OK; }
    IFACEMETHODIMP get_IsSelectionRequired(BOOL* out) override { return *out = FALSE, S_OK; }
};

namespace {

ComPtr<IRawElementProviderSimple> Handle(const std::shared_ptr<Link>& link, int id, unsigned set) {
    ComPtr<IRawElementProviderSimple> out;
    if (const ComPtr<Thing> thing = Make<Thing>(link, id, set)) out = static_cast<IRawElementProviderSimple*>(thing.Get());
    return out;
}

}  // namespace

#ifdef TBF_TEST
static IRawElementProviderSimple* g_kept;  // see Stop

IRawElementProviderSimple* Reader::Kept() {
    return std::exchange(g_kept, nullptr);
}
#endif

// Keeps this DLL in for as long as someone has one of the objects, for its code to be there when they let go, and
// then lets it go too. That may be never, so it looks less and less often. Without an object nobody can get another,
// so none stays none.
static DWORD WINAPI Linger(void* self) {
    for (DWORD pause = 200; g_handed > 0; pause = (std::min)(pause * 2, DWORD{5000})) Sleep(pause);
    Log(L"reader: the last object has been let go of, so the DLL leaves");
    Sleep(2000);  // as in Stop, but nobody waits for this, so there is all the time that thread may need
    FreeLibraryAndExitThread(static_cast<HMODULE>(self), 0);
}

void Reader::Start(HWND window, Host* host) {
    link_ = std::make_shared<Link>();
    link_->window = window;
    link_->thread = GetCurrentThreadId();
    link_->host = host;
}

// Takes back what was handed out: Windows lets go of it here and tells those who asked that it is gone. Should
// something hold on all the same, this DLL stays until that lets go (Linger).
void Reader::Stop() {
    if (!link_) return;
    link_->closed = true;  // from here on only what Windows needs for taking them back is handed out
    link_->host = nullptr;
    HRESULT refused = S_OK;
    if (g_handed > 0) {
        UiaReturnRawElementProvider(link_->window, 0, 0, nullptr);
        HANDLE never = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        for (int i = 0; i < 200 && g_handed > 0; ++i) {
            // And again after a while: one that is only just being handed over is not known to Windows yet, and
            // taking it back then does nothing.
            if (i % 5 == 0) {
                std::vector<ComPtr<IRawElementProviderSimple>> held;
                {
                    Locked locked(link_->lock);
                    for (Thing* const thing : link_->handed) held.emplace_back(static_cast<IRawElementProviderSimple*>(thing));
                }
                refused = S_OK;
                for (const auto& thing : held)
                    if (const HRESULT hr = UiaDisconnectProvider(thing.Get()); FAILED(hr)) refused = hr;
            }
            // Questions that are on their way are let in, to hear that there is nothing any more.
            DWORD which = 0;
            if (never) CoWaitForMultipleHandles(COWAIT_DISPATCH_CALLS, 20, 1, &never, &which);
            MSG message;
            PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        }
        if (never) CloseHandle(never);
        Sleep(50);  // whoever let go of the last one is on a thread of Windows', and has a step or two to go here
    }
#ifdef TBF_TEST
    // For the test to hold on to, as a program would that does not let go when told.
    if (GetEnvironmentVariableW(L"TBF_TEST_HELD", nullptr, 0)) g_kept = Handle(link_, kWhole, link_->set).Detach();
#endif
    link_->gone = true;
    link_.reset();
    if (g_handed > 0) {
        Log(L"reader: %ld objects are still held by someone (0x%08lX), so the DLL stays until they are let go of", g_handed.load(), refused);
        HMODULE self = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&g_handed), &self)) return;
        const HANDLE thread = CreateThread(nullptr, 0, Linger, self, 0, nullptr);
#ifdef TBF_TEST
        wchar_t leak[3] = {};  // the canary: this handle, each time
        GetEnvironmentVariableW(L"TBF_TEST_LEAK", leak, ARRAYSIZE(leak));
        if (wcscmp(leak, L"22") == 0) return;
#endif
        if (thread) CloseHandle(thread);
    }
}

LRESULT Reader::Told(WPARAM number) {
    if (!link_) return 0;
    std::shared_ptr<Asked> asked;
    {
        Locked locked(link_->lock);
        const auto at = link_->open.find(number);
        if (at == link_->open.end()) return 0;
        asked = std::move(at->second);
        link_->open.erase(at);  // answered once, whoever sends the number again
    }
    Find(*link_, *asked);
    return 1;
}

LRESULT Reader::Answer(HWND window, WPARAM wParam, LPARAM lParam) {
    if (!link_ || !link_->host) return 0;
    const ComPtr<IRawElementProviderSimple> whole = Handle(link_, kWhole, link_->set);
    return whole ? UiaReturnRawElementProvider(window, wParam, lParam, whole.Get()) : 0;
}

void Reader::Renew() {
    if (link_) ++link_->set;
}

void Reader::Attend(int id, bool fresh) {
    if (!link_ || !link_->host) return;
    const bool other = fresh || id != last_ || link_->set != lastSet_;
    last_ = id;
    lastSet_ = link_->set;
    if (!other || !UiaClientsAreListening()) return;
    if (const ComPtr<IRawElementProviderSimple> thing = Handle(link_, id == kNone ? kWhole : id, link_->set))
        UiaRaiseAutomationEvent(thing.Get(), UIA_AutomationFocusChangedEventId);
}

void Reader::Say(const std::wstring& text) {
    if (!link_ || !link_->host || text.empty() || !UiaClientsAreListening()) return;
    const ComPtr<IRawElementProviderSimple> whole = Handle(link_, kWhole, link_->set);
    if (!whole) return;
    const BSTR said = Text(text), about = SysAllocString(L"TaskbarFolders.Panel");
    UiaRaiseNotificationEvent(whole.Get(), NotificationKind_ActionCompleted, NotificationProcessing_ImportantMostRecent, said, about);
    SysFreeString(said);
    SysFreeString(about);
}

long Reader::Handed() {
    return g_handed;
}

}  // namespace tbf::reader
