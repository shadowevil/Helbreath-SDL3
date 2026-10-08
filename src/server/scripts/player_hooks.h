#pragma once

#include "server/scripts/creature_hooks.h"
#include "server/scripts/hook_context.h"
#include "server/scripts/hook_enums.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE PLAYER HOOKS (HB-0395, hook_catalogue.md sect. 8, every MUST and SHOULD; the loot hook waits for a loot
// system). Players carry no script: a player hook fires into the global table, then the player's map's table, then
// the item tables of what the player has equipped. Stacking buffs multiply from the read-only base_ value.

namespace hb::server::scripts
{

	// grant_experience, before it advances. stop: nothing is granted.
	struct player_experience_gaining
	{
		static constexpr hook_id id = hook_id::player_experience_gaining;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const experience_from source = experience_from::creature_kill;
		const std::uint64_t base_amount = 0;
		std::uint64_t& amount;
	};

	// Both health funnels, after armour, before HP lands (user, 2026-10-07: "After armor").
	struct player_damage_dealing
	{
		static constexpr hook_id id = hook_id::player_damage_dealing;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const victim_kind victim = victim_kind::creature;
		const std::uint32_t victim_id = 0;
		const damage_kind delivery = damage_kind::melee;
		const int base_amount = 0;
		int& amount;
	};

	// grant_gold, for a sale or a pickup. stop: refused.
	struct player_gold_gaining
	{
		static constexpr hook_id id = hook_id::player_gold_gaining;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const gold_from source = gold_from::sale;
		const std::int64_t base_amount = 0;
		std::int64_t& amount;
	};

	// The player side of the health funnel is damage_taking (creature_hooks.h), with victim player.
	using player_damage_taking = damage_taking;

	// The kill point, before experience is awarded: heard by the creature's own table first, then as a player hook
	// (creature_kill_credited is the same event). stop: no award.
	struct player_killed_creature
	{
		static constexpr hook_id id = hook_id::player_killed_creature;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint32_t creature_guid = 0;
		const int creature_id = 0;
		const std::uint64_t base_experience = 0;
		std::uint64_t& experience;
	};
	using creature_kill_credited = player_killed_creature;

	// Before kill_player; a player killer is killer_is_player.
	struct player_died
	{
		static constexpr hook_id id = hook_id::player_died;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint32_t killer_id = 0;
		const bool killer_is_player = false;
	};

	// Once, at the arm, after the worn mana save; the cast is charged mana_cost as it stands, never below 0.
	struct player_spell_cost
	{
		static constexpr hook_id id = hook_id::player_spell_cost;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::int32_t spell_id = 0;
		const int base_cost = 0;
		int& mana_cost;
	};

	// regen_pool, at the gain. stop: no gain this time.
	struct player_regen
	{
		static constexpr hook_id id = hook_id::player_regen;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const pool_kind pool = pool_kind::hp;
		const int base_amount = 0;
		int& amount;
	};

} // namespace hb::server::scripts
