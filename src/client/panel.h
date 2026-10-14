#pragma once

#include "renderer.h"

namespace hb::client
{

	// Draws a 1px rectangle outline (the panel border building block; also used for
	// text-box borders).
	void draw_outline(renderer& target, const rect& area, const color& line);
	// The same 1px outline drawn as dashes (a draft / sketch border): `dash` px of line, `gap` px between.
	void draw_dashed_outline(renderer& target, const rect& area, const color& line, int dash, int gap);

} // namespace hb::client
