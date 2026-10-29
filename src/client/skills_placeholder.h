#pragma once

#include "mastery_display.h" // mastery_group - the list groups

#include <array>

// PLACEHOLDER (HB-0487, HB-0534): the Skills tab's rows, until skills are built (.claude/design/plans/partial/skills.md
// sect. 7). The Mastery tab reads the server roster (HB-0489); this tab only shows four unnamed draft rows under
// their group headings, read by skills_dialog alone. No names, costs or requirements are invented here.
namespace hb::client::skills_placeholder
{

	struct skill_row
	{
		mastery_display::mastery_group group = mastery_display::mastery_group::melee;
	};

	inline constexpr std::array<skill_row, 4> skills{{
		{mastery_display::mastery_group::melee},
		{mastery_display::mastery_group::melee},
		{mastery_display::mastery_group::ranged},
		{mastery_display::mastery_group::ranged},
	}};

} // namespace hb::client::skills_placeholder
