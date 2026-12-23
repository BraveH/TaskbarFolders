// Size and arithmetic of one folder's page of the panel. Everything here is in device-independent pixels;
// the panel multiplies by the scale of the monitor it opens on, so it follows the Windows
// scaling setting.
#pragma once
#include <cmath>

namespace tbf {

namespace metrics {
constexpr float kIcon = 24.0f;  // the taskbar's own icon size: 24 px at 100%, 36 px at 150%
constexpr float kCellWidth = 84.0f;
constexpr float kCellHeight = 66.0f;
constexpr float kIconTop = 9.0f;
constexpr float kLabelTop = 39.0f;
constexpr float kLabelHeight = 19.0f;
constexpr float kPadding = 12.0f;
constexpr float kHeader = 38.0f;  // the folder's name, and the way back
constexpr float kFooter = 8.0f;
constexpr float kPager = 22.0f;      // the footer where there are dots for the pages
constexpr float kDotStride = 14.0f;  // from one dot to the next, where they all fit
constexpr float kMinWidth = 208.0f;
constexpr float kRadius = 12.0f;
constexpr float kCalloutHeight = 11.0f;
constexpr float kCalloutHalfWidth = 13.0f;
constexpr float kShadow = 16.0f;       // room left around the panel for its shadow
constexpr float kShadowBelow = 4.0f;   // less below: the taskbar is just under the callout
constexpr float kGap = 4.0f;           // between the callout and the pin's button
constexpr float kScreenMargin = 8.0f;  // between the panel and the screen's edges
constexpr float kScrollbarWidth = 5.0f;
constexpr float kScrollbarReach = 14.0f;  // how far in from the right edge a press counts as on it
constexpr float kButtonWidth = 44.0f;     // Windows 11 taskbar button
constexpr float kButtonHeight = 48.0f;
}  // namespace metrics

inline float Between(float value, float low, float high) {
    return value < low ? low : (value > high ? high : value);
}

struct Box {
    float left, top, right, bottom;
    bool Has(float x, float y) const { return x >= left && x < right && y >= top && y < bottom; }
};

// A folder that is larger than its panel either scrolls, or is cut into pages that slide sideways.
// `scroll` is how far along it is either way: down for the one, across for the other.
struct Layout {
    int items = 0, columns = 1, rows = 1, visibleRows = 1;
    int pages = 1;  // above 1 only in a paged layout
    bool paged = false;
    float width = 0, bodyHeight = 0, height = 0;  // height includes the callout
    float gridLeft = 0, gridTop = 0;

    bool Scrolls() const { return !paged && rows > visibleRows; }  // there is a scrollbar
    bool Pages() const { return pages > 1; }                        // there are dots
    int PerPage() const { return columns * visibleRows; }
    float GridHeight() const { return visibleRows * metrics::kCellHeight; }
    float MaxScroll() const {
        return paged ? (pages - 1) * width : (rows - visibleRows) * metrics::kCellHeight;
    }
    // The page most in view, and the scroll that shows a page squarely.
    int PageAt(float scroll) const {
        return paged ? static_cast<int>(Between(std::floor(scroll / width + 0.5f), 0.0f, pages - 1.0f)) : 0;
    }
    float ScrollOf(int page) const { return Between(static_cast<float>(page), 0.0f, pages - 1.0f) * width; }
    float ThumbHeight() const { return Between(GridHeight() * visibleRows / rows, 24.0f, GridHeight()); }
    float ThumbTop(float scroll) const {
        return gridTop + (Scrolls() ? (GridHeight() - ThumbHeight()) * scroll / MaxScroll() : 0.0f);
    }
    bool OnScrollbar(float x, float y) const {
        return Scrolls() && x >= width - metrics::kScrollbarReach && x < width && y >= gridTop &&
               y < gridTop + GridHeight();
    }
    Box Cell(int item, float scroll) const {
        float left = gridLeft + (item % columns) * metrics::kCellWidth, top = gridTop;
        if (paged) {
            left += (item / PerPage()) * width - scroll;
            top += (item % PerPage()) / columns * metrics::kCellHeight;
        } else {
            top += (item / columns) * metrics::kCellHeight - scroll;
        }
        return {left, top, left + metrics::kCellWidth, top + metrics::kCellHeight};
    }
    // The items that may be in view: from `first` up to but not including `last`.
    void InView(float scroll, int& first, int& last) const {
        if (paged) {
            first = static_cast<int>(scroll / width) * PerPage();
            if (first < 0) first = 0;
            last = first + 2 * PerPage();  // a slide shows parts of two pages
        } else {
            first = static_cast<int>(scroll / metrics::kCellHeight) * columns;
            last = first + (visibleRows + 1) * columns;
        }
        if (last > items) last = items;
    }
    // The item under a point of the panel, or -1.
    int ItemAt(float x, float y, float scroll) const {
        int before = 0;  // items on the pages before the one under the point
        if (paged) {
            if (x < 0 || x >= width || x + scroll < 0) return -1;
            const int page = static_cast<int>((x + scroll) / width);
            x += scroll - page * width;
            before = page * PerPage();
        }
        x -= gridLeft;
        y -= gridTop;
        if (x < 0 || x >= columns * metrics::kCellWidth || y < 0 || y >= GridHeight()) return -1;
        const float down = paged ? y : y + scroll;
        const int item = before + static_cast<int>(down / metrics::kCellHeight) * columns +
                         static_cast<int>(x / metrics::kCellWidth);
        return item < items ? item : -1;
    }
    // The scroll that brings an item wholly into view, moving as little as possible.
    float Reveal(int item, float scroll) const {
        if (paged) return ScrollOf(item / PerPage());
        const float top = (item / columns) * metrics::kCellHeight;
        if (top < scroll) return top;
        if (top + metrics::kCellHeight > scroll + GridHeight()) return top + metrics::kCellHeight - GridHeight();
        return scroll;
    }
    // The dot of a page. With many pages they draw closer together rather than run off the panel.
    float DotStride() const {
        const float fits = (width - 24.0f) / pages;
        return fits < metrics::kDotStride ? fits : metrics::kDotStride;
    }
    float DotX(int page) const { return width / 2 + (page - (pages - 1) / 2.0f) * DotStride(); }
    float DotY() const { return gridTop + GridHeight() + metrics::kPager / 2; }
    // The page whose dot is under a point, or -1.
    int DotAt(float x, float y) const {
        if (!Pages() || std::fabs(y - DotY()) > metrics::kPager / 2) return -1;
        const float from = DotX(0) - DotStride() / 2;
        const int page = static_cast<int>(std::floor((x - from) / DotStride()));
        return page >= 0 && page < pages ? page : -1;
    }
};

// Where the pin's button is, given what the taskbar says of a click (the button's top left corner).
// Opened from the keyboard it may say nothing of use, and a point that is not on the bar would put the
// panel out of sight: then the bar's own top, and its middle if the point is not along it either. A bar
// that is tucked away counts where it will come up. Only for a bar along the bottom.
inline POINT OnBar(POINT at, const RECT& bar, const RECT& screen, LONG button) {
    const LONG tall = bar.bottom - bar.top, wide = bar.right - bar.left;
    if (tall <= 0 || wide <= tall || bar.bottom < (screen.top + screen.bottom) / 2) return at;
    const LONG top = bar.top < screen.bottom - tall ? bar.top : screen.bottom - tall;
    if (at.y < top - 8 || at.y >= top + tall) at.y = top;
    if (at.x + button / 2 < bar.left || at.x + button / 2 > bar.right) at.x = (bar.left + bar.right - button) / 2;
    return at;
}

struct Limits {
    float monitorWidth, monitorHeight;
    float roomAbove;  // between the top of the monitor and the pin
    float widthShare, heightShare;
    int maxColumns = 0, maxRows = 0;  // the folder's own limits, instead of the shares; 0 = none
    bool paged = false;
};

// The room below the grid.
inline float Footer(const Limits& limits) {
    return limits.paged ? metrics::kPager : metrics::kFooter;
}

// The widest and tallest the panel may be. A folder limited to so many columns or rows is bounded by
// those, and then only by the monitor.
inline float WidthLimit(const Limits& limits) {
    float width = limits.monitorWidth * limits.widthShare;
    if (limits.maxColumns > 0) {
        width = limits.maxColumns * metrics::kCellWidth + 2 * metrics::kPadding;
        const float screen = limits.monitorWidth - 2 * metrics::kScreenMargin;
        if (width > screen) width = screen;
    }
    return width < metrics::kMinWidth ? metrics::kMinWidth : width;
}

inline float HeightLimit(const Limits& limits) {
    const float around = metrics::kHeader + Footer(limits) + metrics::kCalloutHeight;
    const float least = around + metrics::kCellHeight;
    const float height = limits.maxRows > 0 ? around + limits.maxRows * metrics::kCellHeight
                                            : limits.monitorHeight * limits.heightShare;
    return Between(height, least, limits.roomAbove > least ? limits.roomAbove : least);
}

// A roughly square grid, four wide at least when there are four items (or the folder's own column
// count), kept within its limits. It widens before it scrolls or takes a second page.
inline Layout LayoutFor(int items, int fixedColumns, const Limits& limits) {
    using namespace metrics;
    int fitColumns = static_cast<int>(Between((WidthLimit(limits) - 2 * kPadding) / kCellWidth, 1.0f, 1000.0f));
    // The panel has a least width of its own, wider than one column: that is no licence for more.
    if (limits.maxColumns > 0 && fitColumns > limits.maxColumns) fitColumns = limits.maxColumns;
    const int fitRows = static_cast<int>(
        Between((HeightLimit(limits) - kHeader - Footer(limits) - kCalloutHeight) / kCellHeight, 1.0f, 1000.0f));

    Layout layout;
    layout.items = items;
    int columns = fixedColumns;
    if (columns <= 0) {
        columns = static_cast<int>(std::ceil(std::sqrt(static_cast<float>(items))));
        if (columns < 4) columns = items < 4 ? items : 4;
        const int needed = (items + fitRows - 1) / fitRows;  // with fewer columns it would scroll
        if (columns < needed) columns = needed;
    } else if (columns > items) {
        columns = items;
    }
    layout.columns = columns > fitColumns ? fitColumns : (columns < 1 ? 1 : columns);
    layout.rows = items > 0 ? (items + layout.columns - 1) / layout.columns : 1;
    layout.visibleRows = layout.rows < fitRows ? layout.rows : fitRows;
    layout.paged = limits.paged;
    if (layout.paged && layout.rows > layout.visibleRows)
        layout.pages = (layout.rows + layout.visibleRows - 1) / layout.visibleRows;

    const float grid = layout.columns * kCellWidth;
    layout.width = grid + 2 * kPadding < kMinWidth ? kMinWidth : grid + 2 * kPadding;
    layout.gridLeft = (layout.width - grid) / 2;
    layout.gridTop = kHeader;
    layout.bodyHeight = layout.gridTop + layout.GridHeight() + (layout.Pages() ? kPager : kFooter);
    layout.height = layout.bodyHeight + kCalloutHeight;
    return layout;
}

}  // namespace tbf
