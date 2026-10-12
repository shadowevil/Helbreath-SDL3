#include "gameobject_catalog.h"

#include "shared/db/cell_readers.h"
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
		m_report = load_report{};

		// The types first: every rule, dialog and footprint row is attached to one.
		load_types(world);
		load_use_rules(world);
		load_dialogs(world);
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
		const hb::shared::db::row_set rows = m_report.read(world, "gameobjects", {"id", "display_id", "category"}, {});
		const hb::shared::db::column_index id_at = rows.column("id");
		const hb::shared::db::column_index display_id_at = rows.column("display_id");
		const hb::shared::db::column_index category_at = rows.column("category");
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
			if (!definition.footprint.empty())
			{
				rows.push_back({.gameobject_id = static_cast<std::uint32_t>(gameobject_id),
				                .tiles = definition.footprint});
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
			row.action = static_cast<std::uint8_t>(hb::shared::game::gameobject_action::dialog);
			row.action_kind = static_cast<std::uint8_t>(*definition.dialog);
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
#endif

} // namespace hb::server
