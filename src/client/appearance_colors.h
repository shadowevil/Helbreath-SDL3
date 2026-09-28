#pragma once

#include "renderer.h"

#include "shared/game/appearance.h"

#include <array>

namespace hb::client::appearance
{

	// Character appearance colors - all measured from the original stage/source and
	// applied DYNAMICALLY at render time (.claude/design/decisions.md: appearance is data, never
	// baked). This header is a forerunner of the gamedata "game colors" cache table.
	// Array sizes are tied to the shared appearance counts: adding a value in
	// shared/game/appearance.h without a tint here is a compile error, not an
	// out-of-bounds read.

	// Skin: multiply tints over the white-skin body paks. Measured per-channel ratios
	// between Wm/Ym/Bm (frame-identical recolors; June 2026 analysis).
	inline constexpr std::array<color, hb::shared::game::appearance_skin_count> skin_tints = {{
		{255, 255, 255, 255}, // white (base art)
		{219, 191, 161, 255}, // yellow (x 0.86, 0.75, 0.63)
		{140, 104, 61, 255},  // black (x 0.55, 0.41, 0.24)
	}};

	// Underwear: multiply tints over the grayscale-base underwear paks. The original's
	// 8 baked styles are exact single-hue brightness ramps (stddev 0.00); these tints
	// reproduce them: tint = measured ratio x the recipe's grayscale_base reference.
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

	// Hair: multiply tints over the grayscale hair masks - the SAME mechanism as skin
	// and underwear (user ruling: one uniform dynamic system). REMAKE-designed palette:
	// the original tinted a green-toned base with signed additive shifts
	// (_GetHairColorRGB: 0 dark red (14,-5,-5), 1 orange (20,0,0), 2 light brown
	// (22,13,-10), 3 green (0,10,0), 4 bright blue (0,0,22), 5 dark blue (-5,-5,15),
	// 6 mauve (15,-5,16), 7 black (-6,-6,-6), 8 (10,3,10), 9 (10,3,-10), 10 (-10,3,10),
	// 11 (10,3,20), 12 (21,3,3), 13 (3,3,25), 14 (3,11,3), 15 (6,8,0) in 5-bit add
	// units) - additive brightening does not map onto multiply, so these values are
	// designed to match each entry's INTENT. Pure data: tune freely.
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

	// The three layer tints one appearance resolves to - the single lookup the world
	// renderer, the panel dolls and the test tooling all share. Indices are wrapped
	// defensively; the server rejects out-of-range values before they ever persist.
	struct appearance_tints
	{
		color skin;
		color underwear;
		color hair;
	};

	[[nodiscard]] constexpr appearance_tints tints_for(const hb::shared::game::appearance& look)
	{
		namespace game = hb::shared::game;
		const bool female = (look.sex % game::appearance_sex_count) == 1;
		const std::size_t underwear_index = look.underwear_color % game::appearance_underwear_color_count;
		return {
			skin_tints[look.skin % game::appearance_skin_count],
			female ? underwear_tints_female[underwear_index] : underwear_tints_male[underwear_index],
			hair_tints[look.hair_color % game::appearance_hair_color_count],
		};
	}

} // namespace hb::client::appearance
