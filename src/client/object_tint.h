#pragma once

#include "renderer.h"
#include "sprite.h"
#include "sprite_collection.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hb::client
{
	class asset_archives;
}

namespace hb::client::object_tint
{

	// HB-0662: tinted objects recolour at runtime through sprites/object_masks. The mask group loads into the same
	// collection from object_mask_slot_base (the art sheets stay far below it), so mask sheet N is slot
	// object_mask_slot_base + N and masks art sheet N, frame for frame.
	inline constexpr std::string_view object_mask_group = "sprites/object_masks";
	inline constexpr std::size_t object_mask_slot_base = 32;

	// Loads the map-object art (sprites/objects) and its tint masks (sprites/object_masks), keeping the CPU pixels
	// only of the sheets a runtime tint reads: every mask sheet and each art sheet that HAS a mask sheet (HB-0662),
	// so new tinted art needs only its mask. Both load sites (the loading stage and the in-game fallback) call
	// this, so the keep list lives once.
	[[nodiscard]] bool load_object_art(renderer& target, const asset_archives& archives, sprite_collection& sprites,
	                                   std::string_view art_group);

	// The tinted copy of object `display_id`'s art for the appearance_colors object-usage row `color_id`, drawn as
	// frame 0, or nullptr when the art or its mask is not on the CPU (the caller then draws the plain frame). A mask
	// frame that is a placeholder or another size recolors the whole sprite instead (the T5 crystal). Cached per
	// (frame, tint) inside the sprite.
	[[nodiscard]] sprite* tinted_art(renderer& target, sprite_collection& sprites, std::uint16_t display_id,
	                                 std::uint16_t color_id);

} // namespace hb::client::object_tint
