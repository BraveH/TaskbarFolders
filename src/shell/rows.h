// The rows of a menu, and where they are: as the panel has its menus, or as the Dock of RustyFiles does, whose numbers
// (rf-win/src/dock/appmenu.rs there) these are. In units, from the corner of the bubble.
#pragma once
#include <windows.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "signs.h"

namespace tbf::panel {

enum MenuCommand {
    kMenuOpen = 1, kMenuRunAsAdmin, kMenuShow, kMenuProperties, kMenuEdit, kMenuOpenAll, kMenuExplore, kMenuRename, kMenuRemove, kMenuClose, kMenuEnd,
    kMenuEntries = 100  // and on: those of the program's own list
};

}  // namespace tbf::panel

namespace tbf::rows {

struct Row {
    enum class Kind { Entry, Title, Line } kind = Kind::Entry;
    int command = 0;
    std::wstring text;
    Sign sign = Sign::None;
    std::wstring picture;  // a PNG, in place of the sign
    bool strong = false;
};
struct Section {  // of a program's own list: its tasks, its recent files
    std::wstring title;
    std::vector<Row> entries;
};

struct Style {
    float pad;                // between the bubble's edge and the rows
    float row, title, line;   // how tall they are
    float side;               // from the rows' ends to a line's
    float inset, between;     // from a row's end to its picture, and from there to its text
    float corner, rowCorner;
    float gap;                // to the icon it belongs to
    float least, most;        // how wide it may be; the same twice: always that
};
constexpr Style kPanels = {5.0f, 30.0f, 26.0f, 9.0f, 7.0f, 9.0f, 10.0f, 10.0f, 5.0f, 0.0f, 176.0f, 360.0f};
constexpr Style kDocks = {6.0f, 32.0f, 26.0f, 9.0f, 6.0f, 10.0f, 10.0f, 8.0f, 8.0f, 8.0f, 272.0f, 272.0f};
constexpr float kPicture = 18.0f, kSign = 16.0f;  // the sign in the middle of where a picture would be

inline float HeightOf(const Row& row, const Style& style) {
    return row.kind == Row::Kind::Title ? style.title : row.kind == Row::Kind::Line ? style.line : style.row;
}

inline float Height(const std::vector<Row>& rows, const Style& style) {
    float height = 2 * style.pad;
    for (const Row& row : rows) height += HeightOf(row, style);
    return height;
}

// A program's own list above what is always there, a line between any two parts. As much of the list as there is room for:
// its end goes first.
inline std::vector<Row> Compose(std::vector<Section> sections, const std::vector<Row>& always, const Style& style, float room) {
    for (;;) {
        std::vector<Row> all;
        for (const Section& section : sections) {
            if (section.entries.empty()) continue;
            if (!all.empty()) all.push_back({Row::Kind::Line});
            if (!section.title.empty()) all.push_back({Row::Kind::Title, 0, section.title});
            all.insert(all.end(), section.entries.begin(), section.entries.end());
        }
        if (!all.empty() && !always.empty()) all.push_back({Row::Kind::Line});
        all.insert(all.end(), always.begin(), always.end());
        while (!sections.empty() && sections.back().entries.empty()) sections.pop_back();
        if (sections.empty() || Height(all, style) <= room) return all;
        sections.back().entries.pop_back();
    }
}

// The entry at that height, or -1.
inline int At(const std::vector<Row>& rows, const Style& style, float y) {
    float top = style.pad;
    for (size_t i = 0; i < rows.size(); ++i) {
        const float bottom = top + HeightOf(rows[i], style);
        if (y >= top && y < bottom) return rows[i].kind == Row::Kind::Entry ? static_cast<int>(i) : -1;
        top = bottom;
    }
    return -1;
}

inline float TopOf(const std::vector<Row>& rows, const Style& style, int index) {
    float top = style.pad;
    for (int i = 0; i < index && i < static_cast<int>(rows.size()); ++i) top += HeightOf(rows[i], style);
    return top;
}

// The next entry up or down, from the other end again after the last; from none, the first that way.
inline int Next(const std::vector<Row>& rows, int from, bool down) {
    const int count = static_cast<int>(rows.size());
    int at = from >= 0 ? from : down ? count - 1 : 0;
    for (int i = 0; i < count; ++i) {
        at = (at + (down ? 1 : count - 1)) % count;
        if (rows[at].kind == Row::Kind::Entry) return at;
    }
    return -1;
}

// The next one that begins with a letter, and whether it is the only one.
inline std::pair<int, bool> Beginning(const std::vector<Row>& rows, int from, wchar_t letter) {
    const int count = static_cast<int>(rows.size());
    int found = -1, alike = 0;
    for (int i = 1; i <= count; ++i) {
        const int at = (from + i) % count;
        const Row& row = rows[at];
        if (row.kind != Row::Kind::Entry || row.text.empty() || CompareStringOrdinal(row.text.c_str(), 1, &letter, 1, TRUE) != CSTR_EQUAL) continue;
        if (found < 0) found = at;
        ++alike;
    }
    return {found, alike == 1};
}

}  // namespace tbf::rows
