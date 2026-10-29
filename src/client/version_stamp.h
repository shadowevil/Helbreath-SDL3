#pragma once

#include "renderer.h"
#include "ui_colors.h"

namespace hb::client
{

	struct screen_context;

	// The "client <release>" stamp every screen that shows one draws through draw_version_stamp (versioning/
	// version_display.md): one place, one face, one look, so no screen can drift from the others.
	inline constexpr int version_stamp_margin = 8;                // logical px from the window's left and bottom edges
	inline constexpr float version_stamp_size_ratio = 0.5f;       // the stamp's face is half the body text's size (HB-0352)
	inline constexpr float version_stamp_opacity = 0.8f;          // the whole stamp, shadow included, draws this opaque
	inline constexpr float version_stamp_min_scale = 0.01f;       // guards the device-scale division before presentation
	// inks: ui_colors::version_stamp_ink over ui_colors::front_end_text_shadow, both before the opacity

	// Draws the stamp in the WINDOW's bottom-left corner, in output space: it hugs the real corner rather than the
	// pillarboxed 4:3 view. The face is rasterised at a WHOLE output-pixel size and drawn 1:1 at integer pixels, so it
	// never resamples (HB-0352). Regular (not bold) general face.
	void draw_version_stamp(renderer& target, screen_context& ctx);

} // namespace hb::client
