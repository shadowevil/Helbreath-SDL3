#pragma once

#include "service_util.h"

#include "shared/db/database.h"
#include "shared/game/gameobject.h"
#include "shared/game/profession.h"
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hb::server
{

	// One item line of a recipe: what a craft consumes or grants.
	struct recipe_item
	{
		std::int64_t item_id = 0; // hb_world items(id)
		int qty = 1;
	};

	// One hb_world recipes row with its inputs and outputs (HB-0661). Outputs are fixed: a craft succeeds or fails.
	struct recipe_definition
	{
		std::int64_t id = 0;
		std::string internal_name;
		std::int64_t profession_id = 0;
		int required_skill = 1;
		hb::shared::game::station_type station = hb::shared::game::station_type::cooking;
		// HB-0834: how a player comes to know it; anything but with_profession is PRIVATE (character_recipes).
		hb::shared::game::recipe_learn_mode learn_mode = hb::shared::game::recipe_learn_mode::with_profession;
		int cook_ms = 0;            // the wait per craft
		int skill_gain_percent = 0; // the share of a strike's gain weight a craft earns (server-only)
		std::vector<recipe_item> inputs;  // sorted by item_id
		std::vector<recipe_item> outputs; // sorted by item_id
	};

	// THE RECIPE CATALOG: hb_world recipes, recipe_inputs and recipe_outputs, loaded whole at boot. A recipe with no
	// input, no output, or a station or number outside the table's ranges is a fault, logged and left out; the
	// cross-table rule (required_skill within the profession's skill_max) is judged by drop_unresolved, since
	// MySQL has no cross-table CHECK.
	class recipe_catalog
	{
	public:
		void load(hb::shared::db::database& world);

		// nullptr when the id is not in the catalog.
		[[nodiscard]] const recipe_definition* find(std::int64_t recipe_id) const;
		[[nodiscard]] const std::vector<recipe_definition>& all() const
		{
			return m_recipes;
		}
		[[nodiscard]] std::size_t size() const
		{
			return m_recipes.size();
		}

		// HB-0834: the alchemy recipe whose input TYPE set equals `item_ids` (any order, counts ignored); the loader
		// keeps type sets unique, so at most one matches. nullptr for none or an empty set.
		[[nodiscard]] const recipe_definition* alchemy_by_types(std::vector<std::int64_t> item_ids) const;
		// HB-0834: the alchemy recipe whose input lines equal `lines` exactly (types AND quantities, any order).
		[[nodiscard]] const recipe_definition* alchemy_by_lines(std::vector<recipe_item> lines) const;

		// HB-0834, the B.2 loader rules: drops (logged as an error) every alchemy recipe with learn_mode
		// with_profession, no input or more than brew_slot_count_max, or other than one output line, every alchemy
		// recipe whose input type set repeats a lower id's, and every private (learn_mode 2-4) recipe that is not
		// alchemy. Returns how many were dropped.
		static std::size_t drop_invalid_alchemy(std::vector<recipe_definition>& recipes);

		// Drops (logged as an error) every recipe the rest of the world cannot honour: a required_skill above
		// skill_max_of(its profession_id) (which returns 0 for an unknown profession), or an input or output item that
		// item_exists refuses. MySQL has no cross-table CHECK, so this is the guard. Returns how many were dropped.
		template <typename skill_max_function, typename item_exists_function>
		std::size_t drop_unresolved(skill_max_function&& skill_max_of, item_exists_function&& item_exists)
		{
			const std::size_t before = m_recipes.size();
			std::erase_if(m_recipes,
			              [&skill_max_of, &item_exists](const recipe_definition& recipe)
			              {
				              const int skill_max = skill_max_of(recipe.profession_id);
				              if (skill_max <= 0 || recipe.required_skill > skill_max)
				              {
					              hb::log::error("recipes: '{}' (id {}) needs skill {} of profession {}, whose skill_max is "
					                             "{} (left out)",
					                             recipe.internal_name, recipe.id, recipe.required_skill,
					                             recipe.profession_id, skill_max);
					              return true;
				              }
				              const auto unknown_item = [&item_exists](const recipe_item& line)
				              { return !item_exists(line.item_id); };
				              if (std::ranges::any_of(recipe.inputs, unknown_item) ||
				                  std::ranges::any_of(recipe.outputs, unknown_item))
				              {
					              hb::log::error("recipes: '{}' (id {}) names an item the catalog lacks (left out)",
					                             recipe.internal_name, recipe.id);
					              return true;
				              }
				              return false;
			              });
			return before - m_recipes.size();
		}

#ifdef DEF_CLAUDE_TESTING
		// A synthetic recipe for the self-tests, which build a catalog without hb_world.
		void self_test_define(recipe_definition recipe);
		// Removes every recipe of `profession_id`, so a fixture's book holds only its own recipes.
		void self_test_forget_profession(std::int64_t profession_id);
#endif

	private:
		std::vector<recipe_definition> m_recipes; // sorted by id
	};

} // namespace hb::server
