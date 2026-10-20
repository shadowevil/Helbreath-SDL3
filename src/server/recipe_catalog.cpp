#include "recipe_catalog.h"

#include "shared/game/profession.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <algorithm>
#include <limits>
#include <map>
#include <utility>

namespace hb::server
{

	namespace
	{
		// The wire carries a recipe item's quantity as u16 and its id as u32; recipe_inputs / recipe_outputs cap qty at 999.
		constexpr std::int64_t item_qty_wire_max = std::numeric_limits<std::uint16_t>::max();

		// Reads one recipe_inputs / recipe_outputs table into per-recipe lines.
		void read_items(hb::shared::db::database& world, const std::string& table,
		                std::map<std::int64_t, std::vector<recipe_item>>& into)
		{
			const hb::shared::db::row_set rows = world.select_rows(table, {"recipe_id", "item_id", "qty"}, {});
			if (world.last_failure().kind != hb::shared::db::failure_kind::none)
			{
				hb::log::error("recipes: {} could not be read - recipes using it are left out", table);
				return;
			}
			const hb::shared::db::column_index recipe_at = rows.column("recipe_id");
			const hb::shared::db::column_index item_at = rows.column("item_id");
			const hb::shared::db::column_index qty_at = rows.column("qty");
			for (const hb::shared::db::row_set::row_view row : rows)
			{
				const std::int64_t qty = row.int64(qty_at);
				const std::int64_t item_id = row.int64(item_at);
				if (qty < 1 || qty > item_qty_wire_max || item_id < 1 ||
				    item_id > std::numeric_limits<std::uint32_t>::max())
				{
					hb::log::error("recipes: {} line (recipe {}, item {}, qty {}) is outside the wire's ranges (left out)",
					               table, row.int64(recipe_at), item_id, qty);
					continue;
				}
				into[row.int64(recipe_at)].push_back(recipe_item{.item_id = item_id, .qty = static_cast<int>(qty)});
			}
		}
	} // namespace

	void recipe_catalog::load(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		m_recipes.clear();
		const hb::shared::db::row_set rows =
			world.select_rows("recipes",
		                      {"id", "internal_name", "profession_id", "required_skill", "station_type", "cook_ms",
		                       "skill_gain_percent"},
		                      {});
		if (world.last_failure().kind != hb::shared::db::failure_kind::none)
		{
			hb::log::error("recipes: the table could not be read (world migration 0116 required) - no recipes");
			return;
		}
		std::map<std::int64_t, std::vector<recipe_item>> inputs;
		std::map<std::int64_t, std::vector<recipe_item>> outputs;
		read_items(world, "recipe_inputs", inputs);
		read_items(world, "recipe_outputs", outputs);
		const hb::shared::db::column_index id_at = rows.column("id");
		const hb::shared::db::column_index name_at = rows.column("internal_name");
		const hb::shared::db::column_index profession_at = rows.column("profession_id");
		const hb::shared::db::column_index skill_at = rows.column("required_skill");
		const hb::shared::db::column_index station_at = rows.column("station_type");
		const hb::shared::db::column_index cook_at = rows.column("cook_ms");
		const hb::shared::db::column_index gain_at = rows.column("skill_gain_percent");
		for (const hb::shared::db::row_set::row_view row : rows)
		{
			recipe_definition recipe;
			recipe.id = row.int64(id_at);
			recipe.internal_name = std::string(row.text(name_at));
			recipe.profession_id = row.int64(profession_at);
			const std::int64_t required_skill = row.int64(skill_at);
			const std::int64_t station = row.int64(station_at);
			const std::int64_t cook_ms = row.int64(cook_at);
			const std::int64_t gain_percent = row.int64(gain_at);
			if (recipe.id < 1 || recipe.id > std::numeric_limits<std::uint32_t>::max() || recipe.profession_id < 1 ||
			    recipe.profession_id > std::numeric_limits<std::uint16_t>::max() ||
			    required_skill < game::profession_required_skill_min ||
			    required_skill > game::profession_required_skill_max || !game::is_valid_station_type(station) ||
			    cook_ms < game::recipe_cook_ms_min || cook_ms > game::recipe_cook_ms_max || gain_percent < 0 ||
			    gain_percent > game::recipe_skill_gain_percent_max)
			{
				hb::log::error("recipes: '{}' (id {}) is outside the wire's or the table's ranges (left out)",
				               recipe.internal_name, recipe.id);
				continue;
			}
			recipe.required_skill = static_cast<int>(required_skill);
			recipe.station = static_cast<game::station_type>(station);
			recipe.cook_ms = static_cast<int>(cook_ms);
			recipe.skill_gain_percent = static_cast<int>(gain_percent);
			recipe.inputs = inputs[recipe.id];
			recipe.outputs = outputs[recipe.id];
			if (recipe.inputs.empty() || recipe.outputs.empty())
			{
				hb::log::error("recipes: '{}' (id {}) has {} input line(s) and {} output line(s) - a recipe needs both "
				               "(left out)",
				               recipe.internal_name, recipe.id, recipe.inputs.size(), recipe.outputs.size());
				continue;
			}
			std::ranges::sort(recipe.inputs, {}, &recipe_item::item_id);
			std::ranges::sort(recipe.outputs, {}, &recipe_item::item_id);
			m_recipes.push_back(std::move(recipe));
		}
		std::ranges::sort(m_recipes, {}, &recipe_definition::id);
		hb::log::info("recipes: {} recipe(s) loaded", m_recipes.size());
	}

	const recipe_definition* recipe_catalog::find(std::int64_t recipe_id) const
	{
		const auto found = std::ranges::lower_bound(m_recipes, recipe_id, {}, &recipe_definition::id);
		return found != m_recipes.end() && found->id == recipe_id ? &*found : nullptr;
	}

#ifdef DEF_CLAUDE_TESTING
	void recipe_catalog::self_test_define(recipe_definition recipe)
	{
		std::erase_if(m_recipes, [&recipe](const recipe_definition& held) { return held.id == recipe.id; });
		m_recipes.push_back(std::move(recipe));
		std::ranges::sort(m_recipes, {}, &recipe_definition::id);
	}
#endif

} // namespace hb::server
