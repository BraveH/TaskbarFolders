// What the panel tells screen readers (reader.h).
#include <algorithm>

#include "../common/words.h"
#include "panelwindow.h"

using tbf::words::Say;

namespace tbf::panel {

std::wstring Panel::Title() {
    if (!open_) return L"Taskbar Folders";
    const Page& page = Current();
    if (menu_.Shown()) return Say(L"Menu of {0}", {asked_.index >= 0 && asked_.index < ItemCount() ? page.folder->items[asked_.index].name : page.folder->name});
    if (page.kind == Kind::Question) return page.folder->name + L". " + Question();
    if (page.kind == Kind::Results) return search_.text + L", " + words::Count(L"{0} result|{0} results", ItemCount());
    return page.folder->name + L", " + words::Count(L"{0} item|{0} items", ItemCount());
}

std::vector<int> Panel::Elements() {
    std::vector<int> all;
    if (!open_) return all;
    if (menu_.Shown()) {
        for (size_t i = 0; i < menu_.Rows().size(); ++i)
            if (menu_.Rows()[i].kind != rows::Row::Kind::Line) all.push_back(kRows + static_cast<int>(i));
        return all;
    }
    const Page& page = Current();
    const auto part = [&all](Part which) { all.push_back(kParts + static_cast<int>(which)); };
    if (pages_.size() > 1 && page.kind == Kind::Folder) part(Part::Back);
    if (page.kind == Kind::Question) {
        part(Part::None);  // the question itself
        for (const Part which : {Part::Check, Part::Open, Part::Cancel}) part(which);
        return all;
    }
    for (int i = 0; i < ItemCount(); ++i) all.push_back(i);
    if (page.kind == Kind::Folder) {
        part(noticeAction_ ? Part::Action : Part::Search);
        if (!noticeAction_) part(Part::Settings), part(Part::Keep);
    }
    return all;
}

bool Panel::Describe(int id, reader::Element& element) {
    if (id == reader::kWhole) {
        element.role = reader::Role::Whole;
        element.name = Title();
        if (!open_) return true;
        const Page& page = Current();
        element.at = OnScreen(page, {0, 0, page.layout.width, page.layout.bodyHeight});
        return true;
    }
    if (!open_) return false;
    if (menu_.Shown()) {
        const int at = id - kRows;
        if (at < 0 || at >= static_cast<int>(menu_.Rows().size())) return false;
        const rows::Row& row = menu_.Rows()[at];
        element.role = row.kind == rows::Row::Kind::Title ? reader::Role::Text : reader::Role::Row;
        element.name = row.text;
        element.at = menu_.Area(at);
        return true;
    }
    const Page& page = Current();
    if (id >= 0 && id < ItemCount()) {
        const Item& item = page.folder->items[id];
        const Box cell = page.layout.Cell(id, page.scroll);
        element.role = reader::Role::Item;
        element.name = item.note.empty() ? item.name : item.name + L", " + item.note;
        if (item.isFolder) element.kind = Say(L"folder");
        if (id < static_cast<int>(page.running.size()) && page.running[id])
            element.status = Say(item.isFolder ? L"something in it is open" : L"is open");
        element.at = OnScreen(page, cell);
        const float middle = (cell.top + cell.bottom) / 2, across = (cell.left + cell.right) / 2;
        element.seen = middle >= page.layout.gridTop && middle < page.layout.gridTop + page.layout.GridHeight() && across >= 0 &&
                       across < page.layout.width;
        element.selected = page.selected == id;
        element.place = id + 1;
        element.of = ItemCount();
        return true;
    }
    const Part part = static_cast<Part>(id - kParts);
    const Asking ask = AskingFor();
    element.role = reader::Role::Button;
    Box box = {};
    switch (part) {
        case Part::None:
            if (page.kind != Kind::Question) return false;
            element.role = reader::Role::Text;
            element.name = Question();
            box = ask.question;
            break;
        case Part::Back:
            if (pages_.size() < 2 || page.kind != Kind::Folder) return false;
            element.name = Say(L"Back to {0}", {pages_[pages_.size() - 2].folder->name});
            box = BackBox();
            break;
        case Part::Search:
            element.name = Say(L"Search in {0}", {page.folder->name});
            box = Painter::SearchButton(page.layout);
            break;
        case Part::Settings:
            if (page.kind != Kind::Folder || noticeAction_) return false;
            element.name = Say(L"Edit folder\x2026");
            box = Painter::SettingsButton(page.layout);
            break;
        case Part::Keep:
            if (page.kind != Kind::Folder || noticeAction_) return false;
            element.role = reader::Role::Check;
            element.name = Say(L"Keep open");
            element.ticked = kept_;
            box = Painter::KeepButton(page.layout);
            break;
        case Part::Action:
            if (!noticeAction_) return false;
            element.name = noticeAction_;
            box = painter_.ActionButton(noticeAction_, page.layout);
            break;
        case Part::Check:
            element.role = reader::Role::Check;
            element.name = Say(L"Don't ask again for this folder");
            element.ticked = ticked_;
            box = ask.check;
            break;
        case Part::Open:
            element.name = Say(L"Open all");
            box = ask.open;
            break;
        case Part::Cancel:
            element.name = Say(L"Cancel");
            box = ask.cancel;
            break;
        default: return false;
    }
    element.at = OnScreen(page, box);
    return true;
}

int Panel::Focused() {
    if (!open_) return reader::kNone;
    if (menu_.Shown()) return menu_.Picked() >= 0 ? kRows + menu_.Picked() : reader::kNone;
    if (Current().kind == Kind::Question) return kParts + static_cast<int>(focus_);
    return Current().selected >= 0 && Current().selected < ItemCount() ? Current().selected : reader::kNone;
}

int Panel::At(POINT screen) {
    if (!open_) return reader::kNone;
    if (menu_.Shown()) return menu_.RowAt(screen) >= 0 ? kRows + menu_.RowAt(screen) : reader::kNone;
    ScreenToClient(window_, &screen);
    const POINTF point = PagePoint(MAKELPARAM(screen.x, screen.y));
    if (const Part part = PartAt(point); part != Part::None) return kParts + static_cast<int>(part);
    const int item = Current().layout.ItemAt(point.x, point.y, Current().scroll);
    return item >= 0 ? item : reader::kNone;
}

void Panel::Choose(int id) {
    if (!open_) return;
    if (menu_.Shown()) return menu_.Pick(id - kRows);
    if (id >= 0 && id < ItemCount()) return Select(id);
    const Part part = static_cast<Part>(id - kParts);
    if (Current().kind == Kind::Question && (part == Part::Check || part == Part::Open || part == Part::Cancel)) {
        focus_ = part;
        Repaint();
        Attend();
    }
}

void Panel::Use(int id) {
    PostMessageW(window_, kUseMessage, id, generation_);
}

}  // namespace tbf::panel
