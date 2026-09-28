#pragma once

#include <array>

namespace hb::client
{

	// Item double-click (there is no native double-click event): a second press on the same item within this
	// time window and pixel slop of the first is treated as a double-click - it equips a bag item or unequips a
	// worn slot. Shared by every window that hosts interactive items (inventory panel, inventory dialog, and the
	// character sheet's equip slots) so the feel stays identical across them.
	constexpr double item_double_click_window = 0.35; // seconds the first press stays "armed" for a second
	constexpr int item_double_click_slop = 6;         // max cursor drift (px) between the two presses

	// The on-doll equip-overlay anchor table from the 1999 client - the ONE source shared by every paper-doll
	// view (the Character sheet doll and the action-bar portrait) so a placement tweak lands in both at once. Indexed by equip_position 1..12; each overlay anchors off the doll reference point, with
	// separate male/female columns.
	struct slot_anchor
	{
		int male_x, male_y, female_x, female_y;
	};
	inline constexpr int doll_anchor_count = 13;
	inline constexpr std::array<slot_anchor, doll_anchor_count> doll_anchors{{
		{171, 290, 171, 290}, {72, 135, 72, 139},  {171, 290, 171, 290}, {171, 290, 171, 290},
		{171, 290, 171, 290}, {171, 290, 171, 290}, {35, 120, 35, 120},   {90, 170, 84, 175},
		{57, 186, 60, 191},   {57, 186, 60, 191},   {32, 193, 32, 193},   {98, 182, 98, 182},
		{41, 137, 45, 143},
	}};
	inline constexpr int doll_ref_x = 171;
	inline constexpr int doll_ref_y = 290;

	// The on-doll overlay offset for an equip slot (equip_position 1..12) at the given sex (0 male, 1 female): the
	// slot's anchor relative to the doll reference point, which the caller adds to its own draw origin (and/or a
	// frame pivot). Returns false when the slot has no doll overlay (equip_position out of range).
	inline constexpr bool doll_anchor_offset(int equip_position, int sex, int& off_x, int& off_y)
	{
		if (equip_position < 1 || equip_position >= doll_anchor_count)
		{
			return false;
		}
		const slot_anchor& a = doll_anchors[equip_position];
		off_x = (sex == 1 ? a.female_x : a.male_x) - doll_ref_x;
		off_y = (sex == 1 ? a.female_y : a.male_y) - doll_ref_y;
		return true;
	}

}
