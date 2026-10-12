#pragma once

#include "server/scripts/script_api.h"

#include <cstdint>
#include <string_view>
#include <tuple>
#include <vector>

// A FACTION ENFORCER (HB-0401, user 2026-10-07: "aggressive toward enemies, players and NPC's alike"): an aggressive
// creature that is no monster hunts the NEAREST enemy, player or creature alike, re-taking the nearest at every
// decision beat; who is an enemy is the shared faction rules' answer (relationship.h), so it never hunts its own side
// or a keeper, and a player of its own faction is fought only once that player strikes it (the default
// retaliation). A creature of an "ignores players" faction (the neutral guard's) hunts creatures alone and never
// turns on a player, struck or not. Nothing here names a creature: the filter step and the factions decide.

namespace hb::server::scripts
{

	// The enforcer's settings file: the initializer is the default, `fields` the key and bounds.
	struct faction_enforcer_settings
	{
		// creatures.faction codes that never target a player, struck or not. The default is the neutral guard's:
		// "attack only NPCs" (user, 2026-10-07), taken literally - not even a player who strikes it.
		std::vector<int> ignores_players_factions = {neutral_faction};

		// creatures.faction codes (shared/game/entity.h faction): 1 neutral, 2 enemy (monsters), 3 Aresden, 4 Elvine.
		static constexpr int neutral_faction = 1;
		static constexpr int monster_faction = 2;
		static constexpr int lowest_faction = 0;
		static constexpr int highest_faction = 4;

		static constexpr auto fields = std::tuple{
			whole_number_list("ignores_players_factions", &faction_enforcer_settings::ignores_players_factions,
			                  lowest_faction, highest_faction)};
	};

	class behavior_faction_enforcer final : public behavior_script
	{
	public:
		static constexpr std::string_view script_name = "faction_enforcer";
		using settings_type = faction_enforcer_settings;

		// Every aggressive creature that is no monster and no keeper: today the three town guards.
		[[nodiscard]] static bool applies_to(const creature_template& creature);

		explicit behavior_faction_enforcer(const settings_type& settings) : m_settings(settings) {}
		void initialize(hook_subscriptions& hooks) override;

	private:
		hook_flow handle_before_engage(hook_creature_before_engage& hook);
		hook_flow handle_before_retaliate(hook_creature_before_retaliate& hook);
		// Whether this creature's faction never targets a player.
		[[nodiscard]] bool ignores_players(const creature_view& self) const;

		const settings_type& m_settings;
	};

} // namespace hb::server::scripts
