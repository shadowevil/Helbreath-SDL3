#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>

// Every hook the decided catalogue installs (HB-0395, creature_scripting/hook_catalogue.md: every MUST and SHOULD;
// the loot hook waits for a loot system). One id per hook struct; a table's subscribed hooks are one bit each.

namespace hb::server::scripts
{

	enum class hook_id : std::uint8_t
	{
		// creature lifecycle
		creature_spawned,
		creature_woke,
		creature_despawned,
		creature_template_reloaded,
		// creature decisions
		creature_choose_target,
		creature_choose_action,
		creature_decide,
		creature_target_lost,
		// creature combat (damage_taking is creature_damage_incoming and player_damage_taking: one struct)
		creature_hit,
		creature_death,
		damage_taking,
		creature_damage_outgoing,
		// creature resources
		creature_mana_regen,
		creature_spell_cost,
		creature_hp_regen,
		creature_cast_refused,
		// item
		item_use,
		item_equipping,
		item_unequipped,
		item_durability_loss,
		item_broken,
		// map (also delivered to the global table)
		map_player_entered,
		map_player_left,
		// global
		global_boot_done,
		global_shutdown,
		global_tick,
		// player (global, then the player's map, then the player's equipped items)
		player_experience_gaining,
		player_damage_dealing,
		player_gold_gaining,
		player_killed_creature, // also creature_kill_credited: heard by the creature's table first
		player_died,
		player_spell_cost,
		player_regen,
	};
	inline constexpr std::size_t hook_count = 33;

	// A table's subscribed hooks, one bit per hook_id: an unsubscribed fire is one bit test.
	using hook_mask = std::uint64_t;
	static_assert(hook_count <= std::numeric_limits<hook_mask>::digits, "every hook needs its own bit in a hook_mask");

	[[nodiscard]] constexpr hook_mask hook_bit(hook_id id)
	{
		return hook_mask{1} << static_cast<std::size_t>(id);
	}

	// For logs only.
	inline constexpr std::array<std::string_view, hook_count> hook_names = {
		"creature_spawned",
		"creature_woke",
		"creature_despawned",
		"creature_template_reloaded",
		"creature_choose_target",
		"creature_choose_action",
		"creature_decide",
		"creature_target_lost",
		"creature_hit",
		"creature_death",
		"damage_taking",
		"creature_damage_outgoing",
		"creature_mana_regen",
		"creature_spell_cost",
		"creature_hp_regen",
		"creature_cast_refused",
		"item_use",
		"item_equipping",
		"item_unequipped",
		"item_durability_loss",
		"item_broken",
		"map_player_entered",
		"map_player_left",
		"global_boot_done",
		"global_shutdown",
		"global_tick",
		"player_experience_gaining",
		"player_damage_dealing",
		"player_gold_gaining",
		"player_killed_creature",
		"player_died",
		"player_spell_cost",
		"player_regen",
	};
	static_assert(static_cast<std::size_t>(hook_id::player_regen) + 1 == hook_count,
	              "hook_count and hook_names follow the last hook_id");

	[[nodiscard]] constexpr std::string_view hook_name(hook_id id)
	{
		return hook_names[static_cast<std::size_t>(id)];
	}

} // namespace hb::server::scripts
