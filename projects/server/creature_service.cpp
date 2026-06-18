#include "creature_service.h"

#include "shared/util/log.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace hb::server
{

namespace
{

// Column readers tolerant of SQLite's storage class: an INTEGER column comes back as int64 and a REAL
// column as double, but a value authored as a whole number in a REAL column (or vice versa) can land in
// the other variant, so each reader accepts both. A missing column yields the type's zero.
std::int64_t cell_int(const hb::shared::db::row& row, std::string_view key)
{
	const auto found = row.find(std::string(key));
	if (found == row.end())
	{
		return 0;
	}
	if (const auto* whole = std::get_if<std::int64_t>(&found->second))
	{
		return *whole;
	}
	if (const auto* real = std::get_if<double>(&found->second))
	{
		return static_cast<std::int64_t>(*real);
	}
	return 0;
}

double cell_real(const hb::shared::db::row& row, std::string_view key)
{
	const auto found = row.find(std::string(key));
	if (found == row.end())
	{
		return 0.0;
	}
	if (const auto* real = std::get_if<double>(&found->second))
	{
		return *real;
	}
	if (const auto* whole = std::get_if<std::int64_t>(&found->second))
	{
		return static_cast<double>(*whole);
	}
	return 0.0;
}

std::string cell_text(const hb::shared::db::row& row, std::string_view key)
{
	const auto found = row.find(std::string(key));
	if (found == row.end())
	{
		return {};
	}
	if (const auto* text = std::get_if<std::string>(&found->second))
	{
		return *text;
	}
	return {};
}

} // namespace

bool creature_service::load(hb::shared::db::database& world)
{
	m_templates.clear();
	m_spawns.clear();

	for (const hb::shared::db::row& row : world.select("creatures", {}, {}))
	{
		creature_template tmpl;
		tmpl.id = static_cast<int>(cell_int(row, "id"));
		tmpl.display_id = static_cast<std::uint16_t>(cell_int(row, "display_id"));
		tmpl.display_name = cell_text(row, "display_name");
		tmpl.hp_min = static_cast<int>(cell_int(row, "hp_min"));
		tmpl.hp_max = static_cast<int>(cell_int(row, "hp_max"));
		tmpl.mp_min = static_cast<int>(cell_int(row, "mp_min"));
		tmpl.mp_max = static_cast<int>(cell_int(row, "mp_max"));
		tmpl.damage_min = static_cast<int>(cell_int(row, "damage_min"));
		tmpl.damage_max = static_cast<int>(cell_int(row, "damage_max"));
		tmpl.defense_min = static_cast<int>(cell_int(row, "defense_min"));
		tmpl.defense_max = static_cast<int>(cell_int(row, "defense_max"));
		tmpl.base_crit_chance = cell_real(row, "base_crit_chance");
		tmpl.base_crit_damage = cell_real(row, "base_crit_damage");
		tmpl.experience_min = static_cast<int>(cell_int(row, "experience_min"));
		tmpl.experience_max = static_cast<int>(cell_int(row, "experience_max"));
		tmpl.gold_min = static_cast<int>(cell_int(row, "gold_min"));
		tmpl.gold_max = static_cast<int>(cell_int(row, "gold_max"));
		tmpl.sight_range = static_cast<int>(cell_int(row, "sight_range"));
		tmpl.attack_range = static_cast<int>(cell_int(row, "attack_range"));
		tmpl.chase_distance = static_cast<int>(cell_int(row, "chase_distance"));
		tmpl.wander_distance = static_cast<int>(cell_int(row, "wander_distance"));
		tmpl.is_aggressive = cell_int(row, "is_aggressive") != 0;
		tmpl.faction = static_cast<int>(cell_int(row, "faction"));
		tmpl.invulnerable = cell_int(row, "invulnerable") != 0;
		tmpl.move_delay_ms = static_cast<int>(cell_int(row, "move_delay_ms"));
		tmpl.attack_delay_ms = static_cast<int>(cell_int(row, "attack_delay_ms"));
		tmpl.regen_time = static_cast<int>(cell_int(row, "regen_time"));
		tmpl.regen_percent = cell_real(row, "regen_percent");
		tmpl.regen_tick = static_cast<int>(cell_int(row, "regen_tick"));
		m_templates.emplace(tmpl.id, std::move(tmpl));
	}

	// resolve each spawn's map_id to the map's internal_name once (live instances are keyed by name)
	std::unordered_map<int, std::string> map_name_of;
	for (const hb::shared::db::row& row : world.select("maps", {"id", "internal_name"}, {}))
	{
		map_name_of.emplace(static_cast<int>(cell_int(row, "id")), cell_text(row, "internal_name"));
	}

	for (const hb::shared::db::row& row :
	     world.select("creature_spawns", {}, {{"active", static_cast<std::int64_t>(1)}}))
	{
		creature_spawn_def spawn;
		spawn.id = static_cast<int>(cell_int(row, "id"));
		spawn.creature_id = static_cast<int>(cell_int(row, "creature_id"));
		spawn.multi_creature = cell_int(row, "multi_creature") != 0;
		if (!m_templates.contains(spawn.creature_id))
		{
			log::warning("creature spawn {}: no template for creature_id {} (skipped)", spawn.id,
			             spawn.creature_id);
			continue;
		}
		const int map_id = static_cast<int>(cell_int(row, "map_id"));
		const auto map_found = map_name_of.find(map_id);
		if (map_found == map_name_of.end())
		{
			log::warning("creature spawn {}: unknown map_id {} (skipped)", spawn.id, map_id);
			continue;
		}
		spawn.map_name = map_found->second;
		spawn.point_x = static_cast<int>(cell_int(row, "point_x"));
		spawn.point_y = static_cast<int>(cell_int(row, "point_y"));
		spawn.range_x = static_cast<int>(cell_int(row, "range_x"));
		spawn.range_y = static_cast<int>(cell_int(row, "range_y"));
		spawn.range_width = static_cast<int>(cell_int(row, "range_width"));
		spawn.range_height = static_cast<int>(cell_int(row, "range_height"));
		spawn.spawn_limit = static_cast<int>(cell_int(row, "spawn_limit"));
		spawn.respawn_delay_ms = static_cast<int>(cell_int(row, "respawn_delay_ms"));
		spawn.facing = static_cast<int>(cell_int(row, "facing"));
		m_spawns.push_back(std::move(spawn));
	}

	// weighted pools for the multi spawners. Members whose creature_id has no template are dropped (a
	// spawner left with no usable members falls back to its creature_id at spawn time).
	std::size_t member_rows = 0;
	for (const hb::shared::db::row& row : world.select("creature_spawn_members", {}, {}))
	{
		const int creature_id = static_cast<int>(cell_int(row, "creature_id"));
		if (!m_templates.contains(creature_id))
		{
			continue;
		}
		spawn_member member;
		member.creature_id = creature_id;
		member.weight = std::max(1, static_cast<int>(cell_int(row, "weight")));
		m_members[static_cast<int>(cell_int(row, "spawn_id"))].push_back(member);
		++member_rows;
	}

	log::info("creatures: loaded {} template(s), {} active spawn(s), {} multi-spawn member(s)",
	          m_templates.size(), m_spawns.size(), member_rows);
	return true;
}

const creature_template* creature_service::template_of(int creature_id) const
{
	const auto found = m_templates.find(creature_id);
	return found != m_templates.end() ? &found->second : nullptr;
}

const std::vector<spawn_member>& creature_service::members(int spawn_id) const
{
	static const std::vector<spawn_member> none;
	const auto found = m_members.find(spawn_id);
	return found != m_members.end() ? found->second : none;
}

} // namespace hb::server
