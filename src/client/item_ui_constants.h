#pragma once

#include <array>

namespace hb::client
{

	// Item double-click (there is no native one): a second press on the same item inside this window and slop.
	// Shared by every window hosting interactive items so the feel is identical across them.
	constexpr double item_double_click_window = 0.35; // seconds the first press stays "armed" for a second
	constexpr int item_double_click_slop = 6;         // max cursor drift (px) between the two presses

	// The 1999 on-doll equip-overlay anchors, shared by every paper-doll view (Character sheet, portrait).
	// Indexed by equip_position 1..13, with separate male/female columns.
	struct slot_anchor
	{
		int male_x = 0;
		int male_y = 0;
		int female_x = 0;
		int female_y = 0;
	};
	inline constexpr int doll_anchor_count = 16;
	inline constexpr std::array<slot_anchor, doll_anchor_count> doll_anchors{{
		{171, 290, 171, 290}, {72, 135, 72, 139},  {171, 290, 171, 290}, {171, 290, 171, 290},
		{171, 290, 171, 290}, {171, 290, 171, 290}, {35, 120, 35, 120},   {90, 170, 84, 175},
		{57, 186, 60, 191},   {57, 186, 60, 191},   {32, 193, 32, 193},   {98, 182, 98, 182},
		{41, 137, 45, 143},
		{57, 186, 60, 191}, // bow: its art was authored for the 1999 two-hand anchor (HB-0460)
		{171, 290, 171, 290}, // finger: an item position only; a worn ring draws on right_finger / left_finger
		{171, 290, 171, 290}, // full_body: a body suit's art sits on the reference point, as chest armour does
	}};
	inline constexpr int doll_ref_x = 171;
	inline constexpr int doll_ref_y = 290;
	inline constexpr int doll_female_sex = 1; // the appearance sex that reads the female column

	// A slot's overlay offset from the doll reference point, added to the caller's draw origin. False when
	// the slot has no doll overlay (equip_position out of range).
	inline constexpr bool doll_anchor_offset(int equip_position, int sex, int& off_x, int& off_y)
	{
		if (equip_position < 1 || equip_position >= doll_anchor_count)
		{
			return false;
		}
		const slot_anchor& a = doll_anchors[equip_position];
		off_x = (sex == doll_female_sex ? a.female_x : a.male_x) - doll_ref_x;
		off_y = (sex == doll_female_sex ? a.female_y : a.male_y) - doll_ref_y;
		return true;
	}

} // namespace hb::client
