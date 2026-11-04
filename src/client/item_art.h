#pragma once

#include "appearance_colors.h"
#include "renderer.h"
#include "sprite.h"
#include "sprite_collection.h"

#include "shared/net/protocol.h"

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <optional>

namespace hb::client
{
	class content_cache;
}

namespace hb::client::item_art
{

	// What to draw for one item frame: the atlas frame itself, or its tinted copy (HB-0441), drawn as `frame`.
	struct frame_ref
	{
		sprite* art = nullptr;
		std::size_t frame = 0;
	};

	// The art for `display_id`'s `frame` in the item atlas sprite `atlas_sprite` (item_catalog's ground / inventory
	// / equip_atlas_sprite): recolored through its tint mask (the same frame of the mask sheet)
	// when the item has a tint (`color_id`, or the testing override), else the plain frame. Never null.
	[[nodiscard]] frame_ref resolve(renderer& target, sprite_collection& atlases, std::size_t atlas_sprite,
	                                int display_id, int frame, const appearance::item_color& piece_color);

	// An item definition's colour id (items cache, HB-0450); 0 = untinted, or an unknown item.
	// (usage item, the luminance recolor).
	[[nodiscard]] appearance::item_color color_of_item(const content_cache& content, int item_id);

	// A piece's colour id: the one it came with on the wire when set, else its item definition's (HB-0475).
	// Always usage item: the wire carries the definition colour (HB-0569). Instance colours (usage armor, or weapon
	// on right_hand / two_hand / bow) wait for the server to send them.
	[[nodiscard]] appearance::item_color color_of_piece(const content_cache& content, int item_id,
	                                                    std::uint16_t wire_color_id);

	// HB-0840: an owned COPY's colour (plan sect. 9): its dye, else its affix's tint (the affixes cache), else its
	// item definition's; id 0 = untinted. For rows whose wire colour_id is the dye (bag, storage, mail, buy-back);
	// worn and ground pieces arrive resolved and take color_of_piece (or this with affix 0, the same thing).
	[[nodiscard]] appearance::item_color color_of_copy(const content_cache& content, int item_id, std::uint16_t dye_id,
	                                                   int affix_id);

	// The tint an item draws with: the testing override for its display, else its colour id in the appearance
	// palette under the colour's own usage; nullopt = untinted (colour id 0).
	[[nodiscard]] std::optional<appearance::palette_tint> tint_for(int display_id, const appearance::item_color& piece_color);

#ifdef DEF_CLAUDE_TESTING
	inline constexpr int any_display = -1;
	// Forces a tint on one display (or every display with any_display); nullopt clears it. Bridge: set_item_tint.
	void force_tint(int display_id, std::optional<appearance::palette_tint> tint);
#endif

} // namespace hb::client::item_art
