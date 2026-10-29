#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>

// Every hook (HB-0395; named by HB-0405, creature_scripting/hook_catalogue.md). A hook is
// <family>_<state>_<action>: before_ (the plan may change), on_ (the numbers may change), after_ (read only), or a
// past-tense outcome (read only). One id per hook struct; a table's subscribed hooks are one bit each. The ids live
// in memory only (never stored or sent), so they may be renumbered freely.

namespace hb::server::scripts
{

	// Who receives a hook: its family's tables, and nothing else (a fire into another family will not compile).
	enum class hook_family : std::uint8_t
	{
		creature, // the creature's own table: entity script, then modifier, then behavior script
		item,     // one item instance's table
		map,      // the world table, then the map's
		world,    // the world table alone
		player,   // the world table, the player's map, then the player's worn items
	};

	enum class hook_id : std::uint8_t
	{
		// creature: lifecycle
		creature_after_spawn,
		creature_after_wake,
		creature_after_reload,
		creature_before_despawn,
		// creature: hunting
		creature_before_engage,
		creature_after_engage,
		creature_before_chase,
		creature_after_disengage,
		// creature: attacking (its own side)
		creature_before_attack,
		creature_on_cast,
		creature_after_cast,
		creature_cast_refused,
		creature_on_attack,
		creature_after_attack,
		creature_attack_dodged,
		// creature: being attacked
		creature_before_block,
		creature_on_hit,
		creature_after_hit,
		creature_before_retaliate,
		// creature: dying and resources
		creature_before_death,
		creature_on_death,
		creature_on_regen,
		// item
		item_before_equip,
		item_before_use,
		item_on_lose_durability,
		item_after_break,
		item_after_unequip,
		// map (the world table hears these too)
		map_after_player_enter,
		map_after_player_leave,
		// world
		world_after_boot,
		world_every_second,
		world_before_shutdown,
		// player
		player_on_attack,
		player_on_hit,
		player_after_kill,
		player_before_death,
		player_on_gain_experience,
		player_on_gain_gold,
		player_on_cast,
		player_on_regen,
	};
	inline constexpr std::size_t hook_count = 40;

	// A table's subscribed hooks, one bit per hook_id: an unsubscribed fire is one bit test.
	using hook_mask = std::uint64_t;
	static_assert(hook_count <= std::numeric_limits<hook_mask>::digits, "every hook needs its own bit in a hook_mask");

	[[nodiscard]] constexpr hook_mask hook_bit(hook_id id)
	{
		return hook_mask{1} << static_cast<std::size_t>(id);
	}

	// For logs only. Each entry names its own id, so the order is checked entry by entry below.
	struct hook_name_entry
	{
		hook_id id = hook_id::creature_after_spawn;
		std::string_view name;
	};
	inline constexpr std::array<hook_name_entry, hook_count> hook_names = {{
		{hook_id::creature_after_spawn, "creature_after_spawn"},
		{hook_id::creature_after_wake, "creature_after_wake"},
		{hook_id::creature_after_reload, "creature_after_reload"},
		{hook_id::creature_before_despawn, "creature_before_despawn"},
		{hook_id::creature_before_engage, "creature_before_engage"},
		{hook_id::creature_after_engage, "creature_after_engage"},
		{hook_id::creature_before_chase, "creature_before_chase"},
		{hook_id::creature_after_disengage, "creature_after_disengage"},
		{hook_id::creature_before_attack, "creature_before_attack"},
		{hook_id::creature_on_cast, "creature_on_cast"},
		{hook_id::creature_after_cast, "creature_after_cast"},
		{hook_id::creature_cast_refused, "creature_cast_refused"},
		{hook_id::creature_on_attack, "creature_on_attack"},
		{hook_id::creature_after_attack, "creature_after_attack"},
		{hook_id::creature_attack_dodged, "creature_attack_dodged"},
		{hook_id::creature_before_block, "creature_before_block"},
		{hook_id::creature_on_hit, "creature_on_hit"},
		{hook_id::creature_after_hit, "creature_after_hit"},
		{hook_id::creature_before_retaliate, "creature_before_retaliate"},
		{hook_id::creature_before_death, "creature_before_death"},
		{hook_id::creature_on_death, "creature_on_death"},
		{hook_id::creature_on_regen, "creature_on_regen"},
		{hook_id::item_before_equip, "item_before_equip"},
		{hook_id::item_before_use, "item_before_use"},
		{hook_id::item_on_lose_durability, "item_on_lose_durability"},
		{hook_id::item_after_break, "item_after_break"},
		{hook_id::item_after_unequip, "item_after_unequip"},
		{hook_id::map_after_player_enter, "map_after_player_enter"},
		{hook_id::map_after_player_leave, "map_after_player_leave"},
		{hook_id::world_after_boot, "world_after_boot"},
		{hook_id::world_every_second, "world_every_second"},
		{hook_id::world_before_shutdown, "world_before_shutdown"},
		{hook_id::player_on_attack, "player_on_attack"},
		{hook_id::player_on_hit, "player_on_hit"},
		{hook_id::player_after_kill, "player_after_kill"},
		{hook_id::player_before_death, "player_before_death"},
		{hook_id::player_on_gain_experience, "player_on_gain_experience"},
		{hook_id::player_on_gain_gold, "player_on_gain_gold"},
		{hook_id::player_on_cast, "player_on_cast"},
		{hook_id::player_on_regen, "player_on_regen"},
	}};

	[[nodiscard]] constexpr bool hook_names_in_order()
	{
		for (std::size_t index = 0; index < hook_names.size(); ++index)
		{
			if (static_cast<std::size_t>(hook_names[index].id) != index || hook_names[index].name.empty())
			{
				return false;
			}
		}
		return true;
	}
	static_assert(hook_names_in_order(), "hook_names holds every hook_id once, in enum order");
	static_assert(static_cast<std::size_t>(hook_id::player_on_regen) + 1 == hook_count,
	              "hook_count follows the last hook_id");

	[[nodiscard]] constexpr std::string_view hook_name(hook_id id)
	{
		return hook_names[static_cast<std::size_t>(id)].name;
	}

} // namespace hb::server::scripts
