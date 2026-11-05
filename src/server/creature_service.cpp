#include "creature_service.h"

#include "map_service.h"
#include "named_columns.h"

#include "shared/game/affix.h"
#include "shared/game/animation.h"
#include "shared/util/log.h"
#include "shared/util/version.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <exception>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace hb::server
{

	namespace
	{
		// HB-0875: a template's drop columns. A list id the catalog lacks, or a range its CHECKs refuse, is a fault
		// and repaired to no drop rather than guessed at.
		void read_drop_columns(creature_template& tmpl, const named_columns& columns,
		                       const hb::shared::db::row_set::row_view& row, const drop_list_catalog& lists,
		                       load_report& report)
		{
			constexpr std::int64_t no_list = 0;
			constexpr int least_passes = 1;
			const auto list_column = [&](std::string_view column)
			{
				const std::int64_t id = columns.integer(row, column); // NULL reads as 0: no list
				if (id != no_list && lists.list_of(id) == nullptr)
				{
					report.fault("creature '{}' (id {}) names {} {}, which no drop_lists row holds - it rolls none",
					             tmpl.internal_name, tmpl.id, column, id);
					return no_list;
				}
				return id;
			};
			tmpl.primary_drop_list_id = list_column("primary_drop_list_id");
			tmpl.secondary_drop_list_id = list_column("secondary_drop_list_id");
			tmpl.drop_passes_min = static_cast<int>(columns.integer(row, "drop_passes_min"));
			tmpl.drop_passes_max = static_cast<int>(columns.integer(row, "drop_passes_max"));
			if (tmpl.drop_passes_min < least_passes || tmpl.drop_passes_max < tmpl.drop_passes_min)
			{
				report.fault("creature '{}' (id {}) authors drop passes {}..{} - clamped to {}. A kill makes at least "
				             "one pass and max is never below min",
				             tmpl.internal_name, tmpl.id, tmpl.drop_passes_min, tmpl.drop_passes_max, least_passes);
				tmpl.drop_passes_min = least_passes;
				tmpl.drop_passes_max = least_passes;
			}
			tmpl.gold_drop_chance = hb::shared::game::affix_roll_chance_ticks(columns.real(row, "gold_drop_chance"));
			tmpl.gold_drop_min = static_cast<int>(columns.integer(row, "gold_drop_min"));
			tmpl.gold_drop_max = static_cast<int>(columns.integer(row, "gold_drop_max"));
			if (tmpl.gold_drop_min < 0 || tmpl.gold_drop_max < tmpl.gold_drop_min)
			{
				report.fault("creature '{}' (id {}) authors gold_drop {}..{} - it drops no gold. The amount is 0 or "
				             "more and max is never below min",
				             tmpl.internal_name, tmpl.id, tmpl.gold_drop_min, tmpl.gold_drop_max);
				tmpl.gold_drop_chance = 0;
				tmpl.gold_drop_min = 0;
				tmpl.gold_drop_max = 0;
			}
			tmpl.drops_nothing = columns.integer(row, "drops_nothing") != 0;
		}
	} // namespace

#ifdef DEF_CLAUDE_TESTING
	namespace
	{
		// The facings a test spawn may fix (0-7), or creature_spawn_def::spawn_facing_random.
		constexpr int last_facing = static_cast<int>(hb::shared::game::direction_count) - 1;

		// A test spawn's rect lies wholly on its map and holds at least one walkable tile.
		bool rect_usable(const creature_spawn_def& spawn, const hb::shared::game::map_data& map)
		{
			const int last_x = spawn.range_x + spawn.range_width - 1;
			const int last_y = spawn.range_y + spawn.range_height - 1;
			if (!map.in_bounds(spawn.range_x, spawn.range_y) || !map.in_bounds(last_x, last_y))
			{
				return false;
			}
			for (int y = spawn.range_y; y <= last_y; ++y)
			{
				for (int x = spawn.range_x; x <= last_x; ++x)
				{
					if (map.is_passable(x, y))
					{
						return true;
					}
				}
			}
			return false;
		}

		// One test spawn entry read from its json object; the reason it is refused, or empty.
		std::string read_test_entry(const nlohmann::json& entry, creature_spawn_def& spawn)
		{
			const nlohmann::json& point = entry.at("point");
			spawn.point_x = point.at(0).get<int>();
			spawn.point_y = point.at(1).get<int>();
			if (const auto rect = entry.find("rect"); rect != entry.end())
			{
				spawn.range_x = rect->at("x").get<int>();
				spawn.range_y = rect->at("y").get<int>();
				spawn.range_width = rect->at("w").get<int>();
				spawn.range_height = rect->at("h").get<int>();
			}
			spawn.spawn_limit = entry.at("spawn_limit").get<int>();
			spawn.respawn_delay_ms = entry.at("respawn_delay_ms").get<int>();
			spawn.facing = entry.value("facing", creature_spawn_def::spawn_facing_random);
			if (const auto wander = entry.find("wander"); wander != entry.end())
			{
				spawn.wander_radius = wander->get<int>();
			}
			if (spawn.spawn_limit < 1 || spawn.respawn_delay_ms < 0 || spawn.range_width < 0 || spawn.range_height < 0)
			{
				return "spawn_limit below 1, or a negative respawn_delay_ms or rect size";
			}
			if (spawn.facing < creature_spawn_def::spawn_facing_random || spawn.facing > last_facing)
			{
				return "facing outside 0-7 (or omitted for a random one)";
			}
			if (spawn.wander_radius.has_value() && *spawn.wander_radius < 0)
			{
				return "a negative wander radius";
			}
			return {};
		}
	} // namespace
#endif

	std::optional<std::string> creature_service::test_spawns_text(const test_spawns_file& test_spawns)
	{
		// The gate is here as well as at the caller: only a Debug DEV build reads test spawns, whatever it is handed.
#ifdef DEF_CLAUDE_TESTING
		if (!test_spawns.has_value() || hb::shared::channel() != hb::shared::build_channel::dev)
		{
			return std::nullopt;
		}
		std::ifstream in(*test_spawns, std::ios::binary);
		if (!in)
		{
			return std::nullopt;
		}
		return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
#else
		static_cast<void>(test_spawns);
		return std::nullopt;
#endif
	}

	bool creature_service::load(hb::shared::db::database& world, const test_spawns_file& test_spawns)
	{
		m_templates.clear();
		m_spawns.clear();
		m_random_spawns.clear();
		m_map_limits.clear();
		m_report = load_report{};
		m_drop_lists.load(world, m_report); // HB-0875: before the templates, which name its lists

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
			tmpl.hit_ratio = static_cast<int>(creatures_columns.integer(row, "hit_ratio"));
			tmpl.dodge_min = static_cast<int>(creatures_columns.integer(row, "dodge_min"));
			tmpl.dodge_max = static_cast<int>(creatures_columns.integer(row, "dodge_max"));
			tmpl.flat_defense = static_cast<int>(creatures_columns.integer(row, "defense"));
			tmpl.experience_min = static_cast<int>(creatures_columns.integer(row, "experience_min"));
			tmpl.experience_max = static_cast<int>(creatures_columns.integer(row, "experience_max"));
			read_drop_columns(tmpl, creatures_columns, row, m_drop_lists, m_report); // HB-0875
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
		std::unordered_map<std::string, std::int64_t> map_ids_by_name;
		const hb::shared::db::row_set maps_rows = m_report.read(world, "maps", {"id", "internal_name"}, {});
		const named_columns maps_columns(maps_rows);
		for (const hb::shared::db::row_set::row_view row : maps_rows)
		{
			known_map_ids.insert(maps_columns.integer(row, "id"));
			map_ids_by_name.emplace(maps_columns.text(row, "internal_name"), maps_columns.integer(row, "id"));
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
		load_categories(world); // HB-0862
#ifdef DEF_CLAUDE_TESTING
		if (const std::optional<std::string> text = test_spawns_text(test_spawns))
		{
			load_test_spawns(*test_spawns, *text, map_ids_by_name);
		}
#else
		static_cast<void>(test_spawns);
#endif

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

	void creature_service::load_categories(hb::shared::db::database& world)
	{
		m_category_ids.clear();
		m_category_members.clear();
		const hb::shared::db::row_set category_rows = m_report.read(world, "creature_categories", {"id"}, {});
		const named_columns category_columns(category_rows);
		for (const hb::shared::db::row_set::row_view row : category_rows)
		{
			m_category_ids.insert(static_cast<int>(category_columns.integer(row, "id")));
		}
		const hb::shared::db::row_set member_rows = m_report.read(world, "creature_category_members", {}, {});
		const named_columns member_columns(member_rows);
		for (const hb::shared::db::row_set::row_view row : member_rows)
		{
			const int category_id = static_cast<int>(member_columns.integer(row, "category_id"));
			const int creature_id = static_cast<int>(member_columns.integer(row, "creature_id"));
			// The schema's keys hold both; the guard keeps a bypassed row from naming nothing.
			if (!m_category_ids.contains(category_id) || !m_templates.contains(creature_id))
			{
				m_report.fault("creature category member: category {} or creature {} unknown (skipped)", category_id,
				               creature_id);
				continue;
			}
			m_category_members.insert(category_member_key(category_id, creature_id));
		}
	}

	std::uint64_t creature_service::category_member_key(int category_id, int creature_id)
	{
		constexpr int id_bits = 32; // each id fills one half of the key
		return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(category_id)) << id_bits) |
		       static_cast<std::uint32_t>(creature_id);
	}

	bool creature_service::in_category(int creature_id, int category_id) const
	{
		return m_category_members.contains(category_member_key(category_id, creature_id));
	}

#ifdef DEF_CLAUDE_TESTING
	void creature_service::self_test_define_category_member(int category_id, int creature_id)
	{
		m_category_ids.insert(category_id);
		m_category_members.insert(category_member_key(category_id, creature_id));
	}
#endif

#ifdef DEF_CLAUDE_TESTING
	void creature_service::load_test_spawns(const std::filesystem::path& file, const std::string& text,
	                                        const std::unordered_map<std::string, std::int64_t>& map_ids_by_name)
	{
		nlohmann::json document;
		try
		{
			// allow_exceptions=true, ignore_comments=true
			document = nlohmann::json::parse(text, nullptr, true, true);
		}
		catch (const std::exception& failure)
		{
			log::warning("creatures: test spawns file '{}' is not valid json - no test spawns ({})", file.string(),
			             failure.what());
			return;
		}
		std::unordered_map<std::string, int> creature_ids_by_name;
		for (const auto& [id, tmpl] : m_templates)
		{
			creature_ids_by_name.emplace(tmpl.internal_name, id);
		}
		const nlohmann::json spawns = document.is_object() ? document.value("spawns", nlohmann::json::array())
		                                                   : nlohmann::json::array();
		int next_id = 0;
		std::size_t loaded = 0;
		for (const nlohmann::json& entry : spawns)
		{
			// Ids count down from -1 in entry order, so they never meet a creature_spawns id.
			--next_id;
			creature_spawn_def spawn;
			spawn.id = next_id;
			spawn.from_test_file = true;
			std::string refusal;
			std::string creature_name;
			try
			{
				creature_name = entry.at("creature").get<std::string>();
				const std::string map_name = entry.at("map").get<std::string>();
				const auto creature = creature_ids_by_name.find(creature_name);
				const auto map = map_ids_by_name.find(map_name);
				if (creature == creature_ids_by_name.end())
				{
					refusal = std::format("no creature '{}'", creature_name);
				}
				else if (map == map_ids_by_name.end())
				{
					refusal = std::format("no map '{}'", map_name);
				}
				else
				{
					spawn.creature_id = creature->second;
					spawn.map_id = map->second;
					refusal = read_test_entry(entry, spawn);
				}
			}
			catch (const std::exception& failure)
			{
				refusal = failure.what();
			}
			if (!refusal.empty())
			{
				log::warning("creatures: test spawn {} ('{}') skipped - {}", -spawn.id, creature_name, refusal);
				continue;
			}
			m_spawns.push_back(std::move(spawn));
			++loaded;
		}
		log::info("creatures: {} DEV test spawn(s) from '{}'", loaded, file.string());
	}
#endif

	void creature_service::screen_test_spawns(const map_service& maps)
	{
#ifdef DEF_CLAUDE_TESTING
		std::erase_if(m_spawns, [&maps](const creature_spawn_def& spawn)
		{
			if (!spawn.from_test_file)
			{
				return false;
			}
			const hb::shared::game::map_data* map = maps.map_of(spawn.map_id);
			if (map == nullptr || !map->is_passable(spawn.point_x, spawn.point_y))
			{
				log::warning("creatures: test spawn {} skipped - its point ({},{}) on '{}' is off the map or blocked",
				             -spawn.id, spawn.point_x, spawn.point_y, maps.label_of(spawn.map_id));
				return true;
			}
			if (spawn.range_width > 0 && spawn.range_height > 0 && !rect_usable(spawn, *map))
			{
				log::warning("creatures: test spawn {} skipped - its rect ({},{} {}x{}) on '{}' runs off the map or "
				             "holds no walkable tile",
				             -spawn.id, spawn.range_x, spawn.range_y, spawn.range_width, spawn.range_height,
				             maps.label_of(spawn.map_id));
				return true;
			}
			return false;
		});
#else
		static_cast<void>(maps); // a Release build loads no test spawns, so there is nothing to screen
#endif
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

	void creature_service::self_test_define_template(creature_template tmpl)
	{
		const int id = tmpl.id;
		m_templates.insert_or_assign(id, std::move(tmpl));
	}

	void creature_service::self_test_define_drop_list(std::int64_t drop_list_id, std::vector<drop_list_entry> entries)
	{
		m_drop_lists.self_test_define(drop_list_id, std::move(entries));
	}
#endif

} // namespace hb::server
