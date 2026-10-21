#pragma once

#include "content_box.h"
#include "renderer.h"

namespace hb::client
{

	class sprite;

	// A nine-slice built whole, then rendered with ONE draw call (HB-0546, the first user is the kit button).
	//
	// Every piece (corners, tiled edges, tiled centre) becomes quads in target pixels in one list, snapped so that
	// neighbouring pieces share edges exactly, and the list is submitted through renderer::draw_pixel_quads. The
	// pieces sample the sprite's own sheet texture, so no texture is baked per size: any `dest` size costs nothing.
	//
	// `density` is the sheet's bake density (atlas px per logical px). The art scale is the pixels one logical px
	// covers over that density; a piece is its atlas size times that scale, rounded to whole pixels, and the 1:1
	// case (scale 1) copies the art texel for texel. Returns false (nothing drawn) when the batch cannot be honoured
	// (no sheet texture, or a debug render scale), so the caller draws the ordinary way.
	bool draw_nine_slice_batched(renderer& target, sprite& kit, const nine_slice_frames& frames, const rect& dest,
	                             float density, const color& tint = untinted_color,
	                             pixel_blend blend = pixel_blend::alpha);

} // namespace hb::client
