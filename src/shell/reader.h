// What screen readers are told of the panel: Narrator and others ask a window for its UI Automation provider.
// The panel says what there is (Host); this turns it into Windows' interfaces.
//
// Those who ask are given objects whose code is in this DLL. They are counted, and taken back before it
// leaves: see Stop.
#pragma once
#include <windows.h>

#include <memory>
#include <string>
#include <vector>

struct IRawElementProviderSimple;

namespace tbf::reader {

enum class Role { Whole, Item, Button, Check, Text, Row };  // the last: of a menu

struct Element {
    Role role = Role::Item;
    std::wstring name;
    std::wstring status;  // such as "is open"
    std::wstring kind;    // instead of what its role is called, such as "folder"
    RECT at = {};         // on the screen
    bool selected = false, ticked = false, seen = true;
    int place = 0, of = 0;  // items: 3 of 8
};

constexpr LONG kAsked = -25;  // WM_GETOBJECT's lParam when it is one of them asking (UiaRootObjectId)
constexpr UINT kAskMessage = WM_APP + 15;  // sent to the panel by an object that was handed out: Told
constexpr int kNone = -1, kWhole = -2;  // instead of an element's number

class Host {
public:
    virtual ~Host() = default;
    virtual std::wstring Title() = 0;
    virtual std::vector<int> Elements() = 0;  // in the order they are read
    virtual bool Describe(int id, Element& element) = 0;
    virtual int Focused() = 0;  // what the keyboard is on, or kNone
    virtual int At(POINT screen) = 0;
    virtual void Choose(int id) = 0;  // as the arrow keys do
    virtual void Use(int id) = 0;     // as a click does
};

struct Link;

class Reader {
public:
    ~Reader() { Stop(); }
    void Start(HWND window, Host* host);
    void Stop();
    LRESULT Answer(HWND window, WPARAM wParam, LPARAM lParam);  // WM_GETOBJECT
    LRESULT Told(WPARAM number);                                // kAskMessage
    void Shown() { Attend(kNone, true); }                     // a folder has been opened
    // What the keyboard is on now; said if it is something else than before. `fresh`: said anyway.
    void Attend(int id, bool fresh = false);
    void Renew();  // the elements are others now: those handed out are of no use any more
    void Say(const std::wstring& text);  // something has been done

    static long Handed();  // objects not given back yet
#ifdef TBF_TEST
    static IRawElementProviderSimple* Kept();  // one that was held on to while the panel left, if asked for
#endif

private:
    std::shared_ptr<Link> link_;
    int last_ = kNone;
    unsigned lastSet_ = 0;
};

}  // namespace tbf::reader
