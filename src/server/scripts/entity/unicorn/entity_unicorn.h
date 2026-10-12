#pragma once

#include "server/scripts/entity/attack_modules/combat_script.h"
#include "server/scripts/entity/attack_modules/creature_spells.h"

#include <array>
#include <string_view>

// The Unicorn (HB-0413, user 2026-10-08): the combat modules (combat_script.h) on creature type 38 - a critical within 3
// tiles with no bonus damage, Energy Strike out to 6 at a 50% chance - and NEUTRAL: it hunts nothing (before_engage
// cancels every search), turns on whoever strikes it, player or creature alike (before_retaliate), and once that fight
// ends (its target dropped or dead) it is neutral again, since the search stays cancelled. Nothing is stored.

namespace hb::server::scripts
{

	struct unicorn_settings : combat_settings<physical_attack_settings, spellcasting_settings>
	{
		static constexpr physical_attack_defaults physical = {.critical_reach_tiles = 3};
		static constexpr std::array<spell_default, 1> spell_table = {
			{{.spell = creature_spells::energy_strike, .to_tiles = 6, .chance_percent = default_cast_chance_percent}}};

		unicorn_settings() : combat_settings(physical, spell_table) {}
	};

	class entity_unicorn final : public combat_script<entity_unicorn, unicorn_settings>
	{
	public:
		static constexpr std::string_view script_name = "unicorn";
		static constexpr creature_ref creature = {.id = 38, .internal_name = "unicorn"};

		using combat_script::combat_script;

		void initialize(hook_subscriptions& hooks) override
		{
			hooks.subscribe<hook_creature_before_engage>(this, &entity_unicorn::handle_before_engage);
			hooks.subscribe<hook_creature_before_retaliate>(this, &entity_unicorn::handle_before_retaliate);
		}

	private:
		// Never hunts: the nearest-first search is cancelled every beat, so only a retaliation gives it a target.
		hook_flow handle_before_engage(hook_creature_before_engage& hook)
		{
			hook.cancel = true;
			return hook_flow::continue_chain;
		}

		// Struck while at peace, it fights back whatever its aggression flag says; mid-fight it keeps its target.
		hook_flow handle_before_retaliate(hook_creature_before_retaliate& hook)
		{
			if (hook.context.self().target_id() == 0)
			{
				hook.retaliate = true;
			}
			return hook_flow::continue_chain;
		}
	};

} // namespace hb::server::scripts
