#pragma once

#include "shared/game/tile_geometry.h"

#include <cstdint>

namespace hb::client
{

	// NAMED MAP-OBJECT DISPLAY IDS - the durable, tracked record of what a particular baked object cell
	// means. Read this before adding art to sprites/objects, and add a name here when you do.
	//
	// WHY THIS FILE EXISTS. An object display_id is not stored in any table: it is DERIVED BY ARITHMETIC
	// from the cell the art was baked into (hb::shared::game::object_sheet_cell_of - sprite =
	// (display_id - 1) / objects_per_sheet, frame = (display_id - 1) % objects_per_sheet). The build-time
	// object_registry.json that used to mint these ids lives under working/reference/analysis/map_data/, which is
	// GITIGNORED, and the tool that drove it (assetc) is gone from the tree - so nothing in tracked source
	// says what a given id draws. Without a name here, freshly baked art is an anonymous cell that the
	// feature which needs it has to rediscover by eye.
	//
	// HOW TO ADD ART SAFELY. Append to the END of the LAST object sheet and nowhere else. That mints the
	// next free ids and cannot re-point an existing object; inserting anywhere earlier silently renumbers
	// every object after it, and world.db holds ~50,794 gameobjects rows that reference these ids by
	// number. The arithmetic also assumes every sheet before the last is exactly full, so measure the
	// frame counts before appending (00-03 held exactly 256 each and 04 held 6 when the mailboxes went
	// in, which is what makes 1030 the last id in use).

	// THE MAILBOX PAIR - two facing variants of the same prop, baked 2026-09-08 for a mailbox system that
	// does not exist yet. THE ART IS PRESENT AND DELIBERATELY UNPLACED: no gameobjects row references
	// either id, and nothing draws them. A future mailbox feature places them through the server's object
	// data; the client needs no further change to render one. (Two temporary gameobjects rows did place
	// them on `default` at (132,38) and (136,38) on 2026-09-08, purely to eyeball the art in world; they
	// were removed the same day. Anything that renumbers these cells while such an insert stands breaks
	// it visibly, which is the reason the ids are pinned by static_assert below.)
	//
	// Both are 40x60 tight crops of a post-mounted box - the same dimensions, unlike the first bake whose
	// two variants differed by 2 px - about 1.88 tiles at tile_pixels = 32. THE ART WAS RE-AUTHORED 2026-09-08 -
	// the first bake was 61x89 / 61x91, i.e. 2.8 tiles, which stood taller than the player character and
	// read wrong. Their per-frame pivots are authored in the ASSET (sprites/objects/04, frames 6 and 7)
	// and are recorded here only so the derivation survives - the client reads them from the sheet, never
	// from this file. The rule used, which is the convention the 600 ported 1999 object frames follow
	// (measured: crop-centre offset from tile centre has median -0.5 px, art bottom has median 35 px
	// below the tile's top-left anchor):
	//   - vertical:   the art's bottom row sits on the tile's bottom edge, so pivot_y = tile_pixels - h
	//                 (-28 for both). The object stands on its base rather than floating centred.
	//   - horizontal: the POST AXIS - not the crop centre - lands on the tile centre, so
	//                 pivot_x = tile_pixels / 2 - post_x (sw -5, se -2). The post is measured at the
	//                 sprite's narrowest rows: sw x 17..25 (post_x 21), se x 15..22 (post_x 18.5, taken
	//                 as 18 because that is the exact mirror of sw's 21 about the crop centre 19.5). The
	//                 two post axes therefore sit 1.5 px either side of the crop centre. Measured
	//                 straight, se's axis lands 0.5 px off that mirror - the two silhouettes differ in 80
	//                 of 2400 alpha samples, all antialias fringe down the post - so the pair are
	//                 near-mirrors, not pixel-exact ones; the rounding above absorbs it.
	// That also keeps each frame's ground contact inside the shadow caster's anchor band, which scans the
	// one tile width right of column -pivot_x (shadow.cpp), so a placed mailbox hinges its shadow on the
	// post rather than on a splayed foot.
	//
	// NEITHER ID IS IN THE TWO GENERATED PER-ID TABLES (object_shadow_table.h / object_tree_table.h, both
	// sized 1031 for ids 0..1030, both generated from the gitignored registry). Falling past them is safe
	// and, as it happens, correct: object_casts_shadow() defaults an unknown id to "casts a shadow" and
	// object_is_tree() to "not a tree", which is what a post-mounted box wants. They also carry no
	// light_emitters.json entry, which is opt-in - light_emitters::find() returns nullptr and the object
	// simply emits no light. If either table is ever regenerated, expect it to grow to 1033.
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
