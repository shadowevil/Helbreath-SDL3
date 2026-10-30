#pragma once

#include <cstdint>

// The inputs the hook structs carry as enums (HB-0395, named by HB-0405). The game code has its own enums for these
// (world_runtime's spawn_kind, damage_delivery, ...); a fire point maps its value onto the script-side one, so a
// script header never needs the world runtime's.

namespace hb::server::scripts
{

	// How a creature came into the world.
	enum class spawn_cause : std::uint8_t
	{
		restored_after_reboot, // a saved creature placed again at boot
		new_at_boot,           // a fresh roll topping a spawn up at boot
		respawn,               // a spawn refilled after a kill
		random,                // one of its map's random spawns
		summon,                // conjured by a spell
		placed_by_test,        // put in by hand (self-test rigs)
	};

	// Why a sleeping creature started simulating.
	enum class wake_cause : std::uint8_t
	{
		player_near,
		struck,
		status_landed,
		hunted_by_creature,
		fresh_spawn, // a new spawn's active window, or the boot window
	};

	// Why a creature left the world.
	enum class despawn_reason : std::uint8_t
	{
		corpse_reaped,
		summon_expired,
		summon_abandoned, // its summoner is beyond twice the streaming radius, or on another map
		summon_owner_left, // its summoner logged out or lost the connection; it died on the spot (HB-0412)
		cleared,           // taken out of the world by a world control (HB-0568)
	};

	// How a creature came to its new target.
	enum class engage_cause : std::uint8_t
	{
		found_by_search,  // the nearest-first search
		picked_by_script, // creature_before_engage named it
		struck_first,     // it turned on its attacker
		summoner_order,   // its summoner's fight, inherited
	};

	// Why a creature dropped its target (the chase drop's reasons).
	enum class disengage_reason : std::uint8_t
	{
		gone,               // dead, logged out, or on another map
		hidden,             // concealed from it
		beyond_owner_leash, // a pet's target beyond the leash to its summoner
		beyond_own_leash,   // the creature went beyond its own leash
		no_path,            // no path for the whole give-up window
	};

	// How damage arrived (the health funnel's delivery).
	enum class delivery_kind : std::uint8_t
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

	// Which prey a prey query looks among.
	enum class prey_scope : std::uint8_t
	{
		players,
		creatures,
		both, // nearest_prey: one search, neither kind wins a tie (HB-0432); weakest_prey: a player wins an HP tie
	};

	// Who a creature's spell may harm: what it would attack, or every damageable entity (an explosion).
	enum class spell_hits : std::uint8_t
	{
		enemies_only,
		everyone,
	};

	// Why the game refused a cast a script asked for.
	enum class cast_refusal : std::uint8_t
	{
		unknown_spell,
		out_of_range,
		not_enough_mana,
	};

	// Why a worn item went back to the bag.
	enum class unequip_reason : std::uint8_t
	{
		taken_off,
		replaced,
		broken,
		broken_at_login,
		left_bag,
		requirements_unmet, // HB-0775: the wearer's full stats fell below it (to the bag, or the feet with it full)
	};

	// Why a player entered or left a map; login and logout ride on the map hooks.
	enum class map_change_reason : std::uint8_t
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
		granted, // made by a world control (HB-0568)
	};

	enum class pool_kind : std::uint8_t
	{
		hp,
		mp,
		sp,
	};

} // namespace hb::server::scripts
