#include "creature_service.h"

#include "named_columns.h"

#include "shared/util/log.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace hb::server
{

	bool creature_service::load(hb::shared::db::database& world)
	{
		m_templates.clear();
		m_spawns.clear();
		m_random_spawns.clear();
		m_map_limits.clear();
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
			tmpl.walk_ms = static_cast<int>(creatures_columns.integer(row, "walk_ms"));
			tmpl.regen_time = static_cast<int>(creatures_columns.integer(row, "regen_time"));
			tmpl.regen_percent = creatures_columns.real(row, "regen_percent");
			tmpl.regen_tick = static_cast<int>(creatures_columns.integer(row, "regen_tick"));
			tmpl.modifier_chance_percent = static_cast<int>(creatures_columns.integer(row, "modifier_chance_percent"));
			m_templates.emplace(tmpl.id, std::move(tmpl));
		}

		// every map id hb_world holds, so a spawn on an unknown map is refused here rather than at its first roll
		std::unordered_set<std::int64_t> known_map_ids;
		const hb::shared::db::row_set maps_rows = m_report.read(world, "maps", {"id"}, {});
		const named_columns maps_columns(maps_rows);
		for (const hb::shared::db::row_set::row_view row : maps_rows)
		{
			known_map_ids.insert(maps_columns.integer(row, "id"));
		}

		const hb::shared::db::row_set creature_spawns_rows =
			m_report.read(world, "creature_spawns", {}, {{"active", static_cast<std::int64_t>(1)}});
		const named_columns creature_spawns_columns(creature_spawns_rows);
		for (const hb::shared::db::row_set::row_view row : creature_spawns_rows)
		{
			creature_spawn_def spawn;
			spawn.id = static_cast<int>(creature_spawns_columns.integer(row, "id"));
			spawn.creature_id = static_cast<int>(creature_spawns_columns.integer(row, "creature_id"));
			if (!m_templates.contains(spawn.creature_id))
			{
				m_report.fault("creature spawn {}: no template for creature_id {} (skipped)", spawn.id,
				             spawn.creature_id);
				continue;
			}
			const std::int64_t map_id = creature_spawns_columns.integer(row, "map_id");
			if (!known_map_ids.contains(map_id))
			{
				m_report.fault("creature spawn {}: unknown map_id {} (skipped)", spawn.id, map_id);
				continue;
			}
			spawn.map_id = map_id;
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

		load_random_spawns(world, known_map_ids);
		load_map_limits(world, known_map_ids);

		log::info("creatures: loaded {} template(s), {} active spawn(s), {} map(s) with random spawns, {} map "
		          "creature limit(s)",
		          m_templates.size(), m_spawns.size(), m_random_spawns.size(), m_map_limits.size());
		return true;
	}

	void creature_service::load_random_spawns(hb::shared::db::database& world,
	                                          const std::unordered_set<std::int64_t>& known_map_ids)
	{
		std::unordered_map<std::int64_t, random_spawn_rule> rules;
		const hb::shared::db::row_set rule_rows = m_report.read(world, "map_random_spawn_rules", {}, {});
		const named_columns rule_columns(rule_rows);
		for (const hb::shared::db::row_set::row_view row : rule_rows)
		{
			random_spawn_rule rule;
			rule.map_id = rule_columns.integer(row, "map_id");
			if (!known_map_ids.contains(rule.map_id))
			{
				m_report.fault("random spawn rule: unknown map_id {} (skipped)", rule.map_id);
				continue;
			}
			rule.spawn_limit = static_cast<int>(rule_columns.integer(row, "spawn_limit"));
			rule.respawn_delay_ms = static_cast<int>(rule_columns.integer(row, "respawn_delay_ms"));
			rule.min_player_distance_tiles = static_cast<int>(rule_columns.integer(row, "min_player_distance_tiles"));
			rules.emplace(rule.map_id, std::move(rule));
		}

		const hb::shared::db::row_set member_rows = m_report.read(world, "map_random_spawn_members", {}, {});
		const named_columns member_columns(member_rows);
		for (const hb::shared::db::row_set::row_view row : member_rows)
		{
			const std::int64_t map_id = member_columns.integer(row, "map_id");
			const auto rule = rules.find(map_id);
			random_spawn_member member;
			member.creature_id = static_cast<int>(member_columns.integer(row, "creature_id"));
			if (rule == rules.end() || !m_templates.contains(member.creature_id))
			{
				m_report.fault("random spawn member {}: map {} has no rule or creature {} no template (skipped)",
				               member_columns.integer(row, "id"), map_id, member.creature_id);
				continue;
			}
			// The schema's checks hold these; the clamps only keep a roll's range sane if one is ever bypassed.
			member.weight = std::max(1, static_cast<int>(member_columns.integer(row, "weight")));
			member.followers_min = std::max(0, static_cast<int>(member_columns.integer(row, "followers_min")));
			member.followers_max =
				std::max(member.followers_min, static_cast<int>(member_columns.integer(row, "followers_max")));
			rule->second.members.push_back(member);
		}

		for (auto& [map_id, rule] : rules)
		{
			if (rule.members.empty())
			{
				m_report.fault("random spawn rule for map {} names no usable creature (skipped)", map_id);
				continue;
			}
			m_random_spawns.push_back(std::move(rule));
		}
		// One order however the hash map iterates, so a boot's fills and a test's rolls repeat.
		std::sort(m_random_spawns.begin(), m_random_spawns.end(),
		          [](const random_spawn_rule& left, const random_spawn_rule& right) { return left.map_id < right.map_id; });
	}

	void creature_service::load_map_limits(hb::shared::db::database& world,
	                                       const std::unordered_set<std::int64_t>& known_map_ids)
	{
		const hb::shared::db::row_set limit_rows = m_report.read(world, "map_creature_limits", {}, {});
		const named_columns limit_columns(limit_rows);
		for (const hb::shared::db::row_set::row_view row : limit_rows)
		{
			const std::int64_t map_id = limit_columns.integer(row, "map_id");
			const int limit = static_cast<int>(limit_columns.integer(row, "creature_limit"));
			// The schema's key and check hold both; the guards only keep a bypassed row from banning a whole map.
			if (!known_map_ids.contains(map_id) || limit < 1)
			{
				m_report.fault("map creature limit: map {} unknown or limit {} below 1 (skipped)", map_id, limit);
				continue;
			}
			m_map_limits[map_id] = limit;
		}
	}

	int creature_service::creature_limit_of(std::int64_t map_id) const
	{
		const auto found = m_map_limits.find(map_id);
		return found != m_map_limits.end() ? found->second : default_map_creature_limit;
	}

	const creature_template* creature_service::template_of(int creature_id) const
	{
		const auto found = m_templates.find(creature_id);
		return found != m_templates.end() ? &found->second : nullptr;
	}

#ifdef DEF_CLAUDE_TESTING
	void creature_service::self_test_define_random_spawn(random_spawn_rule rule)
	{
		std::erase_if(m_random_spawns, [&rule](const random_spawn_rule& held) { return held.map_id == rule.map_id; });
		m_random_spawns.push_back(std::move(rule));
	}

	void creature_service::self_test_define_map_limit(std::int64_t map_id, int limit)
	{
		m_map_limits[map_id] = limit;
	}
#endif

} // namespace hb::server
