#pragma once

#include "shared/game/tile_geometry.h"

#include <cstdint>

namespace hb::client
{

	// NAMED MAP-OBJECT DISPLAY IDS - the durable, tracked record of what a particular baked object cell
	// means. Read this before adding art to sprites/objects, and add a name here when you do.
	//
	// An object display_id is DERIVED BY ARITHMETIC from the cell the art was baked into
	// (hb::shared::game::object_sheet_cell_of), not stored in any table, and the build-time tool that used
	// to mint these ids is gone from the tree - so nothing else in tracked source says what an id draws.
	//
	// TO ADD ART SAFELY: append to the END of the LAST object sheet only. Inserting earlier silently
	// renumbers every later object, and world.db holds ~50,794 gameobjects rows that reference these ids
	// by number; the arithmetic also assumes every earlier sheet is exactly full, so measure frame counts
	// before appending (1030 is the last id in use: 00-03 hold 256 each, 04 holds 6).

	// THE MAILBOX PAIR - two facing variants of a post-mounted box prop, baked 2026-09-08, ART PRESENT AND
	// DELIBERATELY UNPLACED (no gameobjects row references either id today; a future mailbox feature
	// places them through server object data with no further client change). Both 40x60, pivots authored
	// in the asset (sprites/objects/04, frames 6/7) and restated here only so the derivation survives -
	// see the report filed for this sweep for the full pivot measurement and the pinned static_asserts'
	// rationale.
	// Neither id is in the two generated per-id tables (object_shadow_table.h / object_tree_table.h, sized
	// 1031 for ids 0..1030); falling past them defaults to "casts a shadow" / "not a tree" and no
	// light_emitters.json entry (opt-in, so no entry = no light) - all correct for a post-mounted box.
	// If either table is ever regenerated, it should grow to 1033 to cover these two ids explicitly.
	inline constexpr std::uint16_t mailbox_sw_display_id = 1031;
	inline constexpr std::uint16_t mailbox_se_display_id = 1032;

	// The cells those ids resolve to, spelled out so that a change to the baked sheet stride breaks the
	// build HERE instead of silently re-pointing the art at some other object. (object_sheet_cell_of is
	// not constexpr, so this restates its arithmetic rather than calling it.)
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
