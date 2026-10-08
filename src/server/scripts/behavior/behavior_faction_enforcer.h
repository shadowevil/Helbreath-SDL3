#pragma once

#include "server/scripts/script_api.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A FACTION ENFORCER (HB-0401, user 2026-10-07: "aggressive toward enemies, players and NPC's alike"): an aggressive
// creature that is no monster hunts the NEAREST enemy, player or creature alike, re-taking the nearest at every
// decision beat; who is an enemy is the shared faction rules' answer (relationship.h), so it never hunts its own side
// or a keeper, and a player of its own faction is fought only once that player strikes it (the default
// retaliation). A creature of a "creatures only" faction (the neutral guard's) hunts creatures alone and never
// turns on a player, struck or not. Nothing here names a creature: the filter step and the factions decide.

namespace hb::server::scripts
{

	struct faction_enforcer_settings
	{
		std::vector<int> creatures_only_factions; // creatures.faction codes that hunt creatures and never players
		bool creatures_only_answer_players = false; // whether those still turn on a player who strikes them
	};

	class behavior_faction_enforcer final : public behavior_script
	{
	public:
		static constexpr std::string_view script_name = "faction_enforcer";
		using settings_type = faction_enforcer_settings;

		// Every aggressive creature that is no monster and no keeper: today the three town guards.
		[[nodiscard]] static bool targets(const creature_template& creature);
		[[nodiscard]] static settings_type default_settings();
		[[nodiscard]] static bool read_settings(const nlohmann::json& document, settings_type& settings,
		                                        std::string& fault);
		[[nodiscard]] static nlohmann::json write_settings(const settings_type& settings);

		explicit behavior_faction_enforcer(const settings_type& settings) : m_settings(settings) {}
		void subscribe(hook_subscriptions& hooks) override;

	private:
		// creatures.faction codes (shared/game/entity.h faction): 1 neutral, 2 enemy (monsters), 3 Aresden, 4 Elvine.
		static constexpr int neutral_faction = 1;
		static constexpr int monster_faction = 2;
		static constexpr int lowest_faction = 0;
		static constexpr int highest_faction = 4;

		hook_flow on_choose_target(creature_choose_target& hook);
		hook_flow on_hit(creature_hit& hook);
		// Whether this creature's faction hunts creatures alone.
		[[nodiscard]] bool creatures_only(const creature_view& self) const;

		const settings_type& m_settings;
	};

} // namespace hb::server::scripts
