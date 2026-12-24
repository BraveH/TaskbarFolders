#include "chrome.h"

#include <cmath>

#include "draw.h"
#include "layout.h"
#include "theme.h"

using Microsoft::WRL::ComPtr;

namespace tbf {
namespace {

constexpr float kSlice = 2.0f;         // pixels of straight shadow, stretched along each side
constexpr float kCornerReach = 40.0f;  // units from the shadow's outer edge that a corner takes up
constexpr float kTipHalf = 16.0f;      // half the width of the callout's picture, in units
constexpr float kTipHeight = 13.0f;
constexpr UINT kSwatch = 16;           // the side of a one-colour picture, in pixels
// The disc a folder's page opens in: how it stands out from the bubble around it.
constexpr float kRim = 1.6f;                           // width of its bright edge, in units
constexpr float kShadowReach[] = {3.0f, 7.0f, 13.0f, 22.0f};  // how far past the rim each shadow goes
constexpr float kShadowDark = 0.11f;                   // of each shadow
constexpr float kTint = 0.09f;                         // white over its face
constexpr float kBeyond = 32.0f;       // how far a fill runs past the window

// Draws into a surface, which is made again only when a larger one is needed. `paint` gets a
// context working in units, with the surface's top left at the origin.
template <class Paint>
HRESULT DrawSurface(IDCompositionDesktopDevice* device, ComPtr<IDCompositionSurface>& surface, SIZE& have, SIZE need,
                    float scale, Paint paint) {
    HRESULT hr = S_OK;
    if (!surface || have.cx < need.cx || have.cy < need.cy) {
        surface.Reset();
        have = {};
        hr = device->CreateSurface(need.cx, need.cy, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED,
                                   &surface);
        if (SUCCEEDED(hr)) have = need;
    }
    ComPtr<ID2D1DeviceContext> context;
    POINT offset = {};
    if (SUCCEEDED(hr)) hr = surface->BeginDraw(nullptr, IID_PPV_ARGS(&context), &offset);
    if (FAILED(hr)) return hr;
    const float x = static_cast<float>(offset.x), y = static_cast<float>(offset.y);
    context->SetDpi(96.0f, 96.0f);
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    context->PushAxisAlignedClip(D2D1::RectF(x, y, x + have.cx, y + have.cy), D2D1_ANTIALIAS_MODE_ALIASED);
    context->Clear(D2D1::ColorF(0, 0.0f));
    context->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(x, y));
    hr = paint(context.Get());
    context->SetTransform(D2D1::Matrix3x2F::Identity());
    context->PopAxisAlignedClip();
    const HRESULT ended = surface->EndDraw();
    return FAILED(hr) ? hr : ended;
}

// The point of the callout, hanging from a body whose bottom is one unit down the picture, in one
// colour, with its two slopes lined unless `edge` is null.
HRESULT DrawTip(ID2D1RenderTarget* target, const D2D1_COLOR_F& fill, const D2D1_COLOR_F* edge) {
    ComPtr<ID2D1Factory> factory;
    target->GetFactory(&factory);
    const float x = kTipHalf, half = metrics::kCalloutHalfWidth, point = 1.0f + metrics::kCalloutHeight;
    const auto path = [&](ComPtr<ID2D1PathGeometry>& geometry, bool closed) {
        ComPtr<ID2D1GeometrySink> sink;
        HRESULT hr = factory->CreatePathGeometry(&geometry);
        if (SUCCEEDED(hr)) hr = geometry->Open(&sink);
        if (FAILED(hr)) return hr;
        // The fill starts at the top of the picture, to cover the body's edge under the callout;
        // the line runs down the two slopes only.
        sink->BeginFigure(D2D1::Point2F(x + half, closed ? 0.0f : 1.0f), D2D1_FIGURE_BEGIN_FILLED);
        if (closed) sink->AddLine(D2D1::Point2F(x + half, 1.0f));
        sink->AddLine(D2D1::Point2F(x + 2.0f, point - 2.0f));
        sink->AddQuadraticBezier(
            D2D1::QuadraticBezierSegment(D2D1::Point2F(x, point), D2D1::Point2F(x - 2.0f, point - 2.0f)));
        sink->AddLine(D2D1::Point2F(x - half, 1.0f));
        if (closed) sink->AddLine(D2D1::Point2F(x - half, 0.0f));
        sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        return sink->Close();
    };
    ComPtr<ID2D1PathGeometry> shape, line;
    ComPtr<ID2D1SolidColorBrush> brush;
    HRESULT hr = path(shape, true);
    if (SUCCEEDED(hr)) hr = path(line, false);
    if (SUCCEEDED(hr)) hr = target->CreateSolidColorBrush(fill, &brush);
    if (FAILED(hr)) return hr;
    target->FillGeometry(shape.Get(), brush.Get());
    if (!edge) return S_OK;
    brush->SetColor(*edge);
    target->DrawGeometry(line.Get(), brush.Get(), 1.0f);
    return S_OK;
}

}  // namespace

Bubble Blend(const Bubble& from, const Bubble& to, float progress) {
    const auto mix = [progress](float a, float b) { return a + (b - a) * progress; };
    return {mix(from.left, to.left), mix(from.top, to.top), mix(from.right, to.right), mix(from.bottom, to.bottom),
            mix(from.tip, to.tip)};
}

HRESULT Chrome::PaintFill(Fill& fill, const D2D1_COLOR_F& color) {
    SIZE have = {};
    if (fill.surface) have = {kSwatch, kSwatch};
    return DrawSurface(device_, fill.surface, have, {kSwatch, kSwatch}, 1.0f, [&](ID2D1RenderTarget* target) {
        ComPtr<ID2D1SolidColorBrush> brush;
        const HRESULT made = target->CreateSolidColorBrush(color, &brush);
        if (SUCCEEDED(made)) target->FillRectangle(D2D1::RectF(0, 0, kSwatch, kSwatch), brush.Get());
        return made;
    });
}

HRESULT Chrome::Recolour() {
    HRESULT hr = PaintFill(edgeFill_, BubbleEdge());
    if (SUCCEEDED(hr)) hr = PaintFill(bodyFill_, BubbleFill());
    if (SUCCEEDED(hr)) hr = PaintFill(faceFill_, BubbleFill());
    if (SUCCEEDED(hr)) hr = PaintFill(rim_.fill, D2D1::ColorF(Colours().rim, 1.0f));
    return hr;
}

HRESULT Chrome::MakeFill(Fill& fill, const D2D1_COLOR_F& color) {
    HRESULT hr = device_->CreateVisual(&fill.visual);
    if (SUCCEEDED(hr)) hr = PaintFill(fill, color);
    if (SUCCEEDED(hr)) hr = fill.visual->SetContent(fill.surface.Get());
    // Every pixel is the same, so there is nothing to smooth between them.
    if (SUCCEEDED(hr))
        hr = fill.visual->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    return hr;
}

HRESULT Chrome::Create(IDCompositionDesktopDevice* device, IDCompositionVisual2* root) {
    device_ = device;
    IDCompositionVisual2* last = nullptr;
    const auto add = [&](IDCompositionVisual2* visual) {
        const HRESULT added = root->AddVisual(visual, last != nullptr, last);
        last = visual;
        return added;
    };
    HRESULT hr = S_OK;
    for (Shade& shade : shade_) {
        if (SUCCEEDED(hr)) hr = device->CreateVisual(&shade.visual);
        if (SUCCEEDED(hr)) hr = device->CreateScaleTransform(&shade.stretch);
        if (SUCCEEDED(hr)) hr = add(shade.visual.Get());
    }
    if (SUCCEEDED(hr)) hr = device->CreateVisual(&edge_);
    if (SUCCEEDED(hr)) hr = device->CreateVisual(&body_);
    if (SUCCEEDED(hr)) hr = device->CreateVisual(&tip_);
    if (SUCCEEDED(hr)) hr = device->CreateRectangleClip(&edgeClip_);
    if (SUCCEEDED(hr)) hr = device->CreateRectangleClip(&bodyClip_);
    if (SUCCEEDED(hr)) hr = MakeFill(edgeFill_, BubbleEdge());
    if (SUCCEEDED(hr)) hr = MakeFill(bodyFill_, BubbleFill());

    // The disc, from the bottom up: its shadow, its rim, then its face with the page on it.
    if (SUCCEEDED(hr)) hr = device->CreateVisual(&disc_);
    if (SUCCEEDED(hr)) hr = disc_->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_LAYER);  // fades as one piece
    if (SUCCEEDED(hr)) hr = device->CreateEffectGroup(&discFade_);
    if (SUCCEEDED(hr)) hr = disc_->SetEffect(discFade_.Get());
    IDCompositionVisual2* under = nullptr;
    for (Round& shadow : shadows_) {
        if (SUCCEEDED(hr)) hr = MakeRound(shadow, D2D1::ColorF(0x000000, 1.0f), disc_.Get(), under);
        under = shadow.visual.Get();
    }
    if (SUCCEEDED(hr)) hr = MakeRound(rim_, D2D1::ColorF(Colours().rim, 1.0f), disc_.Get(), under);
    if (SUCCEEDED(hr)) hr = device->CreateVisual(&face_);
    if (SUCCEEDED(hr)) hr = device->CreateRectangleClip(&faceCircle_);
    if (SUCCEEDED(hr)) hr = face_->SetClip(faceCircle_.Get());
    if (SUCCEEDED(hr)) hr = MakeFill(faceFill_, BubbleFill());
    if (SUCCEEDED(hr)) hr = MakeFill(tint_, D2D1::ColorF(0xFFFFFF, 1.0f));
    if (SUCCEEDED(hr)) hr = device->CreateEffectGroup(&tintStrength_);
    if (SUCCEEDED(hr)) hr = tint_.visual->SetEffect(tintStrength_.Get());
    if (SUCCEEDED(hr)) hr = device->CreateVisual(&held_);
    if (SUCCEEDED(hr)) hr = face_->AddVisual(faceFill_.visual.Get(), FALSE, nullptr);
    if (SUCCEEDED(hr)) hr = face_->AddVisual(tint_.visual.Get(), TRUE, faceFill_.visual.Get());
    if (SUCCEEDED(hr)) hr = face_->AddVisual(held_.Get(), TRUE, tint_.visual.Get());
    if (SUCCEEDED(hr)) hr = disc_->AddVisual(face_.Get(), TRUE, rim_.visual.Get());

    // The disc again for the callout, sharing its circles and strengths, so that there is nothing
    // to keep in step.
    if (SUCCEEDED(hr)) hr = device->CreateVisual(&tipDisc_);
    if (SUCCEEDED(hr)) hr = tipDisc_->SetOpacityMode(DCOMPOSITION_OPACITY_MODE_LAYER);
    if (SUCCEEDED(hr)) hr = tipDisc_->SetEffect(discFade_.Get());
    for (int i = 0; SUCCEEDED(hr) && i < kTipLayers; ++i) {
        IDCompositionRectangleClip* circle = i < kShadows    ? shadows_[i].circle.Get()
                                             : i == kShadows ? rim_.circle.Get()
                                                             : faceCircle_.Get();
        hr = device->CreateVisual(&tipLayers_[i]);
        if (SUCCEEDED(hr)) hr = tipLayers_[i]->SetClip(circle);
        if (SUCCEEDED(hr) && i <= kShadows)
            hr = tipLayers_[i]->SetEffect((i < kShadows ? shadows_[i].strength : rim_.strength).Get());
        if (SUCCEEDED(hr)) hr = tipDisc_->AddVisual(tipLayers_[i].Get(), i != 0, i ? tipLayers_[i - 1].Get() : nullptr);
    }
    for (int i = 0; SUCCEEDED(hr) && i < kTipPictures; ++i) {
        const bool tint = i == kTipLayers;  // on the face, over the face's own picture
        hr = device->CreateVisual(&tipPictures_[i]);
        if (SUCCEEDED(hr) && tint) hr = tipPictures_[i]->SetEffect(tintStrength_.Get());
        if (SUCCEEDED(hr))
            hr = tipLayers_[tint ? kTipLayers - 1 : i]->AddVisual(tipPictures_[i].Get(), tint,
                                                                 tint ? tipPictures_[i - 1].Get() : nullptr);
    }

    if (SUCCEEDED(hr)) hr = add(edge_.Get());
    if (SUCCEEDED(hr)) hr = add(body_.Get());
    if (SUCCEEDED(hr)) hr = add(tip_.Get());
    if (SUCCEEDED(hr)) hr = add(tipDisc_.Get());
    if (SUCCEEDED(hr)) hr = edge_->AddVisual(edgeFill_.visual.Get(), FALSE, nullptr);
    if (SUCCEEDED(hr)) hr = body_->AddVisual(bodyFill_.visual.Get(), FALSE, nullptr);
    if (SUCCEEDED(hr)) hr = body_->AddVisual(disc_.Get(), TRUE, bodyFill_.visual.Get());
    if (SUCCEEDED(hr)) hr = edge_->SetClip(edgeClip_.Get());
    if (SUCCEEDED(hr)) hr = body_->SetClip(bodyClip_.Get());
    if (SUCCEEDED(hr)) Rest();
    return hr;
}

void Chrome::Release() {
    for (Shade& shade : shade_) shade = {};
    edgeFill_ = bodyFill_ = faceFill_ = tint_ = {};
    for (Round& shadow : shadows_) shadow = {};
    rim_ = {};
    disc_.Reset();
    face_.Reset();
    held_.Reset();
    discFade_.Reset();
    tintStrength_.Reset();
    faceCircle_.Reset();
    edge_.Reset();
    body_.Reset();
    tip_.Reset();
    edgeClip_.Reset();
    bodyClip_.Reset();
    tipDisc_.Reset();
    for (auto& layer : tipLayers_) layer.Reset();
    for (auto& picture : tipPictures_) picture.Reset();
    shadowPicture_ = tipPicture_ = tipShade_ = tipRim_ = tipLight_ = {};
    device_ = nullptr;
}

HRESULT Chrome::Prepare(float scale, SIZE window, Side side) {
    using namespace metrics;
    scale_ = scale;
    side_ = side;
    margin_ = std::round(kShadow * scale);
    corner_ = std::round(kCornerReach * scale);
    const float whole = 2 * corner_ + kSlice;
    const LONG pixels = static_cast<LONG>(whole);
    HRESULT hr = DrawSurface(
        device_, shadowPicture_.surface, shadowPicture_.size, {pixels, pixels}, scale, [&](ID2D1RenderTarget* target) {
            ComPtr<ID2D1Factory> factory;
            target->GetFactory(&factory);
            ComPtr<ID2D1RoundedRectangleGeometry> outline;
            ComPtr<ID2D1SolidColorBrush> brush;
            const float inset = margin_ / scale, outer = (whole - margin_) / scale;
            HRESULT made = factory->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(D2D1::RectF(inset, inset, outer, outer), Colours().corner, Colours().corner), &outline);
            if (SUCCEEDED(made)) made = target->CreateSolidColorBrush(D2D1::ColorF(0), &brush);
            if (SUCCEEDED(made)) DrawBubbleShadow(target, outline.Get(), brush.Get());
            return made;
        });
    // Drawn as for a bar below and turned to where the bar is, with whole pixels up to the body's edge.
    tipTall_ = std::ceil(kTipHeight * scale);
    const LONG along = static_cast<LONG>(std::ceil(2 * kTipHalf * scale)), away = static_cast<LONG>(tipTall_);
    const SIZE tip = Upright(side) ? SIZE{away, along} : SIZE{along, away};
    const float tall = tipTall_ / scale;
    const D2D1_MATRIX_3X2_F turn = side == Side::Top    ? D2D1::Matrix3x2F(1, 0, 0, -1, 0, tall)
                                   : side == Side::Left  ? D2D1::Matrix3x2F(0, 1, -1, 0, tall, 0)
                                   : side == Side::Right ? D2D1::Matrix3x2F(0, 1, 1, 0, 0, 0)
                                                         : D2D1::Matrix3x2F::Identity();
    const auto drawTip = [&](Picture& picture, const D2D1_COLOR_F& fill, const D2D1_COLOR_F* edge) {
        if (Upright(side) != picture.upright) picture = Picture();  // the one there is lies the other way
        picture.upright = Upright(side);
        return DrawSurface(device_, picture.surface, picture.size, tip, scale, [&](ID2D1RenderTarget* target) {
            D2D1_MATRIX_3X2_F now;
            target->GetTransform(&now);
            target->SetTransform(*D2D1::Matrix3x2F::ReinterpretBaseType(&turn) * *D2D1::Matrix3x2F::ReinterpretBaseType(&now));
            return DrawTip(target, fill, edge);
        });
    };
    const D2D1_COLOR_F edge = BubbleLine(), dark = D2D1::ColorF(0x000000), light = D2D1::ColorF(0xFFFFFF);
    const D2D1_COLOR_F rim = D2D1::ColorF(Colours().rim, 1.0f);
    if (SUCCEEDED(hr)) hr = drawTip(tipPicture_, BubbleFill(), &edge);
    if (SUCCEEDED(hr)) hr = drawTip(tipShade_, dark, &dark);
    if (SUCCEEDED(hr)) hr = drawTip(tipRim_, rim, &rim);
    if (SUCCEEDED(hr)) hr = drawTip(tipLight_, light, nullptr);
    if (SUCCEEDED(hr)) hr = tip_->SetContent(tipPicture_.surface.Get());
    for (int i = 0; SUCCEEDED(hr) && i < kTipPictures; ++i) {
        const Picture& picture = i < kShadows    ? tipShade_
                                 : i == kShadows ? tipRim_
                                 : i < kTipLayers ? tipPicture_
                                                  : tipLight_;
        hr = tipPictures_[i]->SetContent(picture.surface.Get());
    }

    // Which part of the shadow's picture each piece shows.
    const float middle = corner_ + kSlice;
    const float from[3] = {0.0f, corner_, middle}, to[3] = {corner_, middle, whole};
    static constexpr int kAt[kParts][2] = {{0, 0}, {1, 0}, {2, 0}, {0, 1}, {2, 1}, {0, 2}, {1, 2}, {2, 2}};
    for (int part = 0; SUCCEEDED(hr) && part < kParts; ++part) {
        const int column = kAt[part][0], row = kAt[part][1];
        Shade& shade = shade_[part];
        hr = shade.visual->SetContent(shadowPicture_.surface.Get());
        if (SUCCEEDED(hr)) hr = shade.visual->SetClip(D2D1::RectF(from[column], from[row], to[column], to[row]));
        if (column != 1 && row != 1) continue;  // a corner only moves
        shade.stretch->SetCenterX(column == 1 ? corner_ : 0.0f);
        shade.stretch->SetCenterY(row == 1 ? corner_ : 0.0f);
        if (SUCCEEDED(hr)) hr = shade.visual->SetTransform(shade.stretch.Get());
    }

    const D2D1_MATRIX_3X2_F spread =
        D2D1::Matrix3x2F::Scale((window.cx + 2 * kBeyond) / kSwatch, (window.cy + 2 * kBeyond) / kSwatch) *
        D2D1::Matrix3x2F::Translation(-kBeyond, -kBeyond);
    Fill* fills[] = {&edgeFill_, &bodyFill_, &faceFill_, &tint_, &rim_.fill};
    for (Fill* fill : fills)
        if (SUCCEEDED(hr)) hr = fill->visual->SetTransform(spread);
    for (Round& shadow : shadows_)
        if (SUCCEEDED(hr)) hr = shadow.fill.visual->SetTransform(spread);

    const auto round = [](IDCompositionRectangleClip* clip, float radius) {
        clip->SetTopLeftRadiusX(radius);
        clip->SetTopLeftRadiusY(radius);
        clip->SetTopRightRadiusX(radius);
        clip->SetTopRightRadiusY(radius);
        clip->SetBottomLeftRadiusX(radius);
        clip->SetBottomLeftRadiusY(radius);
        clip->SetBottomRightRadiusX(radius);
        clip->SetBottomRightRadiusY(radius);
    };
    round(edgeClip_.Get(), Colours().corner * scale);
    round(bodyClip_.Get(), (Colours().corner - 1.0f) * scale);
    return hr;
}

float Chrome::TipAt(const Bubble& bubble) const {
    const float inside = (Colours().corner + metrics::kCalloutHalfWidth + 2.0f) * scale_;
    return Upright(side_) ? Between(bubble.tip, bubble.top + inside, bubble.bottom - inside)
                          : Between(bubble.tip, bubble.left + inside, bubble.right - inside);
}

D2D1_POINT_2F Chrome::Point(const Bubble& bubble) const {
    const float out = metrics::kCalloutHeight * scale_, at = TipAt(bubble);
    switch (side_) {
        case Side::Top: return {at, bubble.top - out};
        case Side::Left: return {bubble.left - out, at};
        case Side::Right: return {bubble.right + out, at};
        default: return {at, bubble.bottom + out};
    }
}

// Every position and size here is a straight line in the body's edges, so animating each of them
// along the same curve keeps the pieces together all the way.
void Chrome::Apply(const Bubble& from, const Bubble& to, const motion::Timing* timing) {
    using namespace metrics;
    const auto drive = [&](float a, float b, auto set) { motion::Drive(device_, a, b, timing, set); };

    const float line = scale_;  // the edge is one unit wide
    for (int inner = 0; inner < 2; ++inner) {
        IDCompositionRectangleClip* clip = inner ? bodyClip_.Get() : edgeClip_.Get();
        const float in = inner * line;
        drive(from.left + in, to.left + in, [&](auto v) { clip->SetLeft(v); });
        drive(from.top + in, to.top + in, [&](auto v) { clip->SetTop(v); });
        drive(from.right - in, to.right - in, [&](auto v) { clip->SetRight(v); });
        drive(from.bottom - in, to.bottom - in, [&](auto v) { clip->SetBottom(v); });
    }

    // The shadow's pieces. A piece is moved by where the picture's own top left would end up, so
    // the near ones and the stretched ones (which grow from their near end) share one position.
    const float across = corner_ + kSlice;  // from one corner piece of the picture to the opposite one
    struct Places {
        float left, right, top, bottom, width, height;
    };
    const auto places = [&](const Bubble& b) {
        const float left = b.left - margin_, top = b.top - margin_;
        const float right = b.right + margin_ - corner_, bottom = b.bottom + margin_ - corner_;  // of far corners
        return Places{left,
                      right - across,
                      top,
                      bottom - across,
                      (right - left - corner_) / kSlice,
                      (bottom - top - corner_) / kSlice};
    };
    const Places a = places(from), b = places(to);
    const auto move = [&](Part part, float x0, float x1, float y0, float y1) {
        IDCompositionVisual2* visual = shade_[part].visual.Get();
        drive(x0, x1, [&](auto v) { visual->SetOffsetX(v); });
        drive(y0, y1, [&](auto v) { visual->SetOffsetY(v); });
    };
    move(kTopLeft, a.left, b.left, a.top, b.top);
    move(kTop, a.left, b.left, a.top, b.top);
    move(kTopRight, a.right, b.right, a.top, b.top);
    move(kLeft, a.left, b.left, a.top, b.top);
    move(kRight, a.right, b.right, a.top, b.top);
    move(kBottomLeft, a.left, b.left, a.bottom, b.bottom);
    move(kBottom, a.left, b.left, a.bottom, b.bottom);
    move(kBottomRight, a.right, b.right, a.bottom, b.bottom);
    for (const Part part : {kTop, kBottom})
        drive(a.width, b.width, [&](auto v) { shade_[part].stretch->SetScaleX(v); });
    for (const Part part : {kLeft, kRight})
        drive(a.height, b.height, [&](auto v) { shade_[part].stretch->SetScaleY(v); });

    // The callout's picture reaches one unit into the body, over its edge.
    const auto tipAt = [&](const Bubble& bubble) -> D2D1_POINT_2F {
        const float along = TipAt(bubble) - kTipHalf * scale_;
        switch (side_) {
            case Side::Top: return {along, bubble.top + line - tipTall_};
            case Side::Left: return {bubble.left + line - tipTall_, along};
            case Side::Right: return {bubble.right - line, along};
            default: return {along, bubble.bottom - line};
        }
    };
    const D2D1_POINT_2F tipFrom = tipAt(from), tipTo = tipAt(to);
    drive(tipFrom.x, tipTo.x, [&](auto v) {
        tip_->SetOffsetX(v);
        for (auto& picture : tipPictures_) picture->SetOffsetX(v);
    });
    drive(tipFrom.y, tipTo.y, [&](auto v) {
        tip_->SetOffsetY(v);
        for (auto& picture : tipPictures_) picture->SetOffsetY(v);
    });
}

HRESULT Chrome::MakeRound(Round& round, const D2D1_COLOR_F& color, IDCompositionVisual2* parent,
                          IDCompositionVisual2* below) {
    HRESULT hr = device_->CreateVisual(&round.visual);
    if (SUCCEEDED(hr)) hr = device_->CreateRectangleClip(&round.circle);
    if (SUCCEEDED(hr)) hr = device_->CreateEffectGroup(&round.strength);
    if (SUCCEEDED(hr)) hr = MakeFill(round.fill, color);
    if (SUCCEEDED(hr)) hr = round.visual->SetClip(round.circle.Get());
    if (SUCCEEDED(hr)) hr = round.visual->SetEffect(round.strength.Get());
    if (SUCCEEDED(hr)) hr = round.visual->AddVisual(round.fill.visual.Get(), FALSE, nullptr);
    // Above `below`; the first goes in alone.
    if (SUCCEEDED(hr)) hr = parent->AddVisual(round.visual.Get(), below != nullptr, below);
    return hr;
}

void Chrome::Hold(IDCompositionVisual2* page) {
    held_->AddVisual(page, FALSE, nullptr);
}

// The rim and the shadows are the same circle, a fixed distance wider, so they stay with the face.
void Chrome::Grow(float x, float y, float from, float to, const motion::Timing& timing, bool opening) {
    const auto circle = [&](IDCompositionRectangleClip* clip, float wider) {
        motion::Circle(device_, clip, x, y, from + wider, to + wider, &timing);
    };
    const float rim = kRim * scale_;
    circle(faceCircle_.Get(), 0.0f);
    circle(rim_.circle.Get(), rim);
    for (int i = 0; i < kShadows; ++i) circle(shadows_[i].circle.Get(), rim + kShadowReach[i] * scale_);

    // What sets the disc apart goes as it takes over the whole bubble, or comes as it draws in.
    const motion::Timing apart = opening ? motion::Timing{timing.seconds * 0.4, motion::kFade, timing.seconds * 0.55}
                                         : motion::Timing{timing.seconds * 0.3, motion::kFade};
    const auto strength = [&](IDCompositionEffectGroup* group, float full) {
        motion::Drive(device_, opening ? full : 0.0f, opening ? 0.0f : full, &apart,
                      [&](auto v) { group->SetOpacity(v); });
    };
    strength(rim_.strength.Get(), 1.0f);
    strength(tintStrength_.Get(), kTint);
    for (Round& shadow : shadows_) strength(shadow.strength.Get(), kShadowDark);

    // The whole of it: there at once when opening, and gone at the end of closing.
    const motion::Timing show = opening ? motion::Timing{0.06, motion::kFade}
                                        : motion::Timing{0.13, motion::kFade, timing.seconds - 0.13};
    motion::Drive(device_, opening ? 0.0f : 1.0f, opening ? 1.0f : 0.0f, &show,
                  [&](auto v) { discFade_->SetOpacity(v); });
}

void Chrome::Rest() {
    // Through Drive, which makes it count after the animation that showed the disc.
    motion::Drive(device_, 0.0f, 0.0f, nullptr, [&](auto v) { discFade_->SetOpacity(v); });
    held_->RemoveAllVisuals();
}

}  // namespace tbf
