#include "edit.h"

#include <algorithm>

namespace tbf::edit {
namespace {

Item* Find(Config& config, const Address& address) {
    return const_cast<Item*>(At(config, address));
}

// The pictures of these folders are made from what is inside, which has changed: drawn by the panel from
// the items themselves until Settings makes new ones.
void ForgetPictures(Config& config, const Address& from) {
    for (Address at = from; at.Any(); at = at.steps.empty() ? Address() : at.Parent())
        if (Item* const folder = Find(config, at); folder && !folder->ownPicture && folder->live.empty())
            folder->icon.clear();
}

}  // namespace

Address Address::Child(int index) const {
    Address child = *this;
    child.steps.push_back(index);
    return child;
}

Address Address::Parent() const {
    Address parent = *this;
    if (!parent.steps.empty()) parent.steps.pop_back();
    return parent;
}

bool Address::Within(const Address& folder) const {
    return root == folder.root && steps.size() >= folder.steps.size() &&
           std::equal(folder.steps.begin(), folder.steps.end(), steps.begin());
}

const Item* At(const Config& config, const Address& address) {
    if (address.root < 0 || address.root >= static_cast<int>(config.folders.size())) return nullptr;
    const Item* at = &config.folders[address.root];
    for (const int step : address.steps) {
        if (step < 0 || step >= static_cast<int>(at->items.size())) return nullptr;
        at = &at->items[step];
    }
    return at;
}

std::wstring Text(const Config& config, const Address& address) {
    if (!At(config, address)) return L"";
    std::wstring text = config.folders[address.root].appId;
    const Item* at = &config.folders[address.root];
    for (const int step : address.steps) {
        at = &at->items[step];
        text += kBetween + std::to_wstring(step) + L"|" + at->name;
    }
    return text;
}

std::wstring Way(const Config& config, const Address& address, const wchar_t* between, const Address& from) {
    if (!At(config, address) || address.steps.empty()) return L"";
    const Item* at = &config.folders[address.root];
    std::wstring way = from.Any() ? L"" : at->name;
    for (size_t i = 0; i + 1 < address.steps.size(); ++i) {
        at = &at->items[address.steps[i]];
        if (from.Any() && i < from.steps.size()) continue;
        if (!way.empty()) way += between;
        way += at->name;
    }
    return way;
}

std::shared_ptr<const Config> Apply(const Config& config, const Change& change, Item& item, Address& landed) {
    const auto edited = std::make_shared<Config>(config);
    if (change.kind == Change::Kind::PutBack) {
        Item* const folder = Find(*edited, change.folder);
        if (!folder || !folder->isFolder || !folder->live.empty()) return nullptr;
        const int size = static_cast<int>(folder->items.size());
        const int at = change.index < 0 || change.index > size ? size : change.index;
        folder->items.insert(folder->items.begin() + at, item);
        HandDown(*folder);
        ForgetPictures(*edited, change.folder);
        landed = change.folder.Child(at);
        return edited;
    }
    Item* const source = Find(*edited, change.item);
    if (!source) return nullptr;
    landed = change.item;
    if (change.kind == Change::Kind::Unask) return source->unasked = true, edited;
    if (change.item.steps.empty()) return nullptr;  // folders on the taskbar are Settings' business
    if (change.kind == Change::Kind::Rename) return source->name = change.name, edited;

    Item taken = *source;
    const Address home = change.item.Parent();
    std::vector<Item>& from = Find(*edited, home)->items;
    const int was = change.item.steps.back();
    if (change.kind == Change::Kind::TakeOut) {
        if (change.index < 1 || change.index > static_cast<int>(from.size()) - was) return nullptr;
        from.erase(from.begin() + was, from.begin() + was + change.index);
        ForgetPictures(*edited, home);
        landed = home;
        return edited;
    }
    if (change.kind == Change::Kind::Remove) {
        from.erase(from.begin() + was);
        ForgetPictures(*edited, home);
        item = std::move(taken);
        landed = home;
        return edited;
    }
    Item* const folder = Find(*edited, change.folder);
    // Not into itself, nor into where the disk decides what there is.
    if (!folder || !folder->isFolder || !folder->live.empty() || change.folder.Within(change.item)) return nullptr;
    const int size = static_cast<int>(folder->items.size());
    int at = change.index < 0 || change.index > size ? size : change.index;
    ForgetPictures(*edited, home);
    ForgetPictures(*edited, change.folder);
    if (change.folder == home) {
        if (at > was) --at;
        from.erase(from.begin() + was);
        from.insert(from.begin() + at, std::move(taken));
        landed = home.Child(at);
        return edited;
    }
    // Into a folder further down in the same one: taken out first, or the insertion could be undone by
    // the ones after it moving up.
    folder->items.insert(folder->items.begin() + at, std::move(taken));
    HandDown(*folder);
    landed = change.folder.Child(at);
    // Where the item goes back to is worked out before its old place closes.
    Address source_ = change.item;
    if (home.Within(change.folder) && home.steps.size() > change.folder.steps.size() &&
        home.steps[change.folder.steps.size()] >= at)
        ++source_.steps[change.folder.steps.size()];  // the way there has moved along by the insertion
    std::vector<Item>& old = Find(*edited, source_.Parent())->items;
    old.erase(old.begin() + was);
    // The way to the new place may have led past the old one, which is closed now.
    if (change.folder.Within(home) && change.folder.steps.size() > home.steps.size() &&
        landed.steps[home.steps.size()] > was)
        --landed.steps[home.steps.size()];
    return edited;
}

}  // namespace tbf::edit
