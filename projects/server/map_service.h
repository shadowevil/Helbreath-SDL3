#pragma once

#include "shared/db/database.h"
#include "shared/game/map_file.h"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::server
{

// A concrete, validated spawn location on a loaded map.
struct spawn_point
{
	int x = 0;
	int y = 0;
	int direction = 0;
};

// Loads the active maps the world server admits players to, and answers spawn queries.
// "Active" = registered in world.db's maps table with active = 1; every active map must
// have a compiled .map in the maps directory (a registered-active map with no file is a
// configuration error). Each map's initial spawn points come from world.db. This is the
// world server's authority for "is this a valid place to enter the world".
class map_service
{
public:
	// Scans the maps directory, then loads every active map from the world.db registry
	// (with its initial spawn points). Returns false (logged) on a configuration error
	// such as an active map with no .map file, or a duplicate map name in the files.
	[[nodiscard]] bool load(const std::filesystem::path& maps_dir, hb::shared::db::database& world);

	[[nodiscard]] bool is_active(std::string_view map_name) const;

	// Resolves a stored character position into a concrete, validated spawn:
	//   - the map must be active and loaded,
	//   - sentinel x/y (position_use_initial_point) resolve to the map's first initial point,
	//   - the resulting tile must be in-bounds and not blocked.
	// Returns nullopt (with a logged reason) when the position is invalid.
	[[nodiscard]] std::optional<spawn_point> resolve_spawn(std::string_view map_name, int x, int y,
	                                                       int direction) const;

	[[nodiscard]] const hb::shared::game::map_data* map_of(std::string_view map_name) const;

	[[nodiscard]] std::size_t active_count() const { return m_active.size(); }

private:
	struct loaded_map
	{
		hb::shared::game::map_data data;
		std::vector<spawn_point> initial_points; // ordered by point_index
	};

	std::map<std::string, loaded_map, std::less<>> m_active;
};

} // namespace hb::server
