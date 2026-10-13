#pragma once

#include "asset_ids.h"       // mastery_icons::frame - each row's icon key
#include "mastery_display.h" // mastery_group - the list groups

#include <array>
#include <string_view>

// PLACEHOLDER (HB-0487): the Skills tab's rows, until skills are built (.claude/design/plans/skills.md sect. 7). The
// Mastery tab reads the server roster (HB-0489); only these made-up skills remain, read by skills_dialog alone.
namespace hb::client::skills_placeholder
{

	// One actionable skill: name and description keys, icon, group, stamina cost, cooldown, the mastery it needs (a
	// roster internal_name, resolved through the content cache) and whether the character has learned it.
	struct skill_row
	{
		std::string_view name_key;
		std::string_view description_key;
		mastery_icons::frame icon = mastery_icons::none;
		mastery_display::mastery_group group = mastery_display::mastery_group::melee;
		int stamina = 0;
		int cooldown_seconds = 0;
		std::string_view requires_mastery;
		int requires_rank = 0;
		bool learned = false;
	};

	inline constexpr std::array<skill_row, 4> skills{{
		{"skills.skill.dash", "skills.skill.dash.description", mastery_icons::dash,
		 mastery_display::mastery_group::melee, 15, 8, "long_sword", 50, true},
		{"skills.skill.cleave", "skills.skill.cleave.description", mastery_icons::cleave,
		 mastery_display::mastery_group::melee, 25, 12, "axe", 40, true},
		{"skills.skill.fire_arrow", "skills.skill.fire_arrow.description", mastery_icons::fire_arrow,
		 mastery_display::mastery_group::ranged, 20, 10, "archery", 30, true},
		{"skills.skill.poison_arrow", "skills.skill.poison_arrow.description", mastery_icons::poison_arrow,
		 mastery_display::mastery_group::ranged, 20, 12, "archery", 45, false},
	}};

} // namespace hb::client::skills_placeholder
