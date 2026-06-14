#include "map_service.h"

#include "shared/game/map_repository.h"
#include "shared/game/spawn.h"
#include "shared/util/log.h"

#include <algorithm>
#include <utility>

namespace hb::server
{

namespace
{

int as_int(const hb::shared::db::value& column)
{
	return static_cast<int>(std::get<std::int64_t>(column));
}

} // namespace

bool map_service::load(const std::filesystem::path& maps_dir, hb::shared::db::database& world)
{
	m_active.clear();

	hb::shared::game::map_repository repository;
	try
	{
		repository.scan(maps_dir);
	}
	catch (const std::exception& error)
	{
		log::error("map service: {}", error.what());
		return false;
	}

	const auto map_rows = world.select("maps", {"id", "internal_name", "active"}, {{"active", std::int64_t{1}}});
	for (const auto& map_row : map_rows)
	{
		const auto map_id = std::get<std::int64_t>(map_row.at("id"));
		const auto name = std::get<std::string>(map_row.at("internal_name"));

		if (!repository.contains(name))
		{
			log::error("map service: active map '{}' has no .map file in {}", name, maps_dir.string());
			return false;
		}

		loaded_map entry;
		try
		{
			entry.data = repository.load(name);
		}
		catch (const std::exception& error)
		{
			log::error("map service: failed to load '{}': {}", name, error.what());
			return false;
		}

		// Spawn points, ordered by point_index (the access layer has no ORDER BY, so sort here).
		struct ordered_point
		{
			int index = 0;
			spawn_point point;
		};
		std::vector<ordered_point> points;
		const auto point_rows =
			world.select("map_spawn_points", {"point_index", "x", "y", "direction"}, {{"map_id", map_id}});
		for (const auto& point_row : point_rows)
		{
			ordered_point entry_point;
			entry_point.index = as_int(point_row.at("point_index"));
			entry_point.point.x = as_int(point_row.at("x"));
			entry_point.point.y = as_int(point_row.at("y"));
			entry_point.point.direction = as_int(point_row.at("direction"));
			points.push_back(entry_point);
		}
		std::ranges::sort(points, {}, &ordered_point::index);
		for (const ordered_point& ordered : points)
		{
			entry.initial_points.push_back(ordered.point);
		}

		log::info("map service: active map '{}' loaded ({}x{}, {} spawn point(s))", name, entry.data.width,
		          entry.data.height, entry.initial_points.size());
		m_active.emplace(name, std::move(entry));
	}

	log::info("map service: {} active map(s)", m_active.size());
	return true;
}

bool map_service::is_active(std::string_view map_name) const
{
	return m_active.find(map_name) != m_active.end();
}

const hb::shared::game::map_data* map_service::map_of(std::string_view map_name) const
{
	const auto found = m_active.find(map_name);
	if (found == m_active.end()) return nullptr;
	return &found->second.data;
}

std::optional<spawn_point> map_service::resolve_spawn(std::string_view map_name, int x, int y,
                                                      int direction) const
{
	const auto found = m_active.find(map_name);
	if (found == m_active.end())
	{
		log::warning("spawn rejected: map '{}' is not active/loaded", map_name);
		return std::nullopt;
	}
	const loaded_map& entry = found->second;

	spawn_point result;
	const bool use_initial = x == hb::shared::game::position_use_initial_point ||
	                         y == hb::shared::game::position_use_initial_point;
	if (use_initial)
	{
		if (entry.initial_points.empty())
		{
			log::warning("spawn rejected: map '{}' has no initial point", map_name);
			return std::nullopt;
		}
		result = entry.initial_points.front();
	}
	else
	{
		result = {x, y, direction};
	}

	if (!entry.data.is_walkable(result.x, result.y))
	{
		log::warning("spawn rejected: ({},{}) on '{}' is out of bounds or blocked", result.x, result.y,
		             map_name);
		return std::nullopt;
	}
	return result;
}

} // namespace hb::server
