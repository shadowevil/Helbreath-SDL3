#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

// PLACEHOLDER (HB-0487): the Skills and Mastery window's rows, until the server sends the real roster
// (.claude/design/plans/skills.md sect. 7). Every figure here is made up for the layout; nothing reads it but
// skills_dialog. When the roster lands, the names move to the content cache and this file is retired.
namespace hb::client::skills_placeholder
{

	// The list groups, in display order.
	enum class skill_group : std::uint8_t
	{
		melee,
		ranged,
		magic,
		defense,
	};

	inline constexpr std::array<std::string_view, 4> group_name_keys{
		"skills.group.melee", "skills.group.ranged", "skills.group.magic", "skills.group.defense"};

	// One rank bonus: the rank that unlocks it and its label. A mastery's bonuses are rows, so a tier is added as data.
	struct rank_bonus
	{
		int rank = 0;
		std::string_view label_key;
	};

	// The physical attack masteries' single bonus today: critical strikes at rank 100.
	inline constexpr std::array<rank_bonus, 1> attack_bonuses{{{100, "skills.rank_bonus.master_critical"}}};
	inline constexpr std::span<const rank_bonus> no_bonuses{};

	// One mastery: its name key, group, rank (0..100), progress toward the next point (0..1), how it rises and the
	// bonuses its ranks unlock.
	struct mastery_row
	{
		std::string_view name_key;
		skill_group group = skill_group::melee;
		int rank = 0;
		double next_point = 0.0;
		std::string_view raised_by_key;
		std::span<const rank_bonus> bonuses;
	};

	inline constexpr int mastery_rank_max = 100;
	inline constexpr int mastery_points_cap = 700; // the 1999 DEF_MAXSKILLPOINTS total

	inline constexpr std::array<mastery_row, 12> masteries{{
		{"skills.mastery.hand_to_hand", skill_group::melee, 31, 0.42, "skills.raised_by.hand_to_hand", attack_bonuses},
		{"skills.mastery.short_sword", skill_group::melee, 62, 0.15, "skills.raised_by.short_sword", attack_bonuses},
		{"skills.mastery.long_sword", skill_group::melee, 88, 0.37, "skills.raised_by.long_sword", attack_bonuses},
		{"skills.mastery.fencing", skill_group::melee, 9, 0.80, "skills.raised_by.fencing", attack_bonuses},
		{"skills.mastery.axe", skill_group::melee, 14, 0.05, "skills.raised_by.axe", attack_bonuses},
		{"skills.mastery.hammer", skill_group::melee, 0, 0.0, "skills.raised_by.hammer", attack_bonuses},
		{"skills.mastery.staff", skill_group::melee, 5, 0.61, "skills.raised_by.staff", attack_bonuses},
		{"skills.mastery.archery", skill_group::ranged, 40, 0.28, "skills.raised_by.archery", attack_bonuses},
		{"skills.mastery.magic", skill_group::magic, 55, 0.50, "skills.raised_by.magic", no_bonuses},
		{"skills.mastery.magic_resistance", skill_group::magic, 22, 0.12, "skills.raised_by.magic_resistance", no_bonuses},
		{"skills.mastery.shield", skill_group::defense, 30, 0.66, "skills.raised_by.shield", no_bonuses},
		{"skills.mastery.poison_resistance", skill_group::defense, 12, 0.90, "skills.raised_by.poison_resistance", no_bonuses},
	}};

	// One actionable skill: name and description keys, group, stamina cost, cooldown, the mastery it needs and
	// whether the character has learned it.
	struct skill_row
	{
		std::string_view name_key;
		std::string_view description_key;
		skill_group group = skill_group::melee;
		int stamina = 0;
		int cooldown_seconds = 0;
		std::string_view requires_mastery_key;
		int requires_rank = 0;
		bool learned = false;
	};

	inline constexpr std::array<skill_row, 5> skills{{
		{"skills.skill.dash", "skills.skill.dash.description", skill_group::melee, 15, 8,
		 "skills.mastery.long_sword", 50, true},
		{"skills.skill.cleave", "skills.skill.cleave.description", skill_group::melee, 25, 12, "skills.mastery.axe",
		 40, true},
		{"skills.skill.fire_arrow", "skills.skill.fire_arrow.description", skill_group::ranged, 20, 10,
		 "skills.mastery.archery", 30, true},
		{"skills.skill.poison_arrow", "skills.skill.poison_arrow.description", skill_group::ranged, 20, 12,
		 "skills.mastery.archery", 45, false},
		{"skills.skill.roll_back", "skills.skill.roll_back.description", skill_group::ranged, 10, 6,
		 "skills.mastery.archery", 20, false},
	}};

} // namespace hb::client::skills_placeholder
