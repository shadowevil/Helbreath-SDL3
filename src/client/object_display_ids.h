#pragma once

#include "shared/game/tile_geometry.h"

#include <cstdint>

namespace hb::client
{

	// Named map-object display ids. An id is derived from its baked cell (object_sheet_cell_of), so add art
	// only at the END of the last object sheet: inserting renumbers every gameobjects row after it.

	// the mailbox pair (sprites/objects/04 frames 6/7), baked 2026-09-08 and deliberately unplaced; past the
	// generated shadow/tree tables (ids 0..1030), whose defaults suit a post-mounted box
	inline constexpr std::uint16_t mailbox_sw_display_id = 1031;
	inline constexpr std::uint16_t mailbox_se_display_id = 1032;

	// the cells those ids resolve to, restated so a change to the sheet stride breaks the build here
	inline constexpr std::uint16_t mailbox_sheet_index = 4;
	inline constexpr std::uint16_t mailbox_sw_frame_index = 6;
	inline constexpr std::uint16_t mailbox_se_frame_index = 7;

	static_assert(mailbox_sw_display_id
	                  == mailbox_sheet_index * hb::shared::game::objects_per_sheet + mailbox_sw_frame_index + 1,
	              "mailbox_sw_display_id no longer resolves to sprites/objects/04 frame 6");
	static_assert(mailbox_se_display_id
	                  == mailbox_sheet_index * hb::shared::game::objects_per_sheet + mailbox_se_frame_index + 1,
	              "mailbox_se_display_id no longer resolves to sprites/objects/04 frame 7");

} // namespace hb::client
