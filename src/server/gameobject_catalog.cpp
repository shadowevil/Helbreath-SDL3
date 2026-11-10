#include "gameobject_catalog.h"

#include "schema/models/models.h"
#include "shared/db/cell_readers.h"
#include "shared/game/map_difficulty.h"
#include "shared/game/profession.h"
#include "shared/net/cache_catalog_columns.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace hb::server
{

	bool gameobject_catalog::load(hb::shared::db::database& world)
	{
		m_definitions.clear();
		m_herbs.clear();
		m_report = load_report{};
		m_drop_tables.load(world, m_report);

		// The types first: every rule, dialog and footprint row is attached to one.
		load_types(world);
		load_use_rules(world);
		load_dialogs(world);
		load_resource_rules(world);
		load_stations(world);
		load_herbs(world);
		std::size_t inert = 0;
		for (const auto& [gameobject_id, definition] : m_definitions)
		{
			if (definition.use_rule.has_value() && !definition.interactive())
			{
				log::warning("map service: gameobject id {} has use rules but no action row (inert)", gameobject_id);
				++inert;
			}
		}
		log::debug("map service: {} interactive gameobject type(s), {} with inert use rules", interactive_count(), inert);
		return load_footprints(world);
	}

	void gameobject_catalog::load_types(hb::shared::db::database& world)
	{
		const hb::shared::db::row_set rows =
			m_report.read(world, "gameobjects", {"id", "display_id", "category", "no_see_through", "color_id"}, {});
		const hb::shared::db::column_index id_at = rows.column("id");
		const hb::shared::db::column_index display_id_at = rows.column("display_id");
		const hb::shared::db::column_index category_at = rows.column("category");
		const hb::shared::db::column_index no_see_through_at = rows.column("no_see_through");
		const hb::shared::db::column_index color_id_at = rows.column("color_id");
		m_definitions.reserve(rows.size());
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = row.int64(id_at);
			const std::int64_t display_id = row.int64(display_id_at);
			const std::int64_t category = row.int64(category_at);
			// object_appeared carries the catalog id as a u32, so a wider one could not reach a client intact
			if (!hb::shared::game::is_valid_gameobject_display_id(display_id) ||
			    !hb::shared::game::is_valid_gameobject_category(category) || gameobject_id < 1 ||
			    gameobject_id > std::numeric_limits<std::uint32_t>::max())
			{
				m_report.severe("map service: gameobjects id {} has display_id {} and category {}, outside the table's "
				                "or the wire's ranges (left out of the catalog)",
				                gameobject_id, display_id, category);
				continue;
			}
			gameobject_definition definition;
			definition.display_id = static_cast<std::uint16_t>(display_id);
			definition.category = static_cast<hb::shared::game::gameobject_category>(category);
			definition.no_see_through = row.int64(no_see_through_at) != 0;
			const std::int64_t color_id = row.is_null(color_id_at) ? 0 : row.int64(color_id_at);
			if (color_id < 0 || color_id > std::numeric_limits<std::uint16_t>::max())
			{
				m_report.severe("map service: gameobjects id {} has color_id {}, outside the wire's range (untinted)",
				                gameobject_id, color_id);
			}
			else
			{
				definition.color_id = static_cast<std::uint16_t>(color_id);
			}
			m_definitions.emplace(gameobject_id, definition);
		}
		log::debug("map service: {} gameobject type(s) in the catalog", m_definitions.size());
	}

	void gameobject_catalog::load_use_rules(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		using columns = hb::shared::net::gameobject_use_rule_columns;
		const hb::shared::db::row_set rows =
			m_report.read(world, "gameobject_use_rules", hb::shared::net::column_list(columns::names), {});
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = hb::shared::db::cell_int(row, columns::gameobject_id);
			const std::int64_t use_range = hb::shared::db::cell_int(row, columns::use_range);
			const std::int64_t cooldown_seconds = hb::shared::db::cell_int(row, columns::cooldown_seconds);
			const std::int64_t min_level = hb::shared::db::cell_int(row, columns::min_level);
			const auto found = m_definitions.find(gameobject_id);
			// the key and the CHECKs make every refusal below unreachable; never serve a guessed rule
			if (found == m_definitions.end() || !game::is_valid_gameobject_use_range(use_range) ||
			    cooldown_seconds < 0 || cooldown_seconds > std::numeric_limits<int>::max() || min_level < 1 ||
			    min_level > std::numeric_limits<int>::max())
			{
				m_report.severe("map service: gameobject_use_rules row for id {} (range {}, cooldown {}, min level {}) "
				                "is outside the catalog or the table's ranges (left out)",
				                gameobject_id, use_range, cooldown_seconds, min_level);
				continue;
			}
			gameobject_use_rule rule;
			rule.use_range = static_cast<int>(use_range);
			rule.cooldown_seconds = static_cast<int>(cooldown_seconds);
			rule.min_level = static_cast<int>(min_level);
			if (!row.is_null(columns::faction))
			{
				const std::int64_t faction = hb::shared::db::cell_int(row, columns::faction);
				if (!is_player_faction(faction))
				{
					m_report.severe("map service: gameobject_use_rules row for id {} names faction {}, not a player "
					                "faction (left out)",
					                gameobject_id, faction);
					continue;
				}
				rule.faction = static_cast<game::faction>(faction);
			}
			if (!row.is_null(columns::required_item_id))
			{
				rule.required_item_id = hb::shared::db::cell_int(row, columns::required_item_id);
			}
			found->second.use_rule = rule;
		}
	}

	void gameobject_catalog::load_dialogs(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		using columns = hb::shared::net::gameobject_dialog_columns;
		const hb::shared::db::row_set rows =
			m_report.read(world, "gameobject_dialog", hb::shared::net::column_list(columns::names), {});
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = hb::shared::db::cell_int(row, columns::gameobject_id);
			const std::int64_t dialog_id = hb::shared::db::cell_int(row, columns::dialog_id);
			const auto found = m_definitions.find(gameobject_id);
			// the key into gameobject_use_rules and the CHECK make these unreachable
			if (found == m_definitions.end() || !found->second.use_rule.has_value() ||
			    !game::is_valid_gameobject_dialog_kind(dialog_id))
			{
				m_report.severe("map service: gameobject_dialog row for id {} (dialog {}) has no use rules or an "
				                "unknown dialog kind (left out)",
				                gameobject_id, dialog_id);
				continue;
			}
			found->second.dialog = static_cast<game::gameobject_dialog_kind>(dialog_id);
		}
	}

	void gameobject_catalog::load_resource_rules(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		using columns = hb::shared::net::gameobject_resource_rule_columns;
		const hb::shared::db::row_set rows =
			m_report.read(world, "gameobject_resource_rules", hb::shared::net::column_list(columns::names), {});
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = hb::shared::db::cell_int(row, columns::gameobject_id);
			gameobject_resource_rule rule;
			rule.profession_id = hb::shared::db::cell_int(row, columns::profession_id);
			const std::int64_t item_type = hb::shared::db::cell_int(row, columns::required_item_type);
			const std::int64_t item_sub_type = hb::shared::db::cell_int(row, columns::required_item_sub_type);
			const std::int64_t required_skill = hb::shared::db::cell_int(row, columns::required_skill);
			const std::int64_t hits = hb::shared::db::cell_int(row, columns::hits_to_deplete);
			const auto found = m_definitions.find(gameobject_id);
			// the key and the CHECKs make these unreachable; the wire carries the ids and the type as u8
			constexpr std::int64_t wire_byte_max = std::numeric_limits<std::uint8_t>::max();
			if (found == m_definitions.end() || !game::is_strikable_category(found->second.category) ||
			    rule.profession_id < 1 || rule.profession_id > wire_byte_max || item_type < 0 ||
			    item_type > wire_byte_max || item_sub_type < 0 || item_sub_type > wire_byte_max ||
			    required_skill < game::profession_required_skill_min ||
			    required_skill > game::profession_required_skill_max || hits < 1 ||
			    hits > std::numeric_limits<int>::max())
			{
				m_report.severe("map service: gameobject_resource_rules row for id {} (profession {}, tool {}/{}, skill "
				                "{}, hits {}) is outside the catalog, not a resource or tree type, or outside the table's "
				                "ranges (left out)",
				                gameobject_id, rule.profession_id, item_type, item_sub_type, required_skill, hits);
				continue;
			}
			rule.required_item_type = static_cast<int>(item_type);
			rule.required_item_sub_type = static_cast<int>(item_sub_type);
			rule.required_skill = static_cast<int>(required_skill);
			rule.hits_to_deplete = static_cast<int>(hits);
			resource_yield rare_yield;
			constexpr std::int64_t permille_full = hb::shared::schema::models::drop_chance_permille_max;
			const std::int64_t chance_at_requirement =
				hb::shared::db::cell_int(row, columns::drop_chance_at_requirement_permille);
			const std::int64_t chance_at_max = hb::shared::db::cell_int(row, columns::drop_chance_at_max_permille);
			if (chance_at_requirement < 0 || chance_at_requirement > permille_full || chance_at_max < 0 ||
			    chance_at_max > permille_full)
			{
				m_report.severe("map service: gameobject_resource_rules row for id {} has a drop chance outside "
				                "0..1000 permille ({} / {}) (no drops)",
				                gameobject_id, chance_at_requirement, chance_at_max);
			}
			else
			{
				rare_yield.chance_at_requirement_permille = static_cast<int>(chance_at_requirement);
				rare_yield.chance_at_max_permille = static_cast<int>(chance_at_max);
			}
			if (!row.is_null(columns::drop_table_id))
			{
				const std::int64_t drop_table_id = hb::shared::db::cell_int(row, columns::drop_table_id);
				if (m_drop_tables.table_of(drop_table_id) == nullptr)
				{
					// the key makes this unreachable; the node still works, it yields nothing
					m_report.severe("map service: gameobject_resource_rules row for id {} names drop table {}, which the "
					                "catalog lacks (no drops)",
					                gameobject_id, drop_table_id);
				}
				else
				{
					rare_yield.drop_table_id = drop_table_id;
					rule.yields.push_back(rare_yield);
				}
			}
			found->second.resource = rule;
		}
	}

	void gameobject_catalog::load_stations(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		const hb::shared::db::row_set rows = m_report.read(world, "gameobject_stations", {"gameobject_id", "station_type"}, {});
		const hb::shared::db::column_index id_at = rows.column("gameobject_id");
		const hb::shared::db::column_index type_at = rows.column("station_type");
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = row.int64(id_at);
			const std::int64_t type = row.int64(type_at);
			const auto found = m_definitions.find(gameobject_id);
			// the key into gameobject_use_rules and the CHECK make these unreachable
			if (found == m_definitions.end() || found->second.category != game::gameobject_category::station ||
			    !found->second.use_rule.has_value() || !game::is_valid_gameobject_station_type(type))
			{
				m_report.severe("map service: gameobject_stations row for id {} (station type {}) names no station-category "
				                "type with use rules, or an unknown station type (left out)",
				                gameobject_id, type);
				continue;
			}
			found->second.station = static_cast<game::station_type>(type);
		}
	}

	void gameobject_catalog::load_herbs(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		const hb::shared::db::row_set herb_rows = m_report.read(
			world, "herbs",
			{"id", "internal_name", "herb_group", "item_id", "yield_qty", "required_skill", "spawn_weight", "min_map_tier"}, {});
		const hb::shared::db::column_index id_at = herb_rows.column("id");
		const hb::shared::db::column_index name_at = herb_rows.column("internal_name");
		const hb::shared::db::column_index group_at = herb_rows.column("herb_group");
		const hb::shared::db::column_index item_at = herb_rows.column("item_id");
		const hb::shared::db::column_index qty_at = herb_rows.column("yield_qty");
		const hb::shared::db::column_index skill_at = herb_rows.column("required_skill");
		const hb::shared::db::column_index weight_at = herb_rows.column("spawn_weight");
		const hb::shared::db::column_index tier_at = herb_rows.column("min_map_tier");
		for (const hb::shared::db::row_set::row_view row : herb_rows)
		{
			const std::int64_t herb_id = row.int64(id_at);
			const std::int64_t group = row.int64(group_at);
			const std::int64_t item_id = row.int64(item_at);
			const std::int64_t qty = row.int64(qty_at);
			const std::int64_t skill = row.int64(skill_at);
			const std::int64_t weight = row.int64(weight_at);
			const std::int64_t min_tier = row.int64(tier_at);
			// the CHECKs make every refusal unreachable; herb_gather_state carries the item id as a u32 and qty as a u16
			if (herb_id < 1 || !game::is_valid_herb_group(group) || item_id < 1 ||
			    item_id > std::numeric_limits<std::uint32_t>::max() || qty < 1 || qty > game::herb_yield_qty_max ||
			    skill < game::profession_required_skill_min || skill > game::profession_required_skill_max ||
			    weight < 1 || weight > std::numeric_limits<int>::max() || min_tier < 1 ||
			    min_tier > game::map_difficulty_tier_max)
			{
				m_report.severe("map service: herbs row {} (group {}, item {}, qty {}, skill {}, weight {}, tier {}) is "
				                "outside the table's ranges (left out)",
				                herb_id, group, item_id, qty, skill, weight, min_tier);
				continue;
			}
			herb_definition herb;
			herb.id = herb_id;
			herb.internal_name = row.text(name_at);
			herb.group = static_cast<game::herb_group>(group);
			herb.item_id = item_id;
			herb.yield_qty = static_cast<int>(qty);
			herb.required_skill = static_cast<int>(skill);
			herb.spawn_weight = static_cast<int>(weight);
			herb.min_map_tier = static_cast<int>(min_tier);
			m_herbs.insert_or_assign(herb_id, std::move(herb));
		}
		const hb::shared::db::row_set variant_rows = m_report.read(world, "gameobject_herbs", {"gameobject_id", "herb_id"}, {});
		const hb::shared::db::column_index gameobject_at = variant_rows.column("gameobject_id");
		const hb::shared::db::column_index herb_at = variant_rows.column("herb_id");
		for (const hb::shared::db::row_set::row_view row : variant_rows)
		{
			const std::int64_t gameobject_id = row.int64(gameobject_at);
			const std::int64_t herb_id = row.int64(herb_at);
			const auto type = m_definitions.find(gameobject_id);
			const auto herb = m_herbs.find(herb_id);
			// the keys make the misses unreachable; a herb is a resource-category plant with no strike rule
			if (type == m_definitions.end() || herb == m_herbs.end() ||
			    type->second.category != game::gameobject_category::resource || type->second.resource.has_value())
			{
				m_report.severe("map service: gameobject_herbs row for id {} (herb {}) names no resource-category type "
				                "without a strike rule, or a herb the catalog lacks (left out)",
				                gameobject_id, herb_id);
				continue;
			}
			type->second.herb_id = herb_id;
			herb->second.gameobject_ids.push_back(gameobject_id);
		}
		for (auto& [herb_id, herb] : m_herbs)
		{
			std::ranges::sort(herb.gameobject_ids);
		}
		log::debug("map service: {} herb(s) loaded", m_herbs.size());
	}

	const herb_definition* gameobject_catalog::herb_of(std::int64_t herb_id) const
	{
		const auto found = m_herbs.find(herb_id);
		return found != m_herbs.end() ? &found->second : nullptr;
	}

	bool gameobject_catalog::load_footprints(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		using columns = hb::shared::net::gameobject_footprint_columns;
		const hb::shared::db::row_set rows =
			m_report.read(world, "gameobject_footprints", hb::shared::net::column_list(columns::names), {});
		bool offsets_fit = true;
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			const std::int64_t gameobject_id = hb::shared::db::cell_int(row, columns::gameobject_id);
			const std::int64_t dx = hb::shared::db::cell_int(row, columns::dx);
			const std::int64_t dy = hb::shared::db::cell_int(row, columns::dy);
			if (!game::is_valid_footprint_offset(dx) || !game::is_valid_footprint_offset(dy))
			{
				m_report.severe("map service: gameobject_footprints row for id {} has offset ({},{}), outside the "
				                "cache's i8 range - refusing to load",
				                gameobject_id, dx, dy);
				offsets_fit = false;
				continue;
			}
			const auto found = m_definitions.find(gameobject_id);
			if (found == m_definitions.end())
			{
				// the key makes this unreachable while hb_world holds its constraints
				m_report.severe("map service: gameobject_footprints row ({},{}) names gameobject id {}, which the "
				                "catalog lacks (left out)",
				                dx, dy, gameobject_id);
				continue;
			}
			found->second.footprint.push_back(
				game::footprint_offset{.dx = static_cast<std::int8_t>(dx), .dy = static_cast<std::int8_t>(dy)});
		}
		if (!offsets_fit)
		{
			return false;
		}

		std::size_t tiles = 0;
		for (auto& [gameobject_id, definition] : m_definitions)
		{
			std::ranges::sort(definition.footprint, game::footprint_offset_before);
			const auto [first_duplicate, end] = std::ranges::unique(definition.footprint);
			definition.footprint.erase(first_duplicate, end);
			tiles += definition.footprint.size();
		}
		if (tiles == 0)
		{
			log::warning("map service: gameobject_footprints is empty - no placed object blocks a tile (world data "
			             "migration {} not applied?)",
			             required_footprint_data);
			return true;
		}
		log::debug("map service: {} gameobject type(s) block {} footprint tile(s)", footprint_type_count(), tiles);
		return true;
	}

	bool gameobject_catalog::is_player_faction(std::int64_t stored)
	{
		namespace game = hb::shared::game;
		return stored == static_cast<std::int64_t>(game::faction::traveler) ||
		       stored == static_cast<std::int64_t>(game::faction::aresden) ||
		       stored == static_cast<std::int64_t>(game::faction::elvine);
	}

	const gameobject_definition* gameobject_catalog::definition_of(std::int64_t gameobject_id) const
	{
		const auto found = m_definitions.find(gameobject_id);
		if (found == m_definitions.end())
		{
			return nullptr;
		}
		return &found->second;
	}

	std::size_t gameobject_catalog::interactive_count() const
	{
		return static_cast<std::size_t>(std::ranges::count_if(
			m_definitions, [](const auto& entry) { return entry.second.interactive(); }));
	}

	std::size_t gameobject_catalog::footprint_type_count() const
	{
		return static_cast<std::size_t>(std::ranges::count_if(
			m_definitions, [](const auto& entry) { return !entry.second.footprint.empty(); }));
	}

	std::vector<std::uint8_t> gameobject_catalog::footprints_blob() const
	{
		std::vector<hb::shared::net::object_footprint_cache_row> rows;
		for (const auto& [gameobject_id, definition] : m_definitions)
		{
			if (!definition.footprint.empty() || definition.no_see_through)
			{
				rows.push_back({.gameobject_id = static_cast<std::uint32_t>(gameobject_id),
				                .tiles = definition.footprint,
				                .no_see_through = static_cast<std::uint8_t>(definition.no_see_through ? 1 : 0)});
			}
		}
		std::ranges::sort(rows, {}, &hb::shared::net::object_footprint_cache_row::gameobject_id);
		return hb::shared::net::serialize_object_footprints_blob(rows);
	}

	std::vector<std::uint8_t> gameobject_catalog::interactions_blob() const
	{
		std::vector<hb::shared::net::gameobject_interaction_cache_row> rows;
		for (const auto& [gameobject_id, definition] : m_definitions)
		{
			if (!definition.interactive())
			{
				continue;
			}
			hb::shared::net::gameobject_interaction_cache_row row;
			row.gameobject_id = static_cast<std::uint32_t>(gameobject_id);
			row.use_range = static_cast<std::uint8_t>(definition.use_rule->use_range);
			row.display_id = definition.display_id;
			if (definition.station.has_value())
			{
				row.action = static_cast<std::uint8_t>(hb::shared::game::gameobject_action::station);
				row.action_kind = static_cast<std::uint8_t>(*definition.station);
			}
			else
			{
				row.action = static_cast<std::uint8_t>(hb::shared::game::gameobject_action::dialog);
				row.action_kind = static_cast<std::uint8_t>(*definition.dialog);
			}
			rows.push_back(row);
		}
		// HB-0645: the struck types. This catalog is the only builder of resource 8's rows.
		for (const auto& [gameobject_id, definition] : m_definitions)
		{
			if (!definition.resource.has_value())
			{
				continue;
			}
			const gameobject_resource_rule& rule = *definition.resource;
			hb::shared::net::gameobject_interaction_cache_row row;
			row.gameobject_id = static_cast<std::uint32_t>(gameobject_id);
			row.use_range = static_cast<std::uint8_t>(hb::shared::game::resource_strike_range_tiles);
			row.action = static_cast<std::uint8_t>(hb::shared::game::gameobject_action::strike);
			row.action_kind = static_cast<std::uint8_t>(rule.profession_id);
			row.required_item_type = static_cast<std::uint8_t>(rule.required_item_type);
			row.required_item_sub_type = static_cast<std::uint8_t>(rule.required_item_sub_type);
			row.required_skill = static_cast<std::uint16_t>(rule.required_skill);
			row.display_id = definition.display_id;
			row.color_id = definition.color_id;
			rows.push_back(row);
		}
		// HB-0815: the herbs, picked by hand: no tool, the herb's skill; the client gates the row on Herbalism learned.
		for (const auto& [gameobject_id, definition] : m_definitions)
		{
			const herb_definition* herb = definition.herb_id.has_value() ? herb_of(*definition.herb_id) : nullptr;
			if (herb == nullptr)
			{
				continue;
			}
			hb::shared::net::gameobject_interaction_cache_row row;
			row.gameobject_id = static_cast<std::uint32_t>(gameobject_id);
			row.use_range = static_cast<std::uint8_t>(hb::shared::game::herb_gather_range_tiles);
			row.action = static_cast<std::uint8_t>(hb::shared::game::gameobject_action::gather);
			row.action_kind = static_cast<std::uint8_t>(hb::shared::game::profession_herbalism_id);
			row.required_item_type = 0;
			row.required_item_sub_type = 0;
			row.required_skill = static_cast<std::uint16_t>(herb->required_skill);
			row.display_id = definition.display_id;
			row.color_id = definition.color_id;
			rows.push_back(row);
		}
		std::ranges::sort(rows, {}, &hb::shared::net::gameobject_interaction_cache_row::gameobject_id);
		return hb::shared::net::serialize_gameobject_interactions_blob(rows);
	}

#ifdef DEF_CLAUDE_TESTING
	void gameobject_catalog::self_test_define(std::int64_t gameobject_id, gameobject_definition definition)
	{
		m_definitions.insert_or_assign(gameobject_id, std::move(definition));
	}

	void gameobject_catalog::self_test_define_drop_table(std::int64_t drop_table_id, std::vector<drop_list_entry> entries)
	{
		m_drop_tables.self_test_define(drop_table_id, std::move(entries));
	}

	void gameobject_catalog::self_test_define_herb(herb_definition herb)
	{
		for (const std::int64_t gameobject_id : herb.gameobject_ids)
		{
			if (const auto type = m_definitions.find(gameobject_id); type != m_definitions.end())
			{
				type->second.herb_id = herb.id;
			}
		}
		const std::int64_t herb_id = herb.id;
		m_herbs.insert_or_assign(herb_id, std::move(herb));
	}
#endif

} // namespace hb::server
