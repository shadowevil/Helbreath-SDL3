#pragma once

#include "server/scripts/script_api.h"

#include <string>
#include <tuple>

// THE PHYSICAL ATTACK MODULE (HB-0413, split from the retired critical-and-spell base): the swings a creature strikes
// with, as settings and as declared attacks. A critical swing over one band of gaps, an optional basic swing over
// another, and whether a critical also adds the flat critical damage bonus. An entity script composes it with the
// spellcasting module (combat_script.h), or alone.
// A critical with `critical_adds_bonus_damage` off keeps its reach and its look (attack_type 2) and deals a normal
// blow (user 2026-10-08). The framework picks evenly among the swings holding the gap (attack_options.h).

namespace hb::server::scripts
{

	// One creature type's default settings: what its settings file holds until someone edits it.
	struct physical_attack_defaults
	{
		int critical_reach_tiles = 0; // the farthest gap of the critical swing; 0 = it has none
		int critical_from_tiles = 1;  // the nearest gap of the critical swing
		int basic_reach_tiles = 0;    // the farthest gap of the basic swing; 0 = it has none
		int basic_from_tiles = 1;     // the nearest gap of the basic swing
		bool critical_adds_bonus_damage = false;
	};

	struct physical_attack_settings
	{
		int critical_reach_tiles;
		int critical_from_tiles;
		int basic_reach_tiles;
		int basic_from_tiles;
		bool critical_adds_bonus_damage;

		using defaults_type = physical_attack_defaults;

		static constexpr int no_swing = 0;
		static constexpr int min_from_tiles = reach_band::adjacent_tiles;
		static constexpr int max_reach_tiles = 12; // past a creature's sight the framework clamps it anyway

		static constexpr auto fields = std::tuple{
			whole_number("critical_reach_tiles", &physical_attack_settings::critical_reach_tiles, no_swing,
			             max_reach_tiles),
			whole_number("critical_from_tiles", &physical_attack_settings::critical_from_tiles, min_from_tiles,
			             max_reach_tiles),
			whole_number("basic_reach_tiles", &physical_attack_settings::basic_reach_tiles, no_swing, max_reach_tiles),
			whole_number("basic_from_tiles", &physical_attack_settings::basic_from_tiles, min_from_tiles,
			             max_reach_tiles),
			flag("critical_adds_bonus_damage", &physical_attack_settings::critical_adds_bonus_damage)};

		explicit physical_attack_settings(const physical_attack_defaults& defaults)
			: critical_reach_tiles(defaults.critical_reach_tiles), critical_from_tiles(defaults.critical_from_tiles),
			  basic_reach_tiles(defaults.basic_reach_tiles), basic_from_tiles(defaults.basic_from_tiles),
			  critical_adds_bonus_damage(defaults.critical_adds_bonus_damage)
		{
		}

		// A band that exists starts no farther than it ends.
		[[nodiscard]] bool check(std::string& fault) const;
	};

	// Appends the critical swing and the basic swing the settings name (each only when its reach is above 0).
	void add_physical_attacks(attack_list& attacks, const physical_attack_settings& settings);

} // namespace hb::server::scripts
