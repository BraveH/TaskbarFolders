// Compositor animations along an easing curve. They run at the screen's own rate, whatever the
// panel's thread is doing.
#pragma once
#include <dcomp.h>
#include <wrl/client.h>

namespace tbf::motion {

// CSS's cubic-bezier(x1, y1, x2, y2).
struct Curve {
    float x1, y1, x2, y2;
    // How far along the change is at a fraction of its time.
    float At(float time) const {
        if (time <= 0.0f) return 0.0f;
        if (time >= 1.0f) return 1.0f;
        const auto bezier = [](float a, float b, float s) {
            const float r = 1.0f - s;
            return 3.0f * r * r * s * a + 3.0f * r * s * s * b + s * s * s;
        };
        float low = 0.0f, high = 1.0f;
        for (int i = 0; i < 24; ++i) {
            const float middle = (low + high) / 2;
            (bezier(x1, x2, middle) < time ? low : high) = middle;
        }
        return bezier(y1, y2, (low + high) / 2);
    }
};

constexpr Curve kSettle = {0.32f, 0.72f, 0.0f, 1.0f};  // away quickly, then a long soft landing
constexpr Curve kBloom = {0.5f, 0.05f, 0.15f, 1.0f};   // gathers itself, rushes, lands softly
constexpr Curve kHeavy = {0.5f, 0.05f, 0.2f, 1.25f};   // the same, carrying a little past the end
constexpr Curve kFade = {0.33f, 0.0f, 0.67f, 1.0f};

struct Timing {
    double seconds;
    Curve curve;
    double delay = 0;
};

// False when the user has turned animation effects off (Settings > Accessibility > Visual effects):
// then everything is simply where it was going. Asked each time something is about to move, so a
// change counts at once.
inline bool Wanted() {
#ifdef TBF_TEST
    // The leak test's runs for that setting, which leave the machine's own alone.
    if (GetEnvironmentVariableW(L"TBF_TEST_STILL", nullptr, 0)) return false;
#endif
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on != FALSE;
}

// The curve as the compositor takes it: a run of cubic pieces that match its value and slope.
inline Microsoft::WRL::ComPtr<IDCompositionAnimation> Animation(IDCompositionDevice2* device, float from, float to,
                                                                const Timing& timing) {
    Microsoft::WRL::ComPtr<IDCompositionAnimation> animation;
    if (FAILED(device->CreateAnimation(&animation))) return nullptr;
    constexpr int kPieces = 20;
    const double piece = timing.seconds / kPieces;
    const double change = static_cast<double>(to) - from;
    const auto value = [&](float t) { return from + change * timing.curve.At(t); };
    const auto slope = [&](float t) {
        const float low = t > 0.001f ? t - 0.001f : 0.0f, high = t < 0.999f ? t + 0.001f : 1.0f;
        return (value(high) - value(low)) / ((high - low) * timing.seconds);
    };
    HRESULT hr = timing.delay > 0 ? animation->AddCubic(0.0, from, 0.0f, 0.0f, 0.0f) : S_OK;
    for (int i = 0; SUCCEEDED(hr) && i < kPieces; ++i) {
        const float a = static_cast<float>(i) / kPieces, b = static_cast<float>(i + 1) / kPieces;
        const double v0 = value(a), v1 = value(b), m0 = slope(a), m1 = slope(b);
        const double square = (3 * (v1 - v0) / piece - 2 * m0 - m1) / piece;
        const double cube = (2 * (v0 - v1) / piece + m0 + m1) / (piece * piece);
        hr = animation->AddCubic(timing.delay + i * piece, static_cast<float>(v0), static_cast<float>(m0),
                                 static_cast<float>(square), static_cast<float>(cube));
    }
    if (SUCCEEDED(hr)) hr = animation->End(timing.delay + timing.seconds, to);
    if (FAILED(hr)) return nullptr;
    return animation;
}

// Sets one property of a visual, clip or effect: at once, or moving from one value to another.
// `set` takes either a number or an animation.
//
// The compositor drops a number equal to the last number it was given, even when an animation has
// taken the property elsewhere since, and the animation's end value then stays. So a different
// number goes first (opacities must stay within 0 and 1), and the one asked for always counts.
template <class Set>
void Drive(IDCompositionDevice2* device, float from, float to, const Timing* timing, Set set) {
    if (timing && from != to) {
        if (const auto animation = Animation(device, from, to, *timing)) {
            set(animation.Get());
            return;
        }
    }
    set(to > 0.5f ? to - 0.5f : to + 0.5f);
    set(to);
}

// Makes a rounded-rectangle clip a circle around (x, y), going from one radius to another.
inline void Circle(IDCompositionDevice2* device, IDCompositionRectangleClip* clip, float x, float y, float from,
                   float to, const Timing* timing) {
    Drive(device, x - from, x - to, timing, [&](auto v) { clip->SetLeft(v); });
    Drive(device, y - from, y - to, timing, [&](auto v) { clip->SetTop(v); });
    Drive(device, x + from, x + to, timing, [&](auto v) { clip->SetRight(v); });
    Drive(device, y + from, y + to, timing, [&](auto v) { clip->SetBottom(v); });
    Drive(device, from, to, timing, [&](auto v) {
        clip->SetTopLeftRadiusX(v);
        clip->SetTopLeftRadiusY(v);
        clip->SetTopRightRadiusX(v);
        clip->SetTopRightRadiusY(v);
        clip->SetBottomLeftRadiusX(v);
        clip->SetBottomLeftRadiusY(v);
        clip->SetBottomRightRadiusX(v);
        clip->SetBottomRightRadiusY(v);
    });
}

}  // namespace tbf::motion
