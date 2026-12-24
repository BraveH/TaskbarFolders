// The bubble behind the pages: shadow, edge, body and the callout that points at the pin. Each is
// a compositor visual, so the bubble can change size smoothly without anything being redrawn.
// It also has the disc a folder's page comes out in when it is opened, which passes through the
// callout as it does through the body.
#pragma once
#include <d2d1_1.h>
#include <dcomp.h>
#include <wrl/client.h>

#include "layout.h"
#include "motion.h"

namespace tbf {

// Where the bubble is: its body in window pixels, and where along the taskbar its callout points.
struct Bubble {
    float left = 0, top = 0, right = 0, bottom = 0, tip = 0;
};

Bubble Blend(const Bubble& from, const Bubble& to, float progress);

class Chrome {
public:
    // Adds the bubble's visuals to `root`, which has no other children.
    HRESULT Create(IDCompositionDesktopDevice* device, IDCompositionVisual2* root);
    void Release();

    // Windows' colours changed: draws the one-colour pictures again, in the surfaces they have.
    // (The callout's pictures have colour too, but Prepare draws those at every opening.)
    HRESULT Recolour();

    // The pictures for a display scale. `window` is as far as the bubble can ever reach.
    HRESULT Prepare(float scale, SIZE window, Side side);
    void Set(const Bubble& at) { Apply(at, at, nullptr); }
    // Where the callout of a bubble is drawn: on the pin, but not past the body's round corners.
    float TipAt(const Bubble& bubble) const;
    D2D1_POINT_2F Point(const Bubble& bubble) const;  // the callout's very end
    void Morph(const Bubble& from, const Bubble& to, const motion::Timing& timing) { Apply(from, to, &timing); }

    // The disc: a piece of the bubble a shade lighter, with a bright rim and a shadow on what it
    // passes over. Hold takes a page, which must have no parent, and Grow takes the disc from one
    // radius to another around (x, y). Opening, it settles into the bubble at the end; closing, it
    // lifts off the bubble at the start and is gone once drawn in. Rest hides it and lets the page go.
    void Hold(IDCompositionVisual2* page);
    void Grow(float x, float y, float from, float to, const motion::Timing& timing, bool opening);
    void Rest();

    // Pages go in here, clipped to the inside of the bubble, below `Above()`.
    IDCompositionVisual2* Inside() const { return body_.Get(); }
    IDCompositionVisual2* Above() const { return disc_.Get(); }

private:
    // The shadow is a small picture cut into eight: corners that move, and sides that stretch.
    enum Part { kTopLeft, kTop, kTopRight, kLeft, kRight, kBottomLeft, kBottom, kBottomRight, kParts };
    struct Shade {
        Microsoft::WRL::ComPtr<IDCompositionVisual2> visual;
        Microsoft::WRL::ComPtr<IDCompositionScaleTransform> stretch;
    };
    struct Fill {  // one colour, spread as far as needed
        Microsoft::WRL::ComPtr<IDCompositionVisual2> visual;
        Microsoft::WRL::ComPtr<IDCompositionSurface> surface;
    };
    struct Round {  // one colour, cut to a circle
        Microsoft::WRL::ComPtr<IDCompositionVisual2> visual;
        Microsoft::WRL::ComPtr<IDCompositionRectangleClip> circle;
        Microsoft::WRL::ComPtr<IDCompositionEffectGroup> strength;
        Fill fill;
    };
    static constexpr int kShadows = 4;  // circles of faint black, each wider: the disc's shadow
    // The callout's share of the disc: a layer for each shadow, the rim and the face, each with the
    // disc's own circle and strength over a picture of the callout (and the face's tint on that). A
    // layer stays still, so that its circle is where the disc's is; the pictures follow the callout.
    static constexpr int kTipLayers = kShadows + 2;
    static constexpr int kTipPictures = kTipLayers + 1;
    struct Picture {
        Microsoft::WRL::ComPtr<IDCompositionSurface> surface;
        SIZE size = {};
        bool upright = false;
    };

    HRESULT MakeFill(Fill& fill, const D2D1_COLOR_F& color);
    HRESULT PaintFill(Fill& fill, const D2D1_COLOR_F& color);
    HRESULT MakeRound(Round& round, const D2D1_COLOR_F& color, IDCompositionVisual2* parent,
                      IDCompositionVisual2* below);
    void Apply(const Bubble& from, const Bubble& to, const motion::Timing* timing);

    IDCompositionDesktopDevice* device_ = nullptr;  // owned by the panel
    Shade shade_[kParts];
    Microsoft::WRL::ComPtr<IDCompositionVisual2> edge_, body_, tip_;
    Microsoft::WRL::ComPtr<IDCompositionRectangleClip> edgeClip_, bodyClip_;
    Fill edgeFill_, bodyFill_;

    Microsoft::WRL::ComPtr<IDCompositionVisual2> disc_, face_, held_;
    Microsoft::WRL::ComPtr<IDCompositionEffectGroup> discFade_, tintStrength_;
    Microsoft::WRL::ComPtr<IDCompositionRectangleClip> faceCircle_;
    Round shadows_[kShadows], rim_;
    Fill faceFill_, tint_;

    Microsoft::WRL::ComPtr<IDCompositionVisual2> tipDisc_, tipLayers_[kTipLayers], tipPictures_[kTipPictures];

    Picture shadowPicture_, tipPicture_;
    Picture tipShade_, tipRim_, tipLight_;  // the callout in black, in the rim's colour and in white
    float scale_ = 1, margin_ = 0, corner_ = 0;  // of the shadow's pieces, in pixels
    Side side_ = Side::Bottom;
    float tipTall_ = 0;  // the callout's picture, away from the body, in pixels
};

}  // namespace tbf
