// The small line drawings beside the rows of a menu: those of Lucide (lucide.dev; its licence is in LICENSE-LUCIDE), which the
// menus of RustyFiles have.
#pragma once
#include <d2d1_1.h>

namespace tbf {

enum class Sign { None, Open, Admin, Location, Properties, Grid, Rename, Remove, Edit, Close, End, Settings, Keep };

// `side` across, its corner at `x`, `y`, in the brush's colour.
void DrawSign(ID2D1RenderTarget* target, Sign sign, float x, float y, float side, ID2D1Brush* brush);

}  // namespace tbf
