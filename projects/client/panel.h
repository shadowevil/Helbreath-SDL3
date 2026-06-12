#pragma once

#include "renderer.h"

#include <cstdint>

namespace hb::client
{

// Draws the standard dialog panel: faded black field with a Helbreath-toned double
// border (dark bronze outline, gold inner line). Shared by account/login/dialog UIs.
void draw_panel(renderer& target, const rect& area);

// Draws a 1px rectangle outline (the panel border building block; also used for
// text-box borders).
void draw_outline(renderer& target, const rect& area, const color& line);

// The original's overlay reveal: PutTransSprite25 ramped art in over frame counts
// 15..20 at the nominal 60 fps (exit page overlay, login plate). Approximated as a
// linear alpha ramp until the renderer grows additive draws.
inline constexpr double original_overlay_fade_start_seconds = 15.0 / 60.0;
inline constexpr double original_overlay_fade_end_seconds = 20.0 / 60.0;

// 0 before start_seconds, 255 from end_seconds, linear in between.
[[nodiscard]] std::uint8_t ramp_alpha(double elapsed, double start_seconds, double end_seconds);

} // namespace hb::client
