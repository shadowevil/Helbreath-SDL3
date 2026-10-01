#pragma once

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

	constexpr std::uint8_t appearance_sex_count = 2;
	constexpr std::uint8_t appearance_skin_count = 3;
	constexpr std::uint8_t appearance_hair_style_count = 8;
	constexpr std::uint8_t appearance_hair_color_count = 16;
	constexpr std::uint8_t appearance_underwear_color_count = 8;

	// true when every field is within its valid range (server-side validation;
	// the client sends optimistically and the server rejects invalid values)
	constexpr bool is_valid(const appearance& look)
	{
		return look.sex < appearance_sex_count && look.skin < appearance_skin_count &&
		       look.hair_style < appearance_hair_style_count &&
		       look.hair_color < appearance_hair_color_count &&
		       look.underwear_color < appearance_underwear_color_count;
	}

} // namespace hb::shared::game