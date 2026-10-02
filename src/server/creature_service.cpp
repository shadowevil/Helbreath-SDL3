#include "creature_service.h"

#include "named_columns.h"

#include "shared/util/log.h"

#include <algorithm>
#include <string>
#include <utility>

namespace hb::server
{

	bool creature_service::load(hb::shared::db::database& world)
	{
		m_templates.clear();
		m_spawns.clear();
		m_members.clear();
		m_report = load_report{};

		const hb::shared::db::row_set creatures_rows = m_report.read(world, "creatures", {}, {});
		const named_columns creatures_columns(creatures_rows);
		for (const hb::shared::db::row_set::row_view row : creatures_rows)
		{
			creature_template tmpl;
			tmpl.id = static_cast<int>(creatures_columns.integer(row, "id"));
			tmpl.display_id = static_cast<std::uint16_t>(creatures_columns.integer(row, "display_id"));
			tmpl.internal_name = creatures_columns.text(row, "internal_name");
			tmpl.hp_min = static_cast<int>(creatures_columns.integer(row, "hp_min"));
			tmpl.hp_max = static_cast<int>(creatures_columns.integer(row, "hp_max"));
			tmpl.mp_min = static_cast<int>(creatures_columns.integer(row, "mp_min"));
			tmpl.mp_max = static_cast<int>(creatures_columns.integer(row, "mp_max"));
			tmpl.damage_min = static_cast<int>(creatures_columns.integer(row, "damage_min"));
			tmpl.damage_max = static_cast<int>(creatures_columns.integer(row, "damage_max"));
			tmpl.defense_min = static_cast<int>(creatures_columns.integer(row, "defense_min"));
			tmpl.defense_max = static_cast<int>(creatures_columns.integer(row, "defense_max"));
			tmpl.base_crit_chance = creatures_columns.real(row, "base_crit_chance");
			tmpl.base_crit_damage = creatures_columns.real(row, "base_crit_damage");
			tmpl.experience_min = static_cast<int>(creatures_columns.integer(row, "experience_min"));
			tmpl.experience_max = static_cast<int>(creatures_columns.integer(row, "experience_max"));
			tmpl.gold_min = static_cast<int>(creatures_columns.integer(row, "gold_min"));
			tmpl.gold_max = static_cast<int>(creatures_columns.integer(row, "gold_max"));
			tmpl.sight_range = static_cast<int>(creatures_columns.integer(row, "sight_range"));
			tmpl.attack_range = static_cast<int>(creatures_columns.integer(row, "attack_range"));
			tmpl.chase_distance = static_cast<int>(creatures_columns.integer(row, "chase_distance"));
			if (tmpl.chase_distance < creature_template::chase_unlimited)
			{
				m_report.fault("creature '{}' (id {}) authors chase_distance {} - clamped to {}. A leash is 0 or more "
				               "tiles, or {} for none; nothing below that means anything",
				               tmpl.internal_name, tmpl.id, tmpl.chase_distance, creature_template::default_chase_distance,
				               creature_template::chase_unlimited);
				tmpl.chase_distance = creature_template::default_chase_distance;
			}
			tmpl.wander_distance = static_cast<int>(creatures_columns.integer(row, "wander_distance"));
			tmpl.is_aggressive = creatures_columns.integer(row, "is_aggressive") != 0;
			tmpl.faction = static_cast<int>(creatures_columns.integer(row, "faction"));
			tmpl.invulnerable = creatures_columns.integer(row, "invulnerable") != 0;
			tmpl.interactable = creatures_columns.integer(row, "interactable") != 0;
			tmpl.move_delay_ms = static_cast<int>(creatures_columns.integer(row, "move_delay_ms"));
			tmpl.attack_delay_ms = static_cast<int>(creatures_columns.integer(row, "attack_delay_ms"));
			tmpl.regen_time = static_cast<int>(creatures_columns.integer(row, "regen_time"));
			tmpl.regen_percent = creatures_columns.real(row, "regen_percent");
			tmpl.regen_tick = static_cast<int>(creatures_columns.integer(row, "regen_tick"));
			m_templates.emplace(tmpl.id, std::move(tmpl));
		}

		// resolve each spawn's map_id to the map's internal_name once (live instances are keyed by name)
		std::unordered_map<int, std::string> map_name_of;
		const hb::shared::db::row_set maps_rows = m_report.read(world, "maps", {"id", "internal_name"}, {});
		const named_columns maps_columns(maps_rows);
		for (const hb::shared::db::row_set::row_view row : maps_rows)
		{
			map_name_of.emplace(static_cast<int>(maps_columns.integer(row, "id")), maps_columns.text(row, "internal_name"));
		}

		const hb::shared::db::row_set creature_spawns_rows =
			m_report.read(world, "creature_spawns", {}, {{"active", static_cast<std::int64_t>(1)}});
		const named_columns creature_spawns_columns(creature_spawns_rows);
		for (const hb::shared::db::row_set::row_view row : creature_spawns_rows)
		{
			creature_spawn_def spawn;
			spawn.id = static_cast<int>(creature_spawns_columns.integer(row, "id"));
			spawn.creature_id = static_cast<int>(creature_spawns_columns.integer(row, "creature_id"));
			spawn.multi_creature = creature_spawns_columns.integer(row, "multi_creature") != 0;
			if (!m_templates.contains(spawn.creature_id))
			{
				m_report.fault("creature spawn {}: no template for creature_id {} (skipped)", spawn.id,
				             spawn.creature_id);
				continue;
			}
			const int map_id = static_cast<int>(creature_spawns_columns.integer(row, "map_id"));
			const auto map_found = map_name_of.find(map_id);
			if (map_found == map_name_of.end())
			{
				m_report.fault("creature spawn {}: unknown map_id {} (skipped)", spawn.id, map_id);
				continue;
			}
			spawn.map_name = map_found->second;
			spawn.point_x = static_cast<int>(creature_spawns_columns.integer(row, "point_x"));
			spawn.point_y = static_cast<int>(creature_spawns_columns.integer(row, "point_y"));
			spawn.range_x = static_cast<int>(creature_spawns_columns.integer(row, "range_x"));
			spawn.range_y = static_cast<int>(creature_spawns_columns.integer(row, "range_y"));
			spawn.range_width = static_cast<int>(creature_spawns_columns.integer(row, "range_width"));
			spawn.range_height = static_cast<int>(creature_spawns_columns.integer(row, "range_height"));
			spawn.spawn_limit = static_cast<int>(creature_spawns_columns.integer(row, "spawn_limit"));
			spawn.respawn_delay_ms = static_cast<int>(creature_spawns_columns.integer(row, "respawn_delay_ms"));
			spawn.facing = static_cast<int>(creature_spawns_columns.integer(row, "facing"));
			m_spawns.push_back(std::move(spawn));
		}

		// weighted pools for the multi spawners. Members whose creature_id has no template are dropped (a
		// spawner left with no usable members falls back to its creature_id at spawn time).
		std::size_t member_rows = 0;
		const hb::shared::db::row_set creature_spawn_members_rows = m_report.read(world, "creature_spawn_members", {}, {});
		const named_columns creature_spawn_members_columns(creature_spawn_members_rows);
		for (const hb::shared::db::row_set::row_view row : creature_spawn_members_rows)
		{
			const int creature_id = static_cast<int>(creature_spawn_members_columns.integer(row, "creature_id"));
			if (!m_templates.contains(creature_id))
			{
				continue;
			}
			spawn_member member;
			member.creature_id = creature_id;
			member.weight = std::max(1, static_cast<int>(creature_spawn_members_columns.integer(row, "weight")));
			m_members[static_cast<int>(creature_spawn_members_columns.integer(row, "spawn_id"))].push_back(member);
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
