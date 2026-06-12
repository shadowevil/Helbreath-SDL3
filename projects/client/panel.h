#pragma once

#include "renderer.h"

namespace hb::client
{

// Draws the standard dialog panel: faded black field with a Helbreath-toned double
// border (dark bronze outline, gold inner line). Shared by account/login/dialog UIs.
void draw_panel(renderer& target, const rect& area);

} // namespace hb::client
