#pragma once

#include "renderer.h"

namespace hb::client
{

	// Draws a 1px rectangle outline (the panel border building block; also used for
	// text-box borders).
	void draw_outline(renderer& target, const rect& area, const color& line);

} // namespace hb::client
