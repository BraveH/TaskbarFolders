#include "draw.h"

#include <algorithm>
#include <cwchar>

#include "theme.h"

using Microsoft::WRL::ComPtr;

namespace tbf {
namespace {

constexpr UINT32 kColors[] = {0x3B82F6, 0x10B981, 0xF59E0B, 0xEF4444, 0x8B5CF6, 0x14B8A6, 0xEC4899};

D2D1_RECT_F Rect(const Box& box) {
    return D2D1::RectF(box.left, box.top, box.right, box.bottom);
}

void Fill(ID2D1RenderTarget* target, const Box& box, float radius, ID2D1Brush* brush) {
    target->FillRoundedRectangle(D2D1::RoundedRect(Rect(box), radius, radius), brush);
}

// One outline: a rounded body with a callout pointing down at the pin.
HRESULT Outline(ID2D1RenderTarget* target, const Layout& layout, float calloutX,
                ComPtr<ID2D1PathGeometry>& geometry) {
    using namespace metrics;
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(&factory);
    ComPtr<ID2D1GeometrySink> sink;
    HRESULT hr = factory->CreatePathGeometry(&geometry);
    if (SUCCEEDED(hr)) hr = geometry->Open(&sink);
    if (FAILED(hr)) return hr;

    const float limit = kRadius + kCalloutHalfWidth + 2.0f;
    const float x = Between(calloutX, limit, layout.width - limit);
    const float r = kRadius, left = 0.5f, top = 0.5f, right = layout.width - 0.5f, bottom = layout.bodyHeight;
    const auto corner = [&](float px, float py) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(px, py), D2D1::SizeF(r, r), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    };
    sink->BeginFigure(D2D1::Point2F(left + r, top), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(right - r, top));
    corner(right, top + r);
    sink->AddLine(D2D1::Point2F(right, bottom - r));
    corner(right - r, bottom);
    sink->AddLine(D2D1::Point2F(x + kCalloutHalfWidth, bottom));
    sink->AddLine(D2D1::Point2F(x + 2.0f, bottom + kCalloutHeight - 2.0f));
    sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(x, bottom + kCalloutHeight),
                                                          D2D1::Point2F(x - 2.0f, bottom + kCalloutHeight - 2.0f)));
    sink->AddLine(D2D1::Point2F(x - kCalloutHalfWidth, bottom));
    sink->AddLine(D2D1::Point2F(left + r, bottom));
    corner(left, bottom - r);
    sink->AddLine(D2D1::Point2F(left, top + r));
    corner(left + r, top);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    return sink->Close();
}

}  // namespace

// Nearly opaque: there is no blur behind the panel, so anything letting more through makes the text
// behind compete with the labels.
D2D1_COLOR_F BubbleFill() {
    return D2D1::ColorF(Colours().body, 0.98f);
}

D2D1_COLOR_F BubbleEdge() {
    return D2D1::ColorF(Colours().edge, 0.983f);
}

D2D1_COLOR_F BubbleLine() {
    return D2D1::ColorF(Colours().ink, Colours().line);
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
        if (FAILED(dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &format)))
            return false;
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return true;
    };
    return make(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, title_) && make(12.0f, DWRITE_FONT_WEIGHT_NORMAL, label_) &&
           make(12.0f, DWRITE_FONT_WEIGHT_NORMAL, back_) && make(11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, initial_);
}

void Painter::Release() {
    title_.Reset();
    label_.Reset();
    back_.Reset();
    initial_.Reset();
    dwrite_ = nullptr;
}

float Painter::Measure(const std::wstring& text, IDWriteTextFormat* format) {
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, 4096.0f, 100.0f,
                                         &layout)))
        return 0.0f;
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

void Painter::Text(ID2D1RenderTarget* target, const std::wstring& text, IDWriteTextFormat* format, const Box& box,
                   ID2D1Brush* brush) {
    target->DrawText(text.c_str(), static_cast<UINT32>(text.size()), format, Rect(box), brush,
                     D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

Box Painter::BackButton(const wchar_t* parent, const Layout& layout) {
    const float most = layout.width * 0.32f;
    float text = parent ? Measure(Shorten(parent, back_.Get(), most), back_.Get()) : 0.0f;
    return {8.0f, 8.0f, 8.0f + text + 26.0f, 30.0f};
}

void Painter::Icon(ID2D1RenderTarget* target, const Item& item, const Box& box, float scale, IconCache& icons,
                   IWICImagingFactory* wic, const std::wstring& iconDirectory, ID2D1SolidColorBrush* brush) {
    // Snap to whole pixels, so a picture decoded at exactly that size stays sharp.
    const float side = box.right - box.left;
    const UINT pixels = static_cast<UINT>(std::lround(side * scale));
    D2D1_MATRIX_3X2_F transform;
    target->GetTransform(&transform);
    const float left = (std::floor(box.left * scale + transform._31 + 0.5f) - transform._31) / scale;
    const float top = (std::floor(box.top * scale + transform._32 + 0.5f) - transform._32) / scale;
    const Box at = {left, top, left + pixels / scale, top + pixels / scale};

    if (!item.icon.empty()) {
        if (ID2D1Bitmap* bitmap = icons.Get(target, wic, iconDirectory + L"\\" + item.icon, pixels)) {
            target->DrawBitmap(bitmap, Rect(at), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            return;
        }
    }
    if (item.isFolder) {  // a tile showing the first four things inside
        brush->SetColor(D2D1::ColorF(Colours().ink, 0.14f));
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
                Icon(target, child, mini, scale, icons, wic, iconDirectory, brush);
            }
        }
        return;
    }
    // No picture: the first letter on a colour taken from the name.
    unsigned hash = 0;
    for (const wchar_t c : item.name) hash = hash * 31 + c;
    brush->SetColor(D2D1::ColorF(kColors[hash % ARRAYSIZE(kColors)], 1.0f));
    Fill(target, at, side * 0.25f, brush);
    if (side >= 16.0f && !item.name.empty()) {
        brush->SetColor(D2D1::ColorF(0xFFFFFF, 0.95f));
        Text(target, item.name.substr(0, IS_HIGH_SURROGATE(item.name[0]) ? 2 : 1), initial_.Get(), at, brush);
    }
}

HRESULT Painter::DrawBubble(ID2D1RenderTarget* target, const Layout& layout, float calloutX) {
    ComPtr<ID2D1PathGeometry> outline;
    HRESULT hr = Outline(target, layout, calloutX, outline);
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

HRESULT Painter::DrawPage(ID2D1RenderTarget* target, const PageView& view, IconCache& icons, IWICImagingFactory* wic,
                          const std::wstring& iconDirectory, std::vector<std::wstring>& labels) {
    using namespace metrics;
    const Layout& layout = *view.layout;
    const Theme& theme = Colours();
    ComPtr<ID2D1SolidColorBrush> brush;
    const HRESULT hr = target->CreateSolidColorBrush(D2D1::ColorF(0), &brush);
    if (FAILED(hr)) return hr;
    float headerInset = 10.0f;
    if (view.back) {
        const Box button = BackButton(view.back, layout);
        headerInset = button.right + 4.0f;
        if (view.overBack) {
            brush->SetColor(D2D1::ColorF(theme.ink, 0.12f));
            Fill(target, button, 6.0f, brush.Get());
        }
        brush->SetColor(D2D1::ColorF(theme.ink, 0.85f));
        const float x = button.left + 9.0f, y = (button.top + button.bottom) / 2;
        target->DrawLine(D2D1::Point2F(x + 3.0f, y - 5.0f), D2D1::Point2F(x - 2.0f, y), brush.Get(), 1.6f);
        target->DrawLine(D2D1::Point2F(x - 2.0f, y), D2D1::Point2F(x + 3.0f, y + 5.0f), brush.Get(), 1.6f);
        brush->SetColor(D2D1::ColorF(theme.ink, 0.7f));
        Text(target, Shorten(view.back, back_.Get(), layout.width * 0.32f), back_.Get(),
             {button.left + 18.0f, button.top, button.right - 4.0f, button.bottom}, brush.Get());
    }
    brush->SetColor(D2D1::ColorF(theme.ink, 0.96f));
    const float room = layout.width - 2 * headerInset;
    if (room > 24.0f)
        Text(target, Shorten(view.title, title_.Get(), room), title_.Get(),
             {headerInset, 8.0f, layout.width - headerInset, 30.0f}, brush.Get());

    const float gridBottom = layout.gridTop + layout.GridHeight();
    if (!view.items || view.items->empty()) {
        brush->SetColor(D2D1::ColorF(theme.ink, 0.55f));
        Text(target, L"This folder is empty", label_.Get(), {0.0f, layout.gridTop, layout.width, gridBottom},
             brush.Get());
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
        const Box cell = layout.Cell(i, view.scroll);
        const bool selected = i == view.selected;
        if (selected || i == view.hover) {
            brush->SetColor(D2D1::ColorF(theme.ink, selected ? 0.15f : 0.09f));
            Fill(target, {cell.left + 3.0f, cell.top + 2.0f, cell.right - 3.0f, cell.bottom - 2.0f}, 9.0f, brush.Get());
        }
        const float iconLeft = cell.left + (kCellWidth - kIcon) / 2;
        Icon(target, item, {iconLeft, cell.top + kIconTop, iconLeft + kIcon, cell.top + kIconTop + kIcon}, view.scale,
             icons, wic, iconDirectory, brush.Get());
        // The taskbar's mark for an open program: a short bar under its icon.
        if (view.running && i < static_cast<int>(view.running->size()) && (*view.running)[i]) {
            const float middle = (cell.left + cell.right) / 2, top = cell.top + kIconTop + kIcon + 2.5f;
            brush->SetColor(D2D1::ColorF(theme.mark, 1.0f));
            Fill(target, {middle - 3.5f, top, middle + 3.5f, top + 3.0f}, 1.5f, brush.Get());
        }

        std::wstring& label = labels[i];
        if (label.empty()) label = Shorten(item.name, label_.Get(), kCellWidth - 14.0f);
        const Box text = {cell.left + 4.0f, cell.top + kLabelTop, cell.right - 4.0f,
                          cell.top + kLabelTop + kLabelHeight};
        if (selected) {
            const float half = (Measure(label, label_.Get()) + 10.0f) / 2, middle = (cell.left + cell.right) / 2;
            brush->SetColor(D2D1::ColorF(theme.accent, 1.0f));
            Fill(target, {middle - half, text.top + 1.0f, middle + half, text.bottom - 1.0f}, 5.0f, brush.Get());
        }
        brush->SetColor(D2D1::ColorF(selected ? theme.onAccent : theme.ink, 0.94f));
        Text(target, label, label_.Get(), text, brush.Get());
    }
    target->PopAxisAlignedClip();

    for (int page = 0; layout.Pages() && page < layout.pages; ++page) {
        brush->SetColor(D2D1::ColorF(theme.ink, page == layout.PageAt(view.scroll) ? 0.85f : 0.28f));
        const float radius = (std::min)(3.0f, layout.DotStride() * 0.35f);
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(layout.DotX(page), layout.DotY()), radius, radius), brush.Get());
    }

    if (layout.Scrolls()) {
        const float left = layout.width - kScrollbarWidth - 4.0f;
        const auto bar = [&](float top, float height, float opacity) {
            brush->SetColor(D2D1::ColorF(theme.ink, opacity));
            Fill(target, {left, top, left + kScrollbarWidth, top + height}, kScrollbarWidth / 2, brush.Get());
        };
        bar(layout.gridTop, layout.GridHeight(), 0.08f);
        bar(layout.ThumbTop(view.scroll), layout.ThumbHeight(), 0.42f);
    }
    return S_OK;
}

}  // namespace tbf
