#include "draw.h"

#include <algorithm>
#include <cwchar>

#include "../common/words.h"
#include "signs.h"
#include "theme.h"

using Microsoft::WRL::ComPtr;

namespace tbf {
namespace {

constexpr UINT32 kColors[] = {0x3B82F6, 0x10B981, 0xF59E0B, 0xEF4444, 0x8B5CF6, 0x14B8A6, 0xEC4899};

D2D1_RECT_F Rect(const Box& box) {
    return D2D1::RectF(box.left, box.top, box.right, box.bottom);
}

// How round a field, a button or a name's plate is.
float Bent(float radius) { return Windows10() ? 0.0f : radius; }

void Fill(ID2D1RenderTarget* target, const Box& box, float radius, ID2D1Brush* brush) {
    target->FillRoundedRectangle(D2D1::RoundedRect(Rect(box), radius, radius), brush);
}

// One outline: a rounded body with a callout on the taskbar's side.
HRESULT Outline(ID2D1RenderTarget* target, const Layout& layout, float callout, Side side,
                ComPtr<ID2D1PathGeometry>& geometry) {
    using namespace metrics;
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(&factory);
    ComPtr<ID2D1GeometrySink> sink;
    HRESULT hr = factory->CreatePathGeometry(&geometry);
    if (SUCCEEDED(hr)) hr = geometry->Open(&sink);
    if (FAILED(hr)) return hr;

    const float r = Colours().corner, half = kCalloutHalfWidth, out = kCalloutHeight, limit = r + half + 2.0f;
    const float at = Between(callout, limit, (Upright(side) ? layout.bodyHeight : layout.width) - limit);
    // Clockwise from the top left. Each side runs along `d`, with the outside to its left at `n`.
    struct Edge {
        Side side;
        D2D1_POINT_2F from, d, n;
        float length;
    };
    const float w = layout.width - 0.5f, h = layout.bodyHeight, o = 0.5f;
    const Edge edges[] = {{Side::Top, {o, o}, {1, 0}, {0, -1}, w - o},
                          {Side::Right, {w, o}, {0, 1}, {1, 0}, h - o},
                          {Side::Bottom, {w, h}, {-1, 0}, {0, 1}, w - o},
                          {Side::Left, {o, h}, {0, -1}, {-1, 0}, h - o}};
    const auto on = [](const Edge& edge, float along, float away) {
        return D2D1::Point2F(edge.from.x + edge.d.x * along + edge.n.x * away, edge.from.y + edge.d.y * along + edge.n.y * away);
    };
    sink->BeginFigure(on(edges[0], r, 0), D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 0; i < 4; ++i) {
        const Edge& edge = edges[i];
        if (edge.side == side) {
            // The callout, on the way along this side; two of the sides are gone along backwards.
            const float tip = side == Side::Top || side == Side::Right ? at - o : edge.length + o - at;
            sink->AddLine(on(edge, tip - half, 0));
            sink->AddLine(on(edge, tip - 2.0f, out - 2.0f));
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(on(edge, tip, out), on(edge, tip + 2.0f, out - 2.0f)));
            sink->AddLine(on(edge, tip + half, 0));
        }
        sink->AddLine(on(edge, edge.length - r, 0));
        sink->AddArc(D2D1::ArcSegment(on(edges[(i + 1) % 4], r, 0), D2D1::SizeF(r, r), 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                      D2D1_ARC_SIZE_SMALL));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    return sink->Close();
}

bool Breaks(wchar_t c) {  // a line may end after it
    return c == L'-' || c == L'_' || c == L'.' || c == L',' || (c >= 0x2E80 && c < 0xD800) || (c >= 0xF900 && c < 0xFB00);
}

}  // namespace

bool WrittenRightToLeft(const std::wstring& text) {
    for (const wchar_t c : text) {
        WORD type = 0;
        if (!GetStringTypeW(CT_CTYPE2, &c, 1, &type)) return false;
        if (type == C2_RIGHTTOLEFT) return true;
        if (type == C2_LEFTTORIGHT) return false;
    }
    return false;
}

// Nearly opaque: there is no blur behind the panel, so anything letting more through makes the text
// behind compete with the labels.
D2D1_COLOR_F BubbleFill() {
    return D2D1::ColorF(Colours().body, 0.98f);
}

D2D1_COLOR_F BubbleEdge() {
    return D2D1::ColorF(Colours().edge, 0.983f);
}

D2D1_COLOR_F BubbleLine() {
    return D2D1::ColorF(Colours().lined == kNoColour ? Colours().ink : Colours().lined, Colours().line);
}

// A soft shadow, a little below the bubble: faint strokes of growing width.
void DrawBubbleShadow(ID2D1RenderTarget* target, ID2D1Geometry* outline, ID2D1SolidColorBrush* brush) {
    D2D1_MATRIX_3X2_F transform;
    target->GetTransform(&transform);
    target->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, 3.0f) * *D2D1::Matrix3x2F::ReinterpretBaseType(&transform));
    brush->SetColor(D2D1::ColorF(0x000000, 0.028f));
    for (float width = 2.0f; width <= 20.0f; width += 2.0f) target->DrawGeometry(outline, brush, width);
    target->SetTransform(transform);
}

ID2D1Bitmap* IconCache::Get(ID2D1RenderTarget* target, IWICImagingFactory* wic, const std::wstring& path,
                            UINT pixels) {
    const auto key = std::make_pair(path, pixels);
    const auto found = bitmaps_.find(key);
    if (found != bitmaps_.end()) return found->second.Get();

    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    ComPtr<ID2D1Bitmap> bitmap;
    // Icons are PNG files. Naming the decoder spares WIC from reading each file to find out which of
    // the installed codecs wants it, which kept memory for every thread that had done it.
    ComPtr<IWICStream> stream;
    HRESULT hr = wic->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_READ);
    if (SUCCEEDED(hr)) hr = wic->CreateDecoder(GUID_ContainerFormatPng, nullptr, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    UINT width = 0, height = 0;
    if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
    if (SUCCEEDED(hr) && (width == 0 || height == 0 || width > 1024 || height > 1024)) hr = E_FAIL;
    if (SUCCEEDED(hr)) hr = wic->CreateBitmapScaler(&scaler);
    if (SUCCEEDED(hr))
        hr = scaler->Initialize(frame.Get(), pixels, pixels, WICBitmapInterpolationModeFant);
    if (SUCCEEDED(hr)) hr = wic->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr))
        hr = converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr)) hr = target->CreateBitmapFromWicBitmap(converter.Get(), nullptr, &bitmap);
    // A failure is remembered too, so a missing file is not looked for on every redraw.
    ID2D1Bitmap* result = bitmap.Get();
    bitmaps_.emplace(key, std::move(bitmap));
    return result;
}

bool Painter::Create(IDWriteFactory* dwrite) {
    dwrite_ = dwrite;
    const auto make = [&](float size, DWRITE_FONT_WEIGHT weight, ComPtr<IDWriteTextFormat>& format) {
        if (FAILED(dwrite->CreateTextFormat(SystemFont(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &format)))
            return false;
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return true;
    };
    return make(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, title_) && make(12.0f, DWRITE_FONT_WEIGHT_NORMAL, label_) &&
           make(11.0f, DWRITE_FONT_WEIGHT_NORMAL, note_) && make(12.0f, DWRITE_FONT_WEIGHT_NORMAL, back_) &&
           make(11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, initial_);
}

void Painter::Release() {
    title_.Reset();
    label_.Reset();
    note_.Reset();
    back_.Reset();
    initial_.Reset();
    dwrite_ = nullptr;
}

ComPtr<IDWriteTextLayout> Painter::Lay(const std::wstring& text, IDWriteTextFormat* format, float width, float height) {
    ComPtr<IDWriteTextLayout> layout;
    // The language decides which font a sign comes from: the Chinese and the Japanese write some in different ways.
    if (SUCCEEDED(dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, width, height, &layout)) &&
        words::Translated())
        layout->SetLocaleName(words::Language(), {0, static_cast<UINT32>(text.size())});
    return layout;
}

float Painter::Measure(const std::wstring& text, IDWriteTextFormat* format) {
    const auto layout = Lay(text, format, 4096.0f, 100.0f);
    if (!layout) return 0.0f;
    DWRITE_TEXT_METRICS metrics = {};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

// Long names lose their middle, as in the Finder: "Adobe Af…CC 2015".
std::wstring Painter::Shorten(const std::wstring& text, IDWriteTextFormat* format, float width) {
    if (Measure(text, format) <= width) return text;
    const size_t length = text.size();
    const auto shortened = [&](size_t keep) {
        size_t head = (keep + 1) / 2, tail = keep - head;
        if (head && IS_HIGH_SURROGATE(text[head - 1])) --head;
        if (tail && IS_LOW_SURROGATE(text[length - tail])) --tail;
        std::wstring result = text.substr(0, head);
        while (!result.empty() && result.back() == L' ') result.pop_back();
        result += L'\x2026';
        size_t from = length - tail;
        while (from < length && text[from] == L' ') ++from;
        return result + text.substr(from);
    };
    size_t low = 0, high = length < 200 ? length - 1 : 200;
    while (low < high) {
        const size_t middle = (low + high + 1) / 2;
        if (Measure(shortened(middle), format) <= width) low = middle;
        else high = middle - 1;
    }
    return shortened(low);
}

ComPtr<IDWriteTextLayout> Painter::Line(const std::wstring& text, IDWriteTextFormat* format, float width, float height) {
    const auto layout = Lay(text, format, width, height);
    if (layout && WrittenRightToLeft(text)) layout->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
    return layout;
}

void Painter::Text(ID2D1RenderTarget* target, const std::wstring& text, IDWriteTextFormat* format, const Box& box,
                   ID2D1Brush* brush) {
    if (const auto layout = Line(text, format, box.right - box.left, box.bottom - box.top))
        target->DrawTextLayout(D2D1::Point2F(box.left, box.top), layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

// A long name goes on two lines, broken between words where it can be; the second loses its middle if it is
// still too long.
std::wstring Painter::Wrap(const std::wstring& name, float width) {
    if (Measure(name, label_.Get()) <= width) return name;
    size_t cut = 0;  // where the second line starts
    for (size_t i = 1; i < name.size(); ++i) {
        const bool space = name[i] == L' ';
        if (!space && !Breaks(name[i - 1])) continue;
        const std::wstring first = name.substr(0, i);
        const bool fits = Measure(first, label_.Get()) <= width;
        if (fits || !cut) cut = i;
        if (!fits) break;
    }
    while (cut && cut < name.size() && name[cut] == L' ') ++cut;
    if (!cut || cut >= name.size()) return Shorten(name, label_.Get(), width);  // one long word
    std::wstring first = name.substr(0, cut);
    while (!first.empty() && first.back() == L' ') first.pop_back();
    return Shorten(first, label_.Get(), width) + L"\n" + Shorten(name.substr(cut), label_.Get(), width);
}

int Painter::Label(const std::vector<Item>& items, std::vector<std::wstring>& labels) {
    constexpr size_t kMeasured = 400;  // a folder that large is not looked through by eye
    labels.assign(items.size(), std::wstring());
    int lines = 1;
    for (size_t i = 0; i < items.size() && i < kMeasured; ++i) {
        labels[i] = Wrap(items[i].name, metrics::kCellWidth - 12.0f);
        lines = (std::max)(lines, 1 + (labels[i].find(L'\n') != std::wstring::npos) + !items[i].note.empty());
    }
    return lines;
}

Box Painter::BackButton(const wchar_t* parent, const Layout& layout) {
    const float most = layout.width * 0.32f;
    float text = parent ? Measure(Shorten(parent, back_.Get(), most), back_.Get()) : 0.0f;
    return {8.0f, 8.0f, 8.0f + text + 26.0f, 30.0f};
}

Box Painter::ActionButton(const wchar_t* text, const Layout& layout) {
    return {layout.width - 8.0f - Measure(text, back_.Get()) - 18.0f, 8.0f, layout.width - 8.0f, 30.0f};
}

void Painter::Icon(ID2D1RenderTarget* target, const Item& item, const Box& box, float scale, IconCache& icons,
                   IWICImagingFactory* wic, const std::wstring& iconDirectory, ID2D1SolidColorBrush* brush, float strength) {
    // Snap to whole pixels, so a picture decoded at exactly that size stays sharp.
    const float side = box.right - box.left;
    const UINT pixels = static_cast<UINT>(std::lround(side * scale));
    D2D1_MATRIX_3X2_F transform;
    target->GetTransform(&transform);
    const float left = (std::floor(box.left * scale + transform._31 + 0.5f) - transform._31) / scale;
    const float top = (std::floor(box.top * scale + transform._32 + 0.5f) - transform._32) / scale;
    const Box at = {left, top, left + pixels / scale, top + pixels / scale};

    if (!item.icon.empty()) {
        // A file's picture is not among the icons and comes with its path (live.cpp).
        const bool path = item.icon.find(L'\\') != std::wstring::npos;
        if (ID2D1Bitmap* bitmap = icons.Get(target, wic, path ? item.icon : iconDirectory + L"\\" + item.icon, pixels)) {
            target->DrawBitmap(bitmap, Rect(at), strength, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            return;
        }
    }
    if (item.isFolder) {  // a tile showing the first four things inside
        brush->SetColor(D2D1::ColorF(Colours().ink, 0.14f * strength));
        Fill(target, at, side * 0.22f, brush);
        // ("small" is a macro in the Windows headers.)
        const float pad = side * 0.11f, gap = side * 0.07f, tile = (side - 2 * pad - gap) / 2;
        for (size_t i = 0; i < item.items.size() && i < 4; ++i) {
            const float x = at.left + pad + (i % 2) * (tile + gap);
            const float y = at.top + pad + (i / 2) * (tile + gap);
            const Box mini = {x, y, x + tile, y + tile};
            const Item& child = item.items[i];
            if (child.isFolder) {
                brush->SetColor(D2D1::ColorF(Colours().ink, 0.35f));
                Fill(target, mini, tile * 0.25f, brush);
            } else {
                Icon(target, child, mini, scale, icons, wic, iconDirectory, brush, strength);
            }
        }
        return;
    }
    // No picture: the first letter on a colour taken from the name.
    unsigned hash = 0;
    for (const wchar_t c : item.name) hash = hash * 31 + c;
    brush->SetColor(D2D1::ColorF(kColors[hash % ARRAYSIZE(kColors)], strength));
    Fill(target, at, side * 0.25f, brush);
    if (side >= 16.0f && !item.name.empty()) {
        brush->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f));
        Text(target, item.name.substr(0, IS_HIGH_SURROGATE(item.name[0]) ? 2 : 1), initial_.Get(), at, brush);
    }
}

HRESULT Painter::DrawBubble(ID2D1RenderTarget* target, const Layout& layout, float callout, Side side) {
    ComPtr<ID2D1PathGeometry> outline;
    HRESULT hr = Outline(target, layout, callout, side, outline);
    ComPtr<ID2D1SolidColorBrush> brush;
    if (SUCCEEDED(hr)) hr = target->CreateSolidColorBrush(D2D1::ColorF(0), &brush);
    if (FAILED(hr)) return hr;
    DrawBubbleShadow(target, outline.Get(), brush.Get());
    brush->SetColor(BubbleFill());
    target->FillGeometry(outline.Get(), brush.Get());
    brush->SetColor(BubbleLine());
    target->DrawGeometry(outline.Get(), brush.Get(), 1.0f);
    return S_OK;
}

void Painter::DrawTyping(ID2D1RenderTarget* target, const Typing& typing, IDWriteTextFormat* format, const Box& box,
                         float scale, ID2D1SolidColorBrush* brush) {
    const Theme& theme = Colours();
    const float width = box.right - box.left, height = box.bottom - box.top;
    const auto layout = Line(typing.text, format, 4096.0f, height);
    if (!layout) return;
    layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    DWRITE_TEXT_METRICS metrics = {};
    layout->GetMetrics(&metrics);
    DWRITE_HIT_TEST_METRICS hit = {};
    float caret = 0, unused = 0;
    layout->HitTestTextPosition(static_cast<UINT32>(typing.caret), FALSE, &caret, &unused, &hit);
    // In the middle while there is room; else moved along to where the caret is.
    const float ink = metrics.widthIncludingTrailingWhitespace;
    float left = box.left + (width - ink) / 2 - metrics.left;
    if (ink > width) left = box.left + Between(width / 2 - caret, width - ink - metrics.left, -metrics.left);
    target->PushAxisAlignedClip(Rect({box.left - 1.0f, box.top, box.right + 1.0f, box.bottom}), D2D1_ANTIALIAS_MODE_ALIASED);
    if (typing.all && !typing.text.empty()) {
        brush->SetColor(D2D1::ColorF(theme.accent, 1.0f));
        Fill(target, {left + metrics.left - 1.0f, box.top + 2.0f, left + metrics.left + ink + 1.0f, box.bottom - 2.0f}, Bent(3.0f), brush);
    }
    brush->SetColor(D2D1::ColorF(typing.all ? theme.onAccent : theme.ink, 0.96f));
    target->DrawTextLayout(D2D1::Point2F(left, box.top), layout.Get(), brush);
    if (!typing.all) {
        const float x = (std::round((left + caret) * scale) + 0.5f) / scale;
        brush->SetColor(D2D1::ColorF(theme.ink, 0.9f));
        target->DrawLine(D2D1::Point2F(x, box.top + 3.0f), D2D1::Point2F(x, box.bottom - 3.0f), brush, 1.0f / scale + 0.2f);
    }
    target->PopAxisAlignedClip();
}

// The way back, the folder's name or what is being looked for, and what else there is to press.
void Painter::DrawHead(ID2D1RenderTarget* target, const PageView& view, ID2D1SolidColorBrush* brush) {
    const Layout& layout = *view.layout;
    const Theme& theme = Colours();
    const auto across = [&](float x) { return view.mirrored ? layout.width - x : x; };
    const auto flip = [&](const Box& box) {
        return view.mirrored ? Box{layout.width - box.right, box.top, layout.width - box.left, box.bottom} : box;
    };
    const auto glass = [&](float x, float y, float strength) {
        brush->SetColor(D2D1::ColorF(theme.ink, strength));
        target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(across(x - 1.5f), y - 1.5f), 4.5f, 4.5f), brush, 1.4f);
        target->DrawLine(D2D1::Point2F(across(x + 1.8f), y + 1.8f), D2D1::Point2F(across(x + 5.5f), y + 5.5f), brush, 1.6f);
    };
    if (view.search) {
        const Box field = {10.0f, 6.0f, layout.width - 10.0f, 32.0f};
        brush->SetColor(D2D1::ColorF(theme.ink, 0.10f));
        Fill(target, flip(field), Bent(6.0f), brush);
        brush->SetColor(D2D1::ColorF(theme.accent, 1.0f));
        target->FillRectangle(Rect(flip({field.left + 4.0f, field.bottom - 1.5f, field.right - 4.0f, field.bottom})), brush);
        glass(field.left + 14.0f, 19.0f, 0.75f);
        const Box text = flip({field.left + 28.0f, 8.0f, field.right - 28.0f, 30.0f});
        if (view.search->text.empty()) {
            brush->SetColor(D2D1::ColorF(theme.ink, 0.55f));
            Fitted(target, view.title, label_.Get(), text, brush);
        } else {
            DrawTyping(target, *view.search, title_.Get(), text, view.scale, brush);
        }
        return;
    }

    float before = 10.0f, after = 10.0f;  // what the buttons take on either side
    const auto wash = [&](const Box& box) {
        brush->SetColor(D2D1::ColorF(theme.ink, 0.12f));
        Fill(target, flip(box), Bent(6.0f), brush);
    };
    if (view.back) {
        const Box button = BackButton(view.back, layout);
        before = button.right + 4.0f;
        if (view.over == Part::Back) wash(button);
        brush->SetColor(D2D1::ColorF(theme.ink, 0.85f));
        const float x = button.left + 9.0f, y = (button.top + button.bottom) / 2;
        target->DrawLine(D2D1::Point2F(across(x + 3.0f), y - 5.0f), D2D1::Point2F(across(x - 2.0f), y), brush, 1.6f);
        target->DrawLine(D2D1::Point2F(across(x - 2.0f), y), D2D1::Point2F(across(x + 3.0f), y + 5.0f), brush, 1.6f);
        brush->SetColor(D2D1::ColorF(theme.ink, 0.7f));
        Text(target, Shorten(view.back, back_.Get(), layout.width * 0.32f), back_.Get(),
             flip({button.left + 18.0f, button.top, button.right - 4.0f, button.bottom}), brush);
    }
    if (view.action) {
        const Box button = ActionButton(view.action, layout);
        after = layout.width - button.left + 4.0f;
        brush->SetColor(D2D1::ColorF(theme.ink, view.over == Part::Action ? 0.20f : 0.12f));
        Fill(target, flip(button), Bent(6.0f), brush);
        brush->SetColor(D2D1::ColorF(theme.ink, 0.95f));
        Text(target, view.action, back_.Get(), flip(button), brush);
    } else if (!view.asked && !view.hint) {
        const Box button = SearchButton(layout), settings = SettingsButton(layout), keep = KeepButton(layout);
        after = layout.width - keep.left + 2.0f;
        const auto sign = [&](Sign which, const Box& box, float side, float strength) {
            const Box at = flip(box);
            brush->SetColor(D2D1::ColorF(theme.ink, strength));
            DrawSign(target, which, (at.left + at.right - side) / 2, (at.top + at.bottom - side) / 2, side, brush);
        };
        if (view.kept || view.over == Part::Keep) wash(keep);
        sign(Sign::Keep, keep, 14.0f, view.kept ? 1.0f : view.over == Part::Keep ? 0.9f : 0.42f);
        if (view.over == Part::Search) wash(button);
        glass((button.left + button.right) / 2, (button.top + button.bottom) / 2, view.over == Part::Search ? 0.9f : 0.42f);
        if (view.over == Part::Settings) wash(settings);
        sign(Sign::Settings, settings, 15.0f, view.over == Part::Settings ? 0.9f : 0.42f);
    }
    // In the middle of the panel where it fits there, and else in the middle of what the buttons leave.
    const wchar_t* const said = view.hint ? view.hint : view.title;
    IDWriteTextFormat* const format = view.hint ? label_.Get() : title_.Get();
    if (const float most = (std::max)(before, after); Measure(said, format) <= layout.width - 2 * most) before = after = most;
    const float room = layout.width - before - after;
    if (room <= 24.0f) return;
    brush->SetColor(D2D1::ColorF(theme.ink, view.hint ? 0.75f : 0.96f));
    Text(target, Shorten(said, format, room), format, flip({before, 8.0f, layout.width - after, 30.0f}), brush);
}

void Painter::DrawQuestion(ID2D1RenderTarget* target, const PageView& view, IconCache& icons, IWICImagingFactory* wic,
                           const std::wstring& iconDirectory, ID2D1SolidColorBrush* brush) {
    const Theme& theme = Colours();
    const Asking ask = AskingFor();
    const auto flip = [&](const Box& box) {
        return view.mirrored ? Box{Asking::kWidth - box.right, box.top, Asking::kWidth - box.left, box.bottom} : box;
    };
    const auto ring = [&](const Box& box, float radius) {  // what the keyboard is on
        brush->SetColor(D2D1::ColorF(theme.ink, 0.9f));
        const Box at = flip({box.left - 2.5f, box.top - 2.5f, box.right + 2.5f, box.bottom + 2.5f});
        target->DrawRoundedRectangle(D2D1::RoundedRect(Rect(at), Bent(radius), Bent(radius)), brush, 1.5f);
    };

    // What would start, as far as there is room.
    std::vector<const Item*> starts;
    for (const Item& item : view.asked->items)
        if (!item.isFolder && !item.target.empty()) starts.push_back(&item);
    constexpr float kStride = metrics::kIcon + 10.0f;
    const int most = static_cast<int>((ask.icons.right - ask.icons.left + 10.0f) / kStride);
    const int count = static_cast<int>(starts.size()), shown = count > most ? most - 1 : count;
    const int places = shown + (count > shown ? 1 : 0);
    float x = (Asking::kWidth - (places * kStride - 10.0f)) / 2;
    for (int i = 0; i < shown; ++i, x += kStride)
        Icon(target, *starts[i], flip({x, ask.icons.top, x + metrics::kIcon, ask.icons.bottom}), view.scale, icons, wic,
             iconDirectory, brush);
    if (count > shown) {
        brush->SetColor(D2D1::ColorF(theme.ink, 0.7f));
        Text(target, L"+" + std::to_wstring(count - shown), back_.Get(), flip({x - 4.0f, ask.icons.top, x + 30.0f, ask.icons.bottom}), brush);
    }

    const float middle = view.besides ? ask.question.top + 20.0f : ask.question.bottom;
    brush->SetColor(D2D1::ColorF(theme.ink, 0.96f));
    Fitted(target, view.question, title_.Get(), {ask.question.left, ask.question.top, ask.question.right, middle}, brush);
    if (view.besides) {
        brush->SetColor(D2D1::ColorF(theme.ink, 0.65f));
        Fitted(target, view.besides, note_.Get(), {ask.question.left, middle, ask.question.right, ask.question.bottom}, brush);
    }

    // The box to tick, with its words.
    const std::wstring words = Shorten(words::Say(L"Don't ask again for this folder"), label_.Get(), ask.check.right - ask.check.left - 26.0f);
    const float text = Measure(words, label_.Get());
    const float from = (Asking::kWidth - text - 26.0f) / 2, line = (ask.check.top + ask.check.bottom) / 2;
    const Box box = {from, line - 8.0f, from + 16.0f, line + 8.0f};
    if (view.over == Part::Check) {
        brush->SetColor(D2D1::ColorF(theme.ink, 0.08f));
        Fill(target, flip({from - 6.0f, ask.check.top, from + 26.0f + text + 6.0f, ask.check.bottom}), Bent(6.0f), brush);
    }
    if (view.ticked) {
        brush->SetColor(D2D1::ColorF(theme.accent, 1.0f));
        Fill(target, flip(box), Bent(4.0f), brush);
        brush->SetColor(D2D1::ColorF(theme.onAccent, 1.0f));
        const float left = flip(box).left;  // a tick is a tick in either direction
        target->DrawLine(D2D1::Point2F(left + 4.0f, line + 0.5f), D2D1::Point2F(left + 7.0f, line + 3.5f), brush, 1.7f);
        target->DrawLine(D2D1::Point2F(left + 7.0f, line + 3.5f), D2D1::Point2F(left + 12.2f, line - 3.2f), brush, 1.7f);
    } else {
        brush->SetColor(D2D1::ColorF(theme.ink, 0.6f));
        const Box edge = flip({box.left + 0.5f, box.top + 0.5f, box.right - 0.5f, box.bottom - 0.5f});
        target->DrawRoundedRectangle(D2D1::RoundedRect(Rect(edge), Bent(4.0f), Bent(4.0f)), brush, 1.2f);
    }
    brush->SetColor(D2D1::ColorF(theme.ink, 0.92f));
    Text(target, words, label_.Get(), flip({from + 24.0f, ask.check.top, from + 30.0f + text, ask.check.bottom}), brush);
    if (view.focus == Part::Check) ring({from - 4.0f, ask.check.top + 2.0f, from + 28.0f + text + 4.0f, ask.check.bottom - 2.0f}, 6.0f);

    brush->SetColor(D2D1::ColorF(theme.accent, view.over == Part::Open ? 0.88f : 1.0f));
    Fill(target, flip(ask.open), Bent(6.0f), brush);
    brush->SetColor(D2D1::ColorF(theme.onAccent, 1.0f));
    Fitted(target, words::Say(L"Open all"), title_.Get(), flip(ask.open), brush);
    brush->SetColor(D2D1::ColorF(theme.ink, view.over == Part::Cancel ? 0.18f : 0.11f));
    Fill(target, flip(ask.cancel), Bent(6.0f), brush);
    brush->SetColor(D2D1::ColorF(theme.ink, 0.95f));
    Fitted(target, words::Say(L"Cancel"), title_.Get(), flip(ask.cancel), brush);
    if (view.focus == Part::Open) ring(ask.open, 8.0f);
    if (view.focus == Part::Cancel) ring(ask.cancel, 8.0f);
}

HRESULT Painter::DrawPage(ID2D1RenderTarget* target, const PageView& view, IconCache& icons, IWICImagingFactory* wic,
                          const std::wstring& iconDirectory, std::vector<std::wstring>& labels) {
    using namespace metrics;
    const Layout& layout = *view.layout;
    const Theme& theme = Colours();
    ComPtr<ID2D1SolidColorBrush> brush;
    const HRESULT hr = target->CreateSolidColorBrush(D2D1::ColorF(0), &brush);
    if (FAILED(hr)) return hr;
    // All of this is worked out left to right, and turned round only as it is drawn.
    const auto flip = [&](const Box& box) {
        return view.mirrored ? Box{layout.width - box.right, box.top, layout.width - box.left, box.bottom} : box;
    };
    DrawHead(target, view, brush.Get());
    if (view.asked) {
        DrawQuestion(target, view, icons, wic, iconDirectory, brush.Get());
        return S_OK;
    }

    const float gridBottom = layout.gridTop + layout.GridHeight();
    if (!view.items || view.items->empty()) {
        brush->SetColor(D2D1::ColorF(theme.ink, 0.55f));
        Fitted(target, view.empty ? view.empty : words::Say(L"This folder is empty"), label_.Get(),
               {0.0f, layout.gridTop, layout.width, gridBottom}, brush.Get());
        return S_OK;
    }

    // Only the rows in view are drawn, clipped to the grid.
    target->PushAxisAlignedClip(D2D1::RectF(0.0f, layout.gridTop, layout.width, gridBottom),
                                D2D1_ANTIALIAS_MODE_ALIASED);
    const std::vector<Item>& items = *view.items;
    labels.resize(items.size());
    int first = 0, last = 0;
    layout.InView(view.scroll, first, last);
    for (int i = first; i < last && i < static_cast<int>(items.size()); ++i) {
        const Item& item = items[i];
        const Box cell = flip(layout.Cell(i, view.scroll));
        const bool moving = i == view.moving, renamed = i == view.renamed && view.name;
        const bool selected = i == view.selected && !moving && !renamed;
        const float strength = moving ? 0.3f : 1.0f;
        if ((selected || i == view.hover) && !moving) {
            brush->SetColor(D2D1::ColorF(theme.ink, selected ? 0.15f : 0.09f));
            Fill(target, {cell.left + 3.0f, cell.top + 2.0f, cell.right - 3.0f, cell.bottom - 2.0f}, Colours().wash, brush.Get());
        }
        const float iconLeft = cell.left + (kCellWidth - layout.icon) / 2, iconTop = cell.top + kIconTop;
        // The taskbar's mark for an open program: a short bar under its icon, or what a theme has instead or besides. A folder
        // has it for any of those in it.
        const bool runs = view.running && i < static_cast<int>(view.running->size()) && (*view.running)[i];
        if (runs && (theme.markPlate != kNoColour || theme.markFrame != kNoColour)) {
            const Box around = {iconLeft - kMarkOut, iconTop - kMarkOut, iconLeft + layout.icon + kMarkOut, iconTop + layout.icon + kMarkOut};
            if (theme.markPlate != kNoColour) {
                brush->SetColor(D2D1::ColorF(theme.markPlate, strength));
                Fill(target, around, theme.markCorner, brush.Get());
            }
            if (theme.markFrame != kNoColour) {
                brush->SetColor(D2D1::ColorF(theme.markFrame, strength));
                const D2D1_RECT_F ring = D2D1::RectF(around.left + 0.75f, around.top + 0.75f, around.right - 0.75f, around.bottom - 0.75f);
                target->DrawRoundedRectangle(D2D1::RoundedRect(ring, theme.markCorner, theme.markCorner), brush.Get(), 1.5f);
            }
        }
        Icon(target, item, {iconLeft, iconTop, iconLeft + layout.icon, iconTop + layout.icon}, view.scale, icons, wic,
             iconDirectory, brush.Get(), strength);
        if (runs && theme.markBar) {
            const float middle = (cell.left + cell.right) / 2, half = theme.markWide / 2;
            const float top = (theme.markAbove ? iconTop - 4.0f : iconTop + layout.icon + 4.0f) - theme.markTall / 2;
            brush->SetColor(D2D1::ColorF(theme.mark, strength));
            Fill(target, {middle - half, top, middle + half, top + theme.markTall}, theme.markRound, brush.Get());
        }
        if (i == view.landing.into) {
            brush->SetColor(D2D1::ColorF(theme.accent, 1.0f));
            const D2D1_RECT_F ring = D2D1::RectF(cell.left + 4.0f, cell.top + 3.0f, cell.right - 4.0f, cell.bottom - 3.0f);
            target->DrawRoundedRectangle(D2D1::RoundedRect(ring, Colours().wash, Colours().wash), brush.Get(), 2.0f);
        }
        if (renamed) continue;  // on top of its neighbours, below

        std::wstring& label = labels[i];
        if (label.empty()) label = Wrap(item.name, kCellWidth - 12.0f);
        const size_t cut = label.find(L'\n');
        const std::wstring lines[2] = {label.substr(0, cut), cut == std::wstring::npos ? L"" : label.substr(cut + 1)};
        const float top = cell.top + layout.LabelTop(), bottom = top + kLabelHeight + (lines[1].empty() ? 0.0f : kSecondLine);
        if (selected) {
            const float wide = (std::max)(Measure(lines[0], label_.Get()), Measure(lines[1], label_.Get()));
            const float half = (std::min)((wide + 10.0f) / 2, kCellWidth / 2), middle = (cell.left + cell.right) / 2;
            brush->SetColor(D2D1::ColorF(theme.accent, 1.0f));
            Fill(target, {middle - half, top + 1.0f, middle + half, bottom - 1.0f}, Bent(5.0f), brush.Get());
        }
        brush->SetColor(D2D1::ColorF(selected ? theme.onAccent : theme.ink, 0.94f * strength));
        for (int line = 0; line < 2 && !lines[line].empty(); ++line)
            Text(target, lines[line], label_.Get(),
                 {cell.left + 2.0f, top + line * kSecondLine, cell.right - 2.0f, top + line * kSecondLine + kLabelHeight}, brush.Get());
        if (!item.note.empty()) {
            // Of the folders on the way to it, the nearest are what tells it apart.
            std::wstring note = item.note;
            for (size_t step; Measure(note, note_.Get()) > kCellWidth - 10.0f &&
                              (step = note.find_first_of(L"\x203A\x2039")) != std::wstring::npos && step + 2 < note.size();)
                note.erase(0, step + 2);
            brush->SetColor(D2D1::ColorF(theme.ink, 0.6f * strength));
            Text(target, Shorten(note, note_.Get(), kCellWidth - 10.0f), note_.Get(),
                 {cell.left + 2.0f, bottom - 3.0f, cell.right - 2.0f, bottom - 3.0f + kSecondLine}, brush.Get());
        }
    }

    // Where something being moved would go: a bar between two, or after the last.
    if (view.landing.before >= 0) {
        const bool end = view.landing.before >= static_cast<int>(items.size());
        const Box beside = layout.Cell(end ? static_cast<int>(items.size()) - 1 : view.landing.before, view.scroll);
        const float x = end ? beside.right : beside.left;
        brush->SetColor(D2D1::ColorF(theme.accent, 1.0f));
        Fill(target, flip({x - 1.5f, beside.top + 6.0f, x + 1.5f, beside.bottom - 6.0f}), 1.5f, brush.Get());
    }
    if (view.renamed >= 0 && view.name && view.renamed < static_cast<int>(items.size())) {
        const Box cell = layout.Cell(view.renamed, view.scroll);
        const float half = Between((Measure(view.name->text, label_.Get()) + 26.0f) / 2, kCellWidth / 2 - 2.0f, 96.0f);
        const float middle = Between((cell.left + cell.right) / 2, half + 6.0f, layout.width - half - 6.0f);
        const float top = cell.top + layout.LabelTop() - 2.0f;
        const Box field = flip({middle - half, top, middle + half, top + 23.0f});
        brush->SetColor(D2D1::ColorF(theme.body, 1.0f));
        Fill(target, field, Bent(4.0f), brush.Get());
        brush->SetColor(D2D1::ColorF(theme.ink, 0.12f));
        Fill(target, field, Bent(4.0f), brush.Get());
        brush->SetColor(D2D1::ColorF(theme.accent, 1.0f));
        target->DrawRoundedRectangle(D2D1::RoundedRect(Rect(field), Bent(4.0f), Bent(4.0f)), brush.Get(), 1.4f);
        DrawTyping(target, *view.name, label_.Get(), {field.left + 7.0f, field.top + 1.0f, field.right - 7.0f, field.bottom - 1.0f},
                   view.scale, brush.Get());
    }
    target->PopAxisAlignedClip();

    for (int page = 0; layout.Pages() && page < layout.pages; ++page) {
        brush->SetColor(D2D1::ColorF(theme.ink, page == layout.PageAt(view.scroll) ? 0.85f : 0.28f));
        const float radius = (std::min)(3.0f, layout.DotStride() * 0.35f);
        const float x = view.mirrored ? layout.width - layout.DotX(page) : layout.DotX(page);
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, layout.DotY()), radius, radius), brush.Get());
    }

    if (layout.Scrolls()) {
        const float left = layout.width - kScrollbarWidth - 4.0f;
        const auto bar = [&](float top, float height, float opacity) {
            brush->SetColor(D2D1::ColorF(theme.ink, opacity));
            Fill(target, flip({left, top, left + kScrollbarWidth, top + height}), Bent(kScrollbarWidth / 2), brush.Get());
        };
        bar(layout.gridTop, layout.GridHeight(), 0.08f);
        bar(layout.ThumbTop(view.scroll), layout.ThumbHeight(), 0.42f);
    }

    // What is being moved, under the pointer and over everything.
    if (view.moving >= 0 && view.moving < static_cast<int>(items.size())) {
        const float side = layout.icon * 1.15f;
        const Box at = flip({view.dragX - side / 2, view.dragY - side / 2, view.dragX + side / 2, view.dragY + side / 2});
        Icon(target, items[view.moving], at, view.scale, icons, wic, iconDirectory, brush.Get(), 0.92f);
    }
    return S_OK;
}

}  // namespace tbf
