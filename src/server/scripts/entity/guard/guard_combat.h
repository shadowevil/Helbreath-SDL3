#pragma once

#include "server/scripts/script_api.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>

// THE GUARDS' COMBAT STYLE (HB-0401, user 2026-10-07): "The guards, they need to always critical strike (no sound other
// than their normal attack sound). And they cast the Lightning spell for longer than their range of critical attacks.
// Which is 4 tiles." One shared base for the three guard entity scripts (entity_guard_aresden / _elvine / _neutral).
// Two declared attacks (HB-0405), so the framework picks by the gap (user, 2026-10-07: "IF we cast the lightning
// spell, the damage for the attack becomes 0, and the spell damage is taken instead"): within critical_reach_tiles a
// critical swing; past it, out to cast_max_tiles, a swing that carries the ranged spell from its own mana (no blow,
// the spell's damage lands). Without the mana, or inside its cast pause (the cast cooldown, HB-0404), the spell is
// not usable, so it closes to its critical reach. Who a guard hunts is its behavior script's
// (behavior_faction_enforcer); this declares only how it strikes, and subscribes no hook.

namespace hb::server::scripts
{

	// Every guard's settings file: each member's initializer is its default, `fields` its key and bounds.
	struct guard_combat_settings
	{
		int critical_reach_tiles = default_critical_reach_tiles; // a target this near or nearer takes a critical swing
		std::int32_t ranged_spell_id = lightning.id; // cast at a target past the reach; 0 = never casts
		int cast_max_tiles = default_cast_max_tiles; // the farthest gap the spell swing reaches; past it it closes in
		int cast_pause_ms = default_cast_pause_ms;   // the cast's cooldown: the least time from one cast to the next

		// The spell every guard casts by default, checked against the spell catalog at link.
		static constexpr spell_ref lightning = {.id = 18, .internal_name = "lightning"};
		static constexpr int default_critical_reach_tiles = 4; // the user's "4 tiles"
		static constexpr int default_cast_max_tiles = 6;       // user 2026-10-07: "farther than 4 tiles away up to 6"
		static constexpr int default_cast_pause_ms = 0;        // user 2026-10-07: the cadence is the attack delay
		static constexpr int min_reach_tiles = 1;              // adjacent
		static constexpr int spell_past_critical_tiles = 1;    // the spell swing starts one tile past the critical
		static constexpr int max_critical_reach_tiles = 12;    // past a guard's sight the framework clamps it anyway
		static constexpr int no_spell = 0;
		static constexpr int max_spell_id = 65'535;            // spells.id fits the wire's u16
		static constexpr int min_cast_max_tiles = 5;
		static constexpr int max_cast_max_tiles = 13;          // Lightning's own cast range
		static constexpr int no_pause = 0;
		static constexpr int max_cast_pause_ms = 60'000;

		static constexpr auto fields = std::tuple{
			whole_number("critical_reach_tiles", &guard_combat_settings::critical_reach_tiles, min_reach_tiles,
			             max_critical_reach_tiles),
			whole_number("ranged_spell_id", &guard_combat_settings::ranged_spell_id, no_spell, max_spell_id),
			whole_number("cast_max_tiles", &guard_combat_settings::cast_max_tiles, min_cast_max_tiles,
			             max_cast_max_tiles),
			whole_number("cast_pause_ms", &guard_combat_settings::cast_pause_ms, no_pause, max_cast_pause_ms)};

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

	class guard_combat : public entity_script
	{
	public:
		using settings_type = guard_combat_settings;
		static constexpr script_flags flags = {.boss_mode = false, .summon_use = false};

		explicit guard_combat(const settings_type& settings) : m_settings(settings) {}
		void initialize([[maybe_unused]] hook_subscriptions& hooks) override {}

		// A critical swing within the critical reach; the spell swing past it, out to cast_max_tiles.
		[[nodiscard]] attack_list attacks() const;

	private:
		const settings_type& m_settings;
	};

	// One guard type: its creature named in its own code (plan sect. 2c), the shared style above. A guard script is
	// this and a script_name, nothing more.
	template <typename guard_type>
	class guard_script : public guard_combat
	{
	public:
		using guard_combat::guard_combat;

		[[nodiscard]] static bool applies_to(const creature_template& creature)
		{
			return creature.id == guard_type::guard.id;
		}
		[[nodiscard]] static std::array<named_reference, 2> references()
		{
			return {named_reference(guard_type::guard), named_reference(settings_type::lightning)};
		}
	};

} // namespace hb::server::scripts
