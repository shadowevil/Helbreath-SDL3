#pragma once

#include "server/scripts/script_api.h"
#include "shared/game/attack_reach.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <tuple>
#include <vector>

// THE SPELLCASTING MODULE (HB-0413, split from the retired critical-and-spell base): the spells a creature casts, as a
// settings list and as declared attacks. Each spell has its id, the band of gaps it casts over, its chance (the share
// of ALL the creature's attacks, user 2026-10-08: "50% chance is for the full range"), an optional aim past the target
// (exactly N tiles, or a random 0..N) and an optional cast pause. The framework rolls the spells first and a miss
// falls to the swings (attack_options.h). An entity script composes it with the physical attack module, or alone.
// Every spell goes out carried by a swing's motion with no blow (HB-0401): the creature has no cast animation.

namespace hb::server::scripts
{

	// The share of all attacks a roster spell takes by default (user 2026-10-08: a 50% chance to cast at any point).
	inline constexpr int default_cast_chance_percent = 50;

	// One spell as the script's code ships it: a checked spell_ref and its default numbers.
	struct spell_default
	{
		spell_ref spell;
		int from_tiles = reach_band::adjacent_tiles;
		int to_tiles = 0;
		int chance_percent = 0;
		int aim_behind_tiles = 0;
		bool aim_behind_random = false; // false: exactly aim_behind_tiles; true: a random 0..aim_behind_tiles
		int cooldown_ms = 0;
	};

	// One spell as the settings file holds it.
	struct spell_setting
	{
		std::int32_t spell_id = 0;
		int from_tiles = reach_band::adjacent_tiles;
		int to_tiles = 0;
		int chance_percent = 0;
		int aim_behind_tiles = 0;
		bool aim_behind_random = false;
		int cooldown_ms = 0;

		[[nodiscard]] static spell_setting of(const spell_default& shipped);
	};

	struct spellcasting_settings
	{
		std::vector<spell_setting> spells;

		using defaults_type = std::span<const spell_default>;

		static constexpr std::size_t max_spells = 4; // attack_list::capacity leaves room for two swings besides
		static constexpr int min_spell_id = 1;
		static constexpr int max_spell_id = 65'535; // spells.id fits the wire's u16
		static constexpr int max_cast_tiles = hb::shared::game::attack_reach_tiles; // the shared attack circle's radius: no cast reaches farther
		static constexpr int min_chance_percent = 1;
		static constexpr int max_aim_behind_tiles = 6;
		static constexpr int max_cooldown_ms = 60'000;

		struct list_field
		{
			static constexpr std::string_view key = "spells";
			[[nodiscard]] bool read(const nlohmann::json& value, spellcasting_settings& settings,
			                        std::string& fault) const;
			void write(nlohmann::ordered_json& document, const spellcasting_settings& settings) const;
		};
		static constexpr auto fields = std::tuple{list_field{}};

		explicit spellcasting_settings(std::span<const spell_default> shipped);

		// Each spell's band starts no farther than it ends.
		[[nodiscard]] bool check(std::string& fault) const;
	};

	// Appends one spell attack per listed spell.
	void add_spell_attacks(attack_list& attacks, const spellcasting_settings& settings);

} // namespace hb::server::scripts
