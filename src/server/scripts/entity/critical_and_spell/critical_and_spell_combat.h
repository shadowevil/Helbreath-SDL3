#pragma once

#include "server/scripts/script_api.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>

// THE CRITICAL-AND-SPELL COMBAT STYLE (HB-0401 guards, HB-0410 cyclops and hellhound; user 2026-10-07: "they need to
// always critical strike (no sound other than their normal attack sound). And they cast the Lightning spell for
// longer than their range of critical attacks"). One shared base for every creature that strikes this way: the three
// guards, the cyclops and the hellhound differ only in their default settings and their creature.
// Two declared attacks (HB-0405), so the framework picks by the gap (user, 2026-10-07: "IF we cast the lightning
// spell, the damage for the attack becomes 0, and the spell damage is taken instead"): within critical_reach_tiles a
// critical swing; past it, out to cast_max_tiles, a swing that carries the ranged spell from its own mana (no blow,
// the spell's damage lands). Without the mana, or inside its cast pause (the cast cooldown, HB-0404), the spell is
// not usable, so it closes to its critical reach. Who it hunts is its behavior script's (if any); this declares only
// how it strikes, and subscribes no hook.

namespace hb::server::scripts
{

	// One creature type's default settings: what its settings file holds until someone edits it.
	struct critical_and_spell_defaults
	{
		int critical_reach_tiles = 0; // a target this near or nearer takes a critical swing
		std::int32_t ranged_spell_id = 0; // cast at a target past the reach; 0 = never casts
		int cast_max_tiles = 0;       // the farthest gap the spell swing reaches; past it it closes in
		int cast_pause_ms = 0;        // the cast's cooldown: the least time from one cast to the next
	};

	// Every critical-and-spell script's settings file: its key table and bounds. A creature's own settings struct
	// derives from this and passes its defaults.
	struct critical_and_spell_settings
	{
		int critical_reach_tiles;
		std::int32_t ranged_spell_id;
		int cast_max_tiles;
		int cast_pause_ms;

		// The spell all of them cast by default, checked against the spell catalog at link.
		static constexpr spell_ref lightning = {.id = 18, .internal_name = "lightning"};
		static constexpr int min_reach_tiles = 1;           // adjacent
		static constexpr int spell_past_critical_tiles = 1; // the spell swing starts one tile past the critical
		static constexpr int max_critical_reach_tiles = 12; // past a creature's sight the framework clamps it anyway
		static constexpr int no_spell = 0;
		static constexpr int max_spell_id = 65'535;         // spells.id fits the wire's u16
		static constexpr int min_cast_max_tiles = 5;        // the guards' bound, kept: inside it every creature's spell swing fits
		static constexpr int max_cast_max_tiles = 13;       // Lightning's own cast range
		static constexpr int no_pause = 0;
		static constexpr int max_cast_pause_ms = 60'000;

		static constexpr auto fields = std::tuple{
			whole_number("critical_reach_tiles", &critical_and_spell_settings::critical_reach_tiles, min_reach_tiles,
			             max_critical_reach_tiles),
			whole_number("ranged_spell_id", &critical_and_spell_settings::ranged_spell_id, no_spell, max_spell_id),
			whole_number("cast_max_tiles", &critical_and_spell_settings::cast_max_tiles, min_cast_max_tiles,
			             max_cast_max_tiles),
			whole_number("cast_pause_ms", &critical_and_spell_settings::cast_pause_ms, no_pause, max_cast_pause_ms)};

		explicit critical_and_spell_settings(const critical_and_spell_defaults& defaults)
			: critical_reach_tiles(defaults.critical_reach_tiles), ranged_spell_id(defaults.ranged_spell_id),
			  cast_max_tiles(defaults.cast_max_tiles), cast_pause_ms(defaults.cast_pause_ms)
		{
		}

		// The spell swing always starts past the critical reach.
		[[nodiscard]] bool check(std::string& fault) const
		{
			if (cast_max_tiles > critical_reach_tiles)
			{
				return true;
			}
			fault = "'cast_max_tiles' must be greater than 'critical_reach_tiles'";
			return false;
		}
	};

	class critical_and_spell_combat : public entity_script
	{
	public:
		static constexpr script_flags flags = {.boss_mode = false, .summon_use = false};

		explicit critical_and_spell_combat(const critical_and_spell_settings& settings) : m_settings(settings) {}
		void initialize([[maybe_unused]] hook_subscriptions& hooks) override {}

		// A critical swing within the critical reach; the spell swing past it, out to cast_max_tiles.
		[[nodiscard]] attack_list attacks() const;

	private:
		const critical_and_spell_settings& m_settings;
	};

	// One creature type: its creature named in its own code (plan sect. 2c), its settings struct, the shared style
	// above. A script is this and a script_name, nothing more. script_type names `creature`, a creature_ref.
	template <typename script_type, typename settings_struct>
	class critical_and_spell_script : public critical_and_spell_combat
	{
	public:
		using settings_type = settings_struct;

		explicit critical_and_spell_script(const settings_type& settings) : critical_and_spell_combat(settings) {}

		[[nodiscard]] static bool applies_to(const creature_template& creature)
		{
			return creature.id == script_type::creature.id;
		}
		[[nodiscard]] static std::array<named_reference, 2> references()
		{
			return {named_reference(script_type::creature), named_reference(settings_type::lightning)};
		}
	};

} // namespace hb::server::scripts
