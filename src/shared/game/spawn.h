#pragma once

#include <string_view>

namespace hb::shared::game
{

	// Shared spawn constants used by both the login server (seeding a new character's stored
	// position) and the world server (resolving it at entry).

	// The map a freshly created character is parked on until it has a real stored position.
	inline constexpr std::string_view starting_map_name = "default";

	// Sentinel x/y meaning "use the target map's initial point" - the world server resolves
	// it against the map registry at entry. Mirrors the original's loc x/y == -1, and fixes
	// the original's broken fresh-character default-map case (it never had a valid point).
	inline constexpr int position_use_initial_point = -1;

	// Default facing for a freshly spawned character. 4 = south in the entity's 8-direction
	// encoding (entity.h: m_direction defaults to 4, "face the camera").
	inline constexpr int default_spawn_direction = 4;

} // namespace hb::shared::game
