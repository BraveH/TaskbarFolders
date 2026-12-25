// Changes made in the panel itself: moving, renaming and removing what is in a folder. The panel makes
// them in a copy of the configuration, which it goes on showing, and has TbfOpen.exe make the same change
// in the file (open\change.h, --edit): nothing in explorer writes there.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "config.h"

namespace tbf::edit {

// A place in the configuration: a folder on the taskbar, then the item in it, the item in that, and so on.
struct Address {
    int root = -1;
    std::vector<int> steps;

    bool Any() const { return root >= 0; }
    Address Child(int index) const;
    Address Parent() const;                    // of an item, not of a folder on the taskbar
    bool Within(const Address& folder) const;  // it, or something inside it
    bool operator==(const Address& other) const { return root == other.root && steps == other.steps; }
};

const Item* At(const Config& config, const Address& address);  // null if there is nothing there

// The same as text that still finds the item when the file has changed a little since: the folder's
// identity, then each step's place and name.
constexpr wchar_t kBetween = L'\x1f';
std::wstring Text(const Config& config, const Address& address);
// The names on the way to it, its own left out: "Create, 3D". With `from`, a folder it is in, only those
// below that one: "3D", or nothing if it is right in it.
std::wstring Way(const Config& config, const Address& address, const wchar_t* between, const Address& from = {});

struct Change {
    enum class Kind { Move, Rename, Remove, PutBack, Unask, TakeOut };
    Kind kind;
    Address item;       // what is moved, renamed or removed; for Unask the folder; for TakeOut the first of what was added
    Address folder;     // Move, PutBack: where to
    int index = 0;      // in front of the one that is there now; as many as there are items: at the end. TakeOut: how many
    std::wstring name;  // Rename
};
constexpr const wchar_t* kNames[] = {L"move", L"rename", L"remove", L"putback", L"unask", L"takeout"};

// A copy with the change made, or null if it cannot be. `item`: Remove leaves the item there, PutBack
// takes it from there. `landed`: where the item is then.
std::shared_ptr<const Config> Apply(const Config& config, const Change& change, Item& item, Address& landed);

}  // namespace tbf::edit
