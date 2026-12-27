// Size and arithmetic of one folder's page of the panel. Everything here is in device-independent pixels;
// the panel multiplies by the scale of the monitor it opens on, so it follows the Windows
// scaling setting. It runs left to right throughout: in a language written the other way the panel turns
// it round where it draws and where it takes the pointer (Panel::PagePoint, Painter).
#pragma once
#include <cmath>

#include "fill.h"

namespace tbf {

namespace metrics {
constexpr float kIcon = 24.0f;  // the taskbar's own icon size: 24 px at 100%, 36 px at 150%
constexpr float kCellWidth = 84.0f;
constexpr float kCellHeight = 66.0f;
constexpr float kIconTop = 9.0f;
constexpr float kLabelGap = 6.0f;      // between an icon and its name
constexpr float kMarkOut = 6.0f;       // how far a plate or a frame around an icon goes past it
constexpr float kLabelHeight = 19.0f;
constexpr float kSecondLine = 15.0f;   // more for each further line under an icon
constexpr float kLiveIcon = 40.0f;     // files are told apart by their pictures, which need the room
constexpr float kPadding = 12.0f;
constexpr float kHeader = 38.0f;  // the folder's name, and the way back
constexpr float kFooter = 8.0f;
constexpr float kPager = 22.0f;      // the footer where there are dots for the pages
constexpr float kDotStride = 14.0f;  // from one dot to the next, where they all fit
constexpr float kMinWidth = 208.0f;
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

// The edge of the screen the taskbar is along. The panel opens away from it, its callout towards it.
enum class Side { Bottom, Top, Left, Right };
inline bool Upright(Side side) { return side == Side::Left || side == Side::Right; }  // a bar down the side

// What a page's picture has around the body: room for the shadow, and the callout on the bar's side.
inline Box Around(Side side) {
    using namespace metrics;
    Box around = {kShadow, kShadow, kShadow, kShadow};
    (side == Side::Bottom ? around.bottom : side == Side::Top ? around.top : side == Side::Left ? around.left : around.right) =
        kCalloutHeight + kShadowBelow;
    return around;
}

// A folder that is larger than its panel either scrolls, or is cut into pages that slide sideways.
// `scroll` is how far along it is either way: down for the one, across for the other. Where the rows are filled from the
// lowest up it begins at the bottom and goes up, so that at 0 the first items are always in view.
struct Layout {
    int items = 0, columns = 1, rows = 1, visibleRows = 1;
    int pages = 1;  // above 1 only in a paged layout
    bool paged = false;
    Filling fill;
    float width = 0, bodyHeight = 0;
    float gridLeft = 0, gridTop = 0;
    float cellHeight = metrics::kCellHeight, icon = metrics::kIcon;

    bool Scrolls() const { return !paged && rows > visibleRows; }  // there is a scrollbar
    bool Pages() const { return pages > 1; }                        // there are dots
    int PerPage() const { return columns * visibleRows; }
    float GridHeight() const { return visibleRows * cellHeight; }
    float LabelTop() const { return metrics::kIconTop + icon + metrics::kLabelGap; }  // in a cell
    float MaxScroll() const {
        return paged ? (pages - 1) * width : (rows - visibleRows) * cellHeight;
    }
    // The page most in view, and the scroll that shows a page squarely.
    int PageAt(float scroll) const {
        return paged ? static_cast<int>(Between(std::floor(scroll / width + 0.5f), 0.0f, pages - 1.0f)) : 0;
    }
    float ScrollOf(int page) const { return Between(static_cast<float>(page), 0.0f, pages - 1.0f) * width; }

    // Of a folder that scrolls: how much of it is above what is in view. The same again gives the scroll for that.
    bool Rises() const { return fill.upward && !paged; }
    float Above(float scroll) const { return Rises() ? MaxScroll() - scroll : scroll; }
    float ThumbHeight() const { return Between(GridHeight() * visibleRows / rows, 24.0f, GridHeight()); }
    float ThumbTop(float scroll) const {
        return gridTop + (Scrolls() ? (GridHeight() - ThumbHeight()) * Above(scroll) / MaxScroll() : 0.0f);
    }
    bool OnScrollbar(float x, float y) const {
        return Scrolls() && x >= width - metrics::kScrollbarReach && x < width && y >= gridTop &&
               y < gridTop + GridHeight();
    }

    // The items are in lines, which are rows or columns. A page is filled before the next one is begun, and a folder that
    // scrolls has its columns filled as if it were in pages below each other: what comes first is in view first.
    int PerLine() const { return fill.columns ? visibleRows : columns; }
    int LinesInPage() const { return fill.columns ? columns : visibleRows; }
    bool RunsBack(int line) const { return fill.turning && (fill.columns || paged ? line % LinesInPage() : line) % 2 == 1; }

    struct Spot {
        int page, column, row;  // the row from the top of the page, or of all there is to scroll through
    };
    Spot SpotOf(int item) const {
        const int line = item / PerLine(), page = item / PerPage(), across = line - page * LinesInPage();
        const int along = RunsBack(line) ? PerLine() - 1 - item % PerLine() : item % PerLine();
        Spot spot = {paged ? page : 0, fill.columns ? across : along, fill.columns ? along : across};
        if (!paged) spot.row += page * visibleRows;
        if (fill.leftward) spot.column = columns - 1 - spot.column;
        if (fill.upward) spot.row = (paged ? visibleRows : rows) - 1 - spot.row;
        return spot;
    }
    // Which item goes there, whether there are as many or not.
    int NumberAt(Spot spot) const {
        if (fill.upward) spot.row = (paged ? visibleRows : rows) - 1 - spot.row;
        if (fill.leftward) spot.column = columns - 1 - spot.column;
        const int page = paged ? spot.page : spot.row / visibleRows;
        if (!paged) spot.row -= page * visibleRows;
        const int line = page * LinesInPage() + (fill.columns ? spot.column : spot.row);
        const int along = fill.columns ? spot.row : spot.column;
        return line * PerLine() + (RunsBack(line) ? PerLine() - 1 - along : along);
    }

    Box Cell(int item, float scroll) const {
        const Spot spot = SpotOf(item);
        const float left = gridLeft + spot.column * metrics::kCellWidth + (paged ? spot.page * width - scroll : 0.0f);
        const float top = gridTop + spot.row * cellHeight - (paged ? 0.0f : Above(scroll));
        return {left, top, left + metrics::kCellWidth, top + cellHeight};
    }
    // The items that may be in view: from `first` up to but not including `last`.
    void InView(float scroll, int& first, int& last) const {
        if (paged || fill.columns) {
            first = static_cast<int>(scroll / (paged ? width : GridHeight())) * PerPage();
            if (first < 0) first = 0;
            last = first + 2 * PerPage();  // a slide shows parts of two pages
        } else {
            first = static_cast<int>(scroll / cellHeight) * columns;
            last = first + (visibleRows + 1) * columns;
        }
        if (last > items) last = items;
    }
    // The number of the place under a point of the panel, with an item in it or without; -1 beside the grid.
    int PlaceAt(float x, float y, float scroll) const {
        int page = 0;
        if (paged) {
            if (x < 0 || x >= width || x + scroll < 0) return -1;
            page = static_cast<int>((x + scroll) / width);
            x += scroll - page * width;
        }
        x -= gridLeft;
        y -= gridTop;
        if (x < 0 || x >= columns * metrics::kCellWidth || y < 0 || y >= GridHeight()) return -1;
        const int row = static_cast<int>((paged ? y : y + Above(scroll)) / cellHeight);
        return row < (paged ? visibleRows : rows) ? NumberAt({page, static_cast<int>(x / metrics::kCellWidth), row}) : -1;
    }
    // The item there, or -1.
    int ItemAt(float x, float y, float scroll) const {
        const int place = PlaceAt(x, y, scroll);
        return place < items ? place : -1;
    }
    // The scroll that brings an item wholly into view, moving as little as possible.
    float Reveal(int item, float scroll) const {
        if (paged) return ScrollOf(item / PerPage());
        const int row = SpotOf(item).row;
        const float from = (Rises() ? rows - 1 - row : row) * cellHeight;
        if (from < scroll) return from;
        if (from + cellHeight > scroll + GridHeight()) return from + cellHeight - GridHeight();
        return scroll;
    }

    // Which way the item after this one is, within their line.
    struct Way {
        int x, y;
    };
    Way Onward(int item) const {
        const bool back = RunsBack(item / PerLine());
        if (fill.columns) return {0, fill.upward != back ? -1 : 1};
        return {fill.leftward != back ? -1 : 1, 0};
    }
    // The number of the place an arrow key leads to, one of the four ways: along the line, and on into the next one, or to the
    // same place in the line beside it. There need not be an item, nor such a place.
    int Toward(int item, Way way) const {
        const Way on = Onward(item);
        if (const int by = way.x * on.x + way.y * on.y) return item + by;
        const int line = item / PerLine(), along = item % PerLine();
        const bool further = fill.columns ? (way.x < 0) == fill.leftward : (way.y < 0) == fill.upward;
        const int to = line + (further ? 1 : -1);
        if (to < 0) return item - PerLine();
        return to * PerLine() + (RunsBack(to) != RunsBack(line) ? PerLine() - 1 - along : along);
    }
    // The bar that shows where something being moved would go: in front of an item, or after the last.
    Box Bar(int before, float scroll) const {
        const bool end = before >= items;
        const Box cell = Cell(end ? items - 1 : before, scroll);
        const Way on = Onward(end ? items - 1 : before);
        const bool beyond = end == (on.x + on.y > 0);  // at the right or the lower edge
        if (on.x) {
            const float x = beyond ? cell.right : cell.left;
            return {x - 1.5f, cell.top + 6.0f, x + 1.5f, cell.bottom - 6.0f};
        }
        const float y = Between(beyond ? cell.bottom : cell.top, gridTop + 1.5f, gridTop + GridHeight() - 1.5f);
        return {cell.left + 6.0f, y - 1.5f, cell.right - 6.0f, y + 1.5f};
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

// Which side of the screen a bar is on. A bar that is tucked away is still beside its edge.
inline Side SideOf(const RECT& bar, const RECT& screen) {
    const LONG wide = bar.right - bar.left, tall = bar.bottom - bar.top;
    if (wide <= 0 || tall <= 0) return Side::Bottom;
    if (wide >= tall) return bar.top + bar.bottom < screen.top + screen.bottom ? Side::Top : Side::Bottom;
    return bar.left + bar.right < screen.left + screen.right ? Side::Left : Side::Right;
}

// How long a button of the taskbar is along it, in units: of Windows 11's, or of Windows 10's, which has small ones too.
// (Where that taskbar gets full it takes up to four off the wide ones, which it does not tell: the tip is two beside the middle.)
inline float ButtonAlong(bool upright, bool older, bool little) {
    if (!older) return upright ? metrics::kButtonHeight : metrics::kButtonWidth;
    return upright ? (little ? 30.0f : 46.0f) : (little ? 36.0f : 48.0f);
}

// Where the pin's button is, given what the taskbar says of a click (the button's top left corner).
// Opened from the keyboard it may say nothing of use, and a point that is not on the bar would put the
// panel out of sight: then the bar's own edge, and its middle if the point is not along it either. A bar
// that is tucked away counts where it will come up. `button`: its size along the bar.
inline RECT ButtonOn(POINT at, const RECT& bar, const RECT& screen, Side side, LONG button) {
    LONG wide = bar.right - bar.left, tall = bar.bottom - bar.top;
    if (Upright(side)) {
        const LONG left = side == Side::Left ? (bar.left > screen.left ? bar.left : screen.left)
                                             : (bar.left < screen.right - wide ? bar.left : screen.right - wide);
        if (at.y + button / 2 < bar.top || at.y + button / 2 > bar.bottom || at.x < left - 8 || at.x >= left + wide)
            at.y = (bar.top + bar.bottom - button) / 2;
        return {left, at.y, left + wide, at.y + button};
    }
    const LONG top = side == Side::Top ? (bar.top > screen.top ? bar.top : screen.top)
                                       : (bar.top < screen.bottom - tall ? bar.top : screen.bottom - tall);
    if (at.y < top - 8 || at.y >= top + tall) at.y = top;
    if (at.x + button / 2 < bar.left || at.x + button / 2 > bar.right) at.x = (bar.left + bar.right - button) / 2;
    return {at.x, at.y, at.x + button, top + tall};
}

// What a folder's page is laid out by: the room there is, and what has been chosen for the folder.
struct Limits {
    float monitorWidth, monitorHeight;
    float roomTall;  // for the body and a callout above or below it
    float widthShare, heightShare;
    int maxColumns = 0, maxRows = 0;  // so many at most, instead of the shares; 0 = none
    bool exact = false;               // or just so many, whatever there is to put there
    Filling fill;
    bool paged = false;
    Side side = Side::Bottom;
    float roomWide = 0;  // for the body beside an upright bar, or the Start menu; 0: as much as the monitor has
    float leastWide = 0, leastTall = 0;  // of the body, with room around the grid if need be
};

// How a page's cells are: as tall as its names and notes need, with icons of one size.
struct Cells {
    float height = metrics::kCellHeight, icon = metrics::kIcon;
};
constexpr int kMostLines = 3;  // a name in two, and its note
inline Cells CellsFor(bool files, int lines) {
    Cells cells;
    if (files) cells.icon = metrics::kLiveIcon;
    cells.height += cells.icon - metrics::kIcon + metrics::kSecondLine * (lines - 1);
    return cells;
}
constexpr float kTallestCell =
    metrics::kCellHeight + metrics::kLiveIcon - metrics::kIcon + metrics::kSecondLine * (kMostLines - 1);

// The room below the grid.
inline float Footer(const Limits& limits) {
    return limits.paged ? metrics::kPager : metrics::kFooter;
}

// The callout's share of the height.
inline float CalloutTall(const Limits& limits) {
    return Upright(limits.side) ? 0.0f : metrics::kCalloutHeight;
}

// The widest and tallest the panel may be. A folder limited to so many columns or rows is bounded by
// those, and then only by the monitor.
inline float WidthLimit(const Limits& limits) {
    float width = limits.maxColumns > 0 ? limits.maxColumns * metrics::kCellWidth + 2 * metrics::kPadding
                                        : limits.monitorWidth * limits.widthShare;
    const float screen = limits.roomWide > 0 ? limits.roomWide : limits.monitorWidth - 2 * metrics::kScreenMargin;
    if (width > screen) width = screen;
    return width < metrics::kMinWidth ? metrics::kMinWidth : width;
}

inline float HeightLimit(const Limits& limits, float cellHeight) {
    const float around = metrics::kHeader + Footer(limits) + CalloutTall(limits);
    const float least = around + cellHeight;
    const float height =
        limits.maxRows > 0 ? around + limits.maxRows * cellHeight : limits.monitorHeight * limits.heightShare;
    return Between(height, least, limits.roomTall > least ? limits.roomTall : least);
}

// A roughly square grid, four wide at least when there are four items (or the folder's own column
// count), kept within its limits. It widens before it scrolls or takes a second page. Of an exact size, it has that.
inline Layout LayoutFor(int items, int fixedColumns, const Limits& limits, const Cells& cells = Cells()) {
    using namespace metrics;
    int fitColumns = static_cast<int>(Between((WidthLimit(limits) - 2 * kPadding) / kCellWidth, 1.0f, 1000.0f));
    // The panel has a least width of its own, wider than one column: that is no licence for more.
    if (limits.maxColumns > 0 && fitColumns > limits.maxColumns) fitColumns = limits.maxColumns;
    const int fitRows = static_cast<int>(
        Between((HeightLimit(limits, cells.height) - kHeader - Footer(limits) - CalloutTall(limits)) / cells.height, 1.0f, 1000.0f));

    Layout layout;
    layout.cellHeight = cells.height;
    layout.icon = cells.icon;
    layout.items = items;
    layout.fill = limits.fill;
    layout.paged = limits.paged;
    const bool exact = limits.exact && limits.maxColumns > 0 && limits.maxRows > 0;
    int columns = exact ? fitColumns : fixedColumns;
    if (columns <= 0) {
        columns = static_cast<int>(std::ceil(std::sqrt(static_cast<float>(items))));
        if (columns < 4) columns = items < 4 ? items : 4;
        const int needed = (items + fitRows - 1) / fitRows;  // with fewer columns it would scroll
        if (columns < needed) columns = needed;
    } else if (columns > items && !exact) {
        columns = items;
    }
    layout.columns = columns > fitColumns ? fitColumns : (columns < 1 ? 1 : columns);
    layout.rows = items > 0 ? (items + layout.columns - 1) / layout.columns : 1;
    layout.visibleRows = exact || layout.rows > fitRows ? fitRows : layout.rows;
    const bool fits = layout.rows <= layout.visibleRows;
    if (layout.paged && !fits) layout.pages = (items + layout.PerPage() - 1) / layout.PerPage();
    if (layout.fill.columns && !exact && fits && items > 0) {
        layout.columns = (items + layout.rows - 1) / layout.rows;  // filled column by column, the last ones could be left empty
    } else if (layout.fill.columns && !fits) {
        const int last = items % layout.PerPage();  // of which the first column decides how far down it goes
        layout.rows = items / layout.PerPage() * layout.visibleRows + (last < layout.visibleRows ? last : layout.visibleRows);
    }
    if (layout.rows < layout.visibleRows) layout.rows = layout.visibleRows;

    const float grid = layout.columns * kCellWidth;
    layout.width = grid + 2 * kPadding < kMinWidth ? kMinWidth : grid + 2 * kPadding;
    if (layout.width < limits.leastWide) layout.width = limits.leastWide;
    layout.gridLeft = (layout.width - grid) / 2;
    layout.gridTop = kHeader;
    layout.bodyHeight = layout.gridTop + layout.GridHeight() + (layout.Pages() ? kPager : kFooter);
    if (layout.bodyHeight < limits.leastTall) layout.bodyHeight = limits.leastTall;
    return layout;
}

// Where in a page something being moved would go: into the item under the point, or between two.
struct Landing {
    int before = -1;  // in front of this one; as many as there are items: at the end
    int into = -1;
    bool operator==(const Landing& other) const { return before == other.before && into == other.into; }
};

// `isFolder` says whether an item takes others in.
template <class IsFolder>
Landing LandingAt(const Layout& layout, float x, float y, float scroll, int moving, IsFolder isFolder) {
    Landing landing;
    const int over = layout.ItemAt(x, y, scroll);
    if (over >= 0) {
        const Box cell = layout.Cell(over, scroll);
        const Layout::Way on = layout.Onward(over);
        float along = on.x ? (x - cell.left) / metrics::kCellWidth : (y - cell.top) / layout.cellHeight;
        if (on.x + on.y < 0) along = 1.0f - along;
        if (over != moving && along > 0.26f && along < 0.74f && isFolder(over)) landing.into = over;
        else landing.before = along < 0.5f ? over : over + 1;
        return landing;
    }
    // Over an empty place, or past the last one: the end.
    if (layout.items && x >= 0 && x < layout.width) {
        const float inside = Between(x, layout.gridLeft, layout.gridLeft + layout.columns * metrics::kCellWidth - 1.0f);
        const int place = layout.PlaceAt(inside, y, scroll), last = layout.items - 1;
        if (place > last || (place == last && (x - inside) * layout.Onward(last).x > 0)) landing.before = layout.items;
    }
    return landing;
}

// The question before everything in a folder is opened: its pictures, the words, a box to tick, two buttons.
struct Asking {
    static constexpr float kWidth = 336.0f, kButton = 32.0f, kRow = 26.0f;
    Box icons, question, check, open, cancel;
    float height;
};

inline Asking AskingFor() {
    using namespace metrics;
    Asking ask;
    const float left = 16.0f, right = Asking::kWidth - 16.0f, middle = Asking::kWidth / 2;
    float top = kHeader + 6.0f;
    ask.icons = {left, top, right, top + kIcon};
    top = ask.icons.bottom + 10.0f;
    ask.question = {left, top, right, top + 36.0f};
    top = ask.question.bottom + 6.0f;
    ask.check = {left, top, right, top + Asking::kRow};
    top = ask.check.bottom + 12.0f;
    ask.open = {left, top, middle - 4.0f, top + Asking::kButton};
    ask.cancel = {middle + 4.0f, top, right, top + Asking::kButton};
    ask.height = ask.open.bottom + 16.0f;
    return ask;
}

inline Layout LayoutToAsk() {
    Layout layout;
    layout.width = Asking::kWidth;
    layout.bodyHeight = AskingFor().height;
    layout.gridTop = metrics::kHeader;
    layout.items = 0;
    layout.visibleRows = 1;
    return layout;
}

}  // namespace tbf
