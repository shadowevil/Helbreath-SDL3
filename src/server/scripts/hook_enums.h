#pragma once

#include <cstdint>

// The inputs the hook structs carry as enums (HB-0395). The game code has its own enums for these (world_runtime's
// spawn_kind, damage_delivery, ...); a fire point maps its value onto the script-side one, so a script header
// never needs the world runtime's.

namespace hb::server::scripts
{

	// How a creature came into the world.
	enum class spawn_cause : std::uint8_t
	{
		resumed,    // a saved creature placed again at boot
		boot_fresh, // a fresh roll topping a spawn up at boot
		respawn,    // a spawn refilled after a kill
		random,     // one of its map's random spawns
		summon,     // conjured by a spell
		placed,     // put in by hand (self-test rigs)
	};

	// Why a sleeping creature started simulating.
	enum class wake_cause : std::uint8_t
	{
		player_near,
		struck,
		afflicted,
		hunted,
		fresh_spawn, // a new spawn's active window, or the boot window
	};

	// Why a creature left the world.
	enum class despawn_reason : std::uint8_t
	{
		corpse_reaped,
		summon_expired,
	};

	// Why a creature dropped its target (the chase drop's reasons).
	enum class target_lost_reason : std::uint8_t
	{
		target_lost, // gone, dead, or on another map
		concealed,
		leashed,     // a pet's target beyond the leash to its summoner
		strayed,     // the creature went beyond its own leash
		gave_up,     // no path for the whole give-up window
	};

	// How damage arrived (the health funnel's delivery).
	enum class damage_kind : std::uint8_t
	{
		melee,
		arrow,
		spell,
		field,
		status_tick,
		other,
	};

	enum class victim_kind : std::uint8_t
	{
		player,
		creature,
	};

	// Which prey a nearest-prey query looks among.
	enum class prey_scope : std::uint8_t
	{
		players,
		creatures,
		both, // the nearer of the two kinds; a player wins a tie, as the default search does
	};

	// Who a creature's cast may harm: what it would attack, or every damageable entity (an explosion).
	enum class cast_target_rule : std::uint8_t
	{
		faction,
		everyone,
	};

	// Why the game refused a creature_choose_action spell.
	enum class cast_refusal : std::uint8_t
	{
		unknown_spell,
		out_of_range,
		unaffordable,
		invalid_target,
	};

	// Why a worn item went back to the bag.
	enum class unequip_reason : std::uint8_t
	{
		requested,
		displaced,
		broken,
		load_fixup,
		removed,
	};

	// Why a player entered or left a map; login and logout ride on the map hooks.
	enum class map_change : std::uint8_t
	{
		login,
		logout,
		warp,
		shutdown,
	};

	enum class experience_from : std::uint8_t
	{
		creature_kill,
		other,
	};

	enum class gold_from : std::uint8_t
	{
		sale,
		pickup,
	};

	enum class pool_kind : std::uint8_t
	{
		hp,
		mp,
		sp,
	};

} // namespace hb::server::scripts
