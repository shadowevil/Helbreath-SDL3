#pragma once

#include "renderer.h"
#include "sprite.h"

#include <cstddef>
#include <cstdint>

namespace hb::client::object_tint
{

	// HB-0662/HB-0722: tinted objects recolour at runtime through the mask sheet beside their own sheet
	// (object_art.h, "<sprite>_mask", frame for frame). The tinted copy of `frame` of `art` for the appearance_colors
	// object-usage row `color_id`, drawn as frame 0, or nullptr when the art is not on the CPU (the caller then draws
	// the plain frame). No mask, or a mask frame of another size, recolours the whole sprite (the T5 crystal). Cached
	// per (frame, tint) inside the sprite.
	[[nodiscard]] sprite* tinted_art(renderer& target, sprite& art, std::size_t frame, const sprite* masks,
	                                 std::uint16_t color_id);

} // namespace hb::client::object_tint
