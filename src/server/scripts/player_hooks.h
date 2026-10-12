#pragma once

#include "server/scripts/hook_context.h"
#include "server/scripts/hook_enums.h"
#include "server/scripts/hook_id.h"

#include <cstdint>

// THE PLAYER HOOKS (HB-0395, named by HB-0405; hook_catalogue.md sect. 8). Players carry no script: a player hook
// fires into the world table, then the player's map's table, then the item tables of what the player wears.
// Stacking buffs multiply from the read-only base_ value. end_chain only skips the later scripts.

namespace hb::server::scripts
{

	// Both health funnels, after armour, before HP lands (user, 2026-10-07: "After armor"); every delivery of a
	// player who is online. Before the victim's on_hit.
	struct hook_player_on_attack
	{
		static constexpr hook_id id = hook_id::player_on_attack;
		static constexpr hook_family family = hook_family::player;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const victim_kind victim = victim_kind::creature;
		const std::uint32_t victim_id = 0;
		const delivery_kind delivery = delivery_kind::melee;
		const int base_damage = 0;
		int& damage;
	};

	// The player's health funnel, after arrival grace and the attacker's on_attack, before HP lands. A damage cut to
	// 0 lands as a zero blow.
	struct hook_player_on_hit
	{
		static constexpr hook_id id = hook_id::player_on_hit;
		static constexpr hook_family family = hook_family::player;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint32_t attacker_id = 0;
		const delivery_kind delivery = delivery_kind::other;
		const int hp_before = 0;
		const int base_damage = 0;
		int& damage;
	};

	// The player killed a creature, after the kill's experience was granted (change that in the creature's
	// creature_on_death, or player_on_gain_experience).
	struct hook_player_after_kill
	{
		static constexpr hook_id id = hook_id::player_after_kill;
		static constexpr hook_family family = hook_family::player;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint32_t killed_creature_id = 0;
		const int killed_creature_type_id = 0;
	};

	// Before kill_player; every player death. A player killer is killer_is_player.
	struct hook_player_before_death
	{
		static constexpr hook_id id = hook_id::player_before_death;
		static constexpr hook_family family = hook_family::player;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::uint32_t killer_id = 0;
		const bool killer_is_player = false;
	};

	// grant_experience, before it advances: granted as it stands (0 grants nothing).
	struct hook_player_on_gain_experience
	{
		static constexpr hook_id id = hook_id::player_on_gain_experience;
		static constexpr hook_family family = hook_family::player;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const experience_from source = experience_from::creature_kill;
		const std::uint64_t base_experience = 0;
		std::uint64_t& experience;
	};

	// grant_gold, for a sale or a pickup: 0 refuses it; a raise the purse cannot hold is refused and counted.
	struct hook_player_on_gain_gold
	{
		static constexpr hook_id id = hook_id::player_on_gain_gold;
		static constexpr hook_family family = hook_family::player;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const gold_from source = gold_from::sale;
		const std::int64_t base_gold = 0;
		std::int64_t& gold;
	};

	// Once, at the arm, after the worn mana save; the cast is charged mana_cost as it stands, never below 0.
	struct hook_player_on_cast
	{
		static constexpr hook_id id = hook_id::player_on_cast;
		static constexpr hook_family family = hook_family::player;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const std::int32_t spell_id = 0;
		const int base_mana_cost = 0;
		int& mana_cost;
	};

	// regen_pool, at the gain (0 gains nothing).
	struct hook_player_on_regen
	{
		static constexpr hook_id id = hook_id::player_on_regen;
		static constexpr hook_family family = hook_family::player;
		const hook_context& context;
		const std::uint32_t player_id = 0;
		const pool_kind pool = pool_kind::hp;
		const int base_amount = 0;
		int& amount;
	};

} // namespace hb::server::scripts
