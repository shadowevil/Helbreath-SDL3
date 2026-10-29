#pragma once

#include <string_view>

namespace hb::shared::game
{

	// Shared spawn constants used by both the login server (seeding a new character's stored
	// position) and the world server (resolving it at entry).

	// The map a freshly created character is parked on until it has a real stored position.
	inline constexpr std::string_view starting_map_name = "travelerzone";

	// The faction home towns, by map internal name (never the faction-name strings: those are not map names).
	inline constexpr std::string_view aresden_home_map_name = "aresdencity";
	inline constexpr std::string_view elvine_home_map_name = "elvinecity";

	// Where an aligned player revives (HB-0767): the faction's Hall of Rebirth, at any level. Dying on the ENEMY
	// faction's city map sends the player to that faction's jail instead (the 1999 rule, Game.cpp:41765-41815).
	inline constexpr std::string_view aresden_revival_map_name = "arevivalzone";
	inline constexpr std::string_view elvine_revival_map_name = "erevivalzone";
	inline constexpr std::string_view aresden_jail_map_name = "ajail";
	inline constexpr std::string_view elvine_jail_map_name = "ejail";

	// Sentinel x/y for "use the target map's initial point", resolved by the world server at entry (the original's
	// loc -1, minus its broken fresh-character default).
	inline constexpr int position_use_initial_point = -1;

	// Default facing for a freshly spawned character. 4 = south in the entity's 8-direction
	// encoding (entity.h: m_direction defaults to 4, "face the camera").
	inline constexpr int default_spawn_direction = 4;

} // namespace hb::shared::game
