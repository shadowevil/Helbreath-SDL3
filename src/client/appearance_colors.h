#pragma once

#include "renderer.h"

#include "shared/game/appearance.h"

#include <array>
#include <cstdint>

namespace hb::client::appearance
{

	// Character appearance colours, measured from the original and applied at render time (appearance is
	// data, never baked). Sized by the shared counts, so a value added without a tint is a compile error.

	// skin: multiply tints over the white-skin body paks, the measured Wm/Ym/Bm per-channel ratios
	inline constexpr std::array<color, hb::shared::game::appearance_skin_count> skin_tints = {{
		{255, 255, 255, 255}, // white (base art)
		{219, 191, 161, 255}, // yellow (x 0.86, 0.75, 0.63)
		{140, 104, 61, 255},  // black (x 0.55, 0.41, 0.24)
	}};

	// underwear: multiply tints over the grayscale base, reproducing the original's eight single-hue ramps
	inline constexpr std::array<color, hb::shared::game::appearance_underwear_color_count>
		underwear_tints_male = {{
		{130, 14, 14, 255},   // red
		{140, 70, 14, 255},   // orange
		{168, 153, 14, 255},  // yellow
		{13, 87, 12, 255},    // green
		{25, 13, 130, 255},   // blue
		{70, 70, 70, 255},    // gray
		{101, 17, 147, 255},  // purple
		{160, 160, 160, 255}, // white
	}};

	inline constexpr std::array<color, hb::shared::game::appearance_underwear_color_count>
		underwear_tints_female = {{
		{121, 53, 97, 255},   // pink (base art hue)
		{133, 109, 39, 255},  // tan
		{171, 221, 217, 255}, // pale aqua
		{159, 140, 139, 255}, // rose gray
		{57, 83, 79, 255},    // dark teal
		{42, 65, 110, 255},   // navy
		{224, 174, 46, 255},  // gold
		{215, 188, 212, 255}, // lavender
	}};

	// hair: multiply tints over the grayscale masks; our palette matches 1999's additive shifts by intent
	inline constexpr std::array<color, hb::shared::game::appearance_hair_color_count> hair_tints = {{
		{140, 45, 38, 255},   // 0 dark red
		{220, 125, 45, 255},  // 1 orange
		{190, 150, 100, 255}, // 2 light brown
		{80, 160, 70, 255},   // 3 green
		{70, 130, 230, 255},  // 4 bright blue
		{50, 65, 160, 255},   // 5 dark blue
		{175, 95, 185, 255},  // 6 mauve
		{55, 50, 48, 255},    // 7 black
		{185, 120, 185, 255}, // 8 orchid
		{175, 115, 70, 255},  // 9 auburn
		{110, 120, 200, 255}, // 10 blue violet
		{165, 120, 220, 255}, // 11 violet
		{210, 80, 70, 255},   // 12 red
		{95, 105, 235, 255},  // 13 royal blue
		{95, 175, 95, 255},   // 14 forest green
		{185, 165, 95, 255},  // 15 dark blonde
	}};

	// the three layer tints one appearance resolves to, shared by every renderer; indices wrap defensively
	struct appearance_tints
	{
		color skin;
		color underwear;
		color hair;
	};

	[[nodiscard]] constexpr appearance_tints tints_for(const hb::shared::game::appearance& look)
	{
		namespace game = hb::shared::game;
		constexpr std::uint8_t female_sex_value = 1; // shared/game/appearance.h: sex 0 = male, 1 = female
		const bool female = (look.sex % game::appearance_sex_count) == female_sex_value;
		const std::size_t underwear_index = look.underwear_color % game::appearance_underwear_color_count;
		return {
			skin_tints[look.skin % game::appearance_skin_count],
			female ? underwear_tints_female[underwear_index] : underwear_tints_male[underwear_index],
			hair_tints[look.hair_color % game::appearance_hair_color_count],
		};
	}

} // namespace hb::client::appearance
