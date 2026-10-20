#pragma once

#include "shared/game/animation_table.h"

#include <cstdint>

namespace hb::shared::game
{

	// What an entity looks like, as plain byte values that travel the wire verbatim (no 1999 nibble packing and its
	// 15-per-category cap).
	struct appearance
	{
		std::uint8_t sex = 0;             // 0 male, 1 female
		std::uint8_t skin = 0;            // skin tint index (appearance_colors)
		std::uint8_t hair_style = 0;
		std::uint8_t hair_color = 0;
		std::uint8_t underwear_color = 0;
	};

	// What an appearance_colors row colours (world table, HB-0442). Starts at 1, so 0 is never a usage.
	enum class appearance_usage : std::uint8_t
	{
		skin = 1,
		hair = 2,
		underwear = 3,
		armor = 4,
		weapon = 5,
		item = 6, // an item DEFINITION's fixed tint (items.color_id, HB-0450), e.g. a potion's colour
		object = 7, // a map-object type's runtime tint (gameobjects.color_id, HB-0662), e.g. a gem rock
	};
	// How an appearance_colors row tints art (HB-0569): signed offsets added per pixel (the 1999 item colours), or the
	// luminance recolor (authored tints, e.g. potions). Stored as appearance_colors.blend_mode.
	enum class tint_blend : std::uint8_t
	{
		add = 0,
		luminance = 1,
	};

	constexpr appearance_usage appearance_usage_first = appearance_usage::skin;
	constexpr appearance_usage appearance_usage_last = appearance_usage::object;

	constexpr std::uint8_t appearance_sex_count = 2;

	// true when sex and hair style (below the animation table's hair count, HB-0544) are in range and no colour is 0.
	// The colour ids are valid only when hb_world appearance_colors holds them for their usage (HB-0442) - a table
	// check the server makes beside this.
	[[nodiscard]] inline bool is_valid(const appearance& look)
	{
		return look.sex < appearance_sex_count && look.hair_style < animations().hair_style_count && look.skin != 0 &&
		       look.hair_color != 0 && look.underwear_color != 0;
	}

} // namespace hb::shared::game