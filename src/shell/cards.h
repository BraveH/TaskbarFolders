// Where the pictures of a program's windows go in the preview: as Windows' taskbar has them, or as the Dock of RustyFiles
// does, whose arithmetic (rf-win\src\dock\preview.rs there) this follows. In units, from the corner of the bubble.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "layout.h"

namespace tbf::cards {

struct Style {
    float edge;         // between the bubble's edge and the cards
    float between;      // the cards
    float wide, least;  // a card
    float head, middle; // of it, with the icon, the title and the close button on that line
    float side, foot;   // around the picture
    float inset, end;   // to the icon from the card's left, and to the close button's middle from its right
    float gap;          // to the icon's cell
    float corner, cardCorner;
};
constexpr Style kPanels = {8.0f, 4.0f, 200.0f, 112.0f, 30.0f, 15.0f, 8.0f, 8.0f, 8.0f, 16.0f, 2.0f, 10.0f, 6.0f};
constexpr Style kDocks = {4.0f, 4.0f, 196.0f, 196.0f, 31.0f, 17.0f, 3.0f, 3.0f, 6.0f, 17.0f, 7.0f, 8.0f, 7.0f};
constexpr float kPicture = 112.0f;  // how tall a picture may be on the panel's
constexpr int kMostAcross = 6, kMostRows = 3;  // on the Dock's

struct Shape {  // a window's, in any unit; nothing if it is not known
    long width = 0, height = 0;
};
struct Card {
    Box all, picture;
};
struct Sheet {
    float width = 0, height = 0;
    std::vector<Card> cards;  // for as many windows as there is room for
};

// In one row, narrower when there are many.
inline Sheet InARow(size_t windows, float roomWide) {
    const Style& style = kPanels;
    Sheet sheet;
    const float room = roomWide - 2 * style.edge;
    const size_t most = (std::max)(1, static_cast<int>((room + style.between) / (style.least + style.between)));
    const size_t count = (std::min)(windows, most);
    if (!count) return sheet;
    const float wide = (std::min)(style.wide, (room - (count - 1) * style.between) / count);
    for (size_t i = 0; i < count; ++i) {
        const float left = style.edge + i * (wide + style.between), top = style.edge;
        sheet.cards.push_back({{left, top, left + wide, top + style.head + kPicture + style.foot},
                               {left + style.side, top + style.head, left + wide - style.side, top + style.head + kPicture}});
    }
    sheet.width = sheet.cards.back().all.right + style.edge;
    sheet.height = sheet.cards.back().all.bottom + style.edge;
    return sheet;
}

// In rows that are as full as each other, each as tall as its tallest picture. `size` is what the Dock's user has set for its
// previews, 1 as it comes.
inline Sheet AsOnTheDock(const std::vector<Shape>& windows, float roomWide, float roomTall, float size) {
    const Style& style = kDocks;
    Sheet sheet;
    if (windows.empty()) return sheet;
    const float wide = std::round(style.wide * (std::clamp)(size, 0.6f, 2.0f)), across = wide - 2 * style.side;
    const int fit = (std::clamp)(static_cast<int>((roomWide - 2 * style.edge + style.between) / (wide + style.between)), 1, kMostAcross);
    const int count = (std::min)(static_cast<int>(windows.size()), fit * kMostRows);
    const int rows = (count + fit - 1) / fit, columns = (count + rows - 1) / rows;
    const float lowest = std::round(across / 3.0f);
    std::vector<float> tall(rows, lowest);
    for (int i = 0; i < count; ++i) {
        const Shape& shape = windows[i];
        const float ratio = shape.width > 0 && shape.height > 0 ? static_cast<float>(shape.height) / shape.width : 0.625f;
        float& row = tall[i / columns];
        row = (std::max)(row, std::round(across * (std::clamp)(ratio, 1.0f / 3.0f, 1.1f)));
    }
    const auto whole = [&](float cap) {
        float height = 2 * style.edge + (rows - 1) * style.between;
        for (const float row : tall) height += (std::min)(row, cap) + style.head + style.foot;
        return height;
    };
    float cap = *std::max_element(tall.begin(), tall.end());
    while (cap > lowest && whole(cap) > roomTall) cap -= 1.0f;

    const float full = columns * wide + (columns - 1) * style.between;
    float top = style.edge;
    for (int row = 0; row < rows; ++row) {
        const int here = (std::min)(columns, count - row * columns);
        const float picture = (std::min)(tall[row], cap);
        float left = style.edge + (full - here * wide - (here - 1) * style.between) / 2;
        for (int i = 0; i < here; ++i, left += wide + style.between)
            sheet.cards.push_back({{left, top, left + wide, top + style.head + picture + style.foot},
                                   {left + style.side, top + style.head, left + wide - style.side, top + style.head + picture}});
        top += style.head + picture + style.foot + style.between;
    }
    sheet.width = full + 2 * style.edge;
    sheet.height = whole(cap);
    return sheet;
}

}  // namespace tbf::cards
