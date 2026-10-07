#include "item_service.h"

#include "named_columns.h"

#include "shared/game/item.h"
#include "shared/game/localization.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace hb::server
{

	bool item_service::load(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		m_definitions.clear();
		m_effects.clear();
		m_report = load_report{};

		// item + effect DEFINITIONS keyed by their own ids. Also index each by its internal NAME, since the
		// unified localization table is keyed by a namespaced name ('item.<name>' / 'effect.<name>'), not by id.
		std::unordered_map<std::string, int> item_by_name;
		const hb::shared::db::row_set items_rows = m_report.read(world, "items", {}, {});
		const named_columns items_columns(items_rows);
		for (const hb::shared::db::row_set::row_view row : items_rows)
		{
			item_definition def;
			def.id = static_cast<int>(items_columns.integer(row, "id"));
			def.item_name = items_columns.text(row, "item_name");
			def.display_id = static_cast<int>(items_columns.integer(row, "display_id"));
			def.equip_position = static_cast<int>(items_columns.integer(row, "equip_position"));
			def.material_type = static_cast<int>(items_columns.integer(row, "material_type"));
			def.item_type = static_cast<int>(items_columns.integer(row, "item_type"));
			def.item_sub_type = static_cast<int>(items_columns.integer(row, "item_sub_type"));
			def.is_equippable = items_columns.integer(row, "is_equippable") != 0;
			def.max_stack = static_cast<int>(items_columns.integer(row, "max_stack"));
			def.ammo_type = static_cast<int>(items_columns.integer(row, "ammo_type"));
			def.damage_min = static_cast<int>(items_columns.integer(row, "damage_min"));
			def.damage_max = static_cast<int>(items_columns.integer(row, "damage_max"));
			def.defense = static_cast<int>(items_columns.integer(row, "defense"));
			def.sex_restriction = static_cast<int>(items_columns.integer(row, "sex_restriction"));
			// RULE: only armor or clothing carries defense. A weapon/consumable/resource with a non-zero defense is a
			// mis-author - ignore it (zero it) and warn, so defense can never leak onto a non-defensive item.
			const bool defensive = def.item_type == static_cast<int>(game::item_type::armor) ||
			                       def.item_type == static_cast<int>(game::item_type::clothing);
			if (def.defense != 0 && !defensive)
			{
				m_report.fault("item '{}' (type {}) has defense {} but is not armor/clothing - ignored", def.item_name,
				             def.item_type, def.defense);
				def.defense = 0;
			}
			def.effect_id = static_cast<int>(items_columns.integer(row, "effect_id"));
			def.effect_value1 = static_cast<int>(items_columns.integer(row, "effect_value1"));
			def.effect_value2 = static_cast<int>(items_columns.integer(row, "effect_value2"));
			def.effect_type = static_cast<int>(items_columns.integer(row, "effect_type"));
			def.max_usage = static_cast<int>(items_columns.integer(row, "max_usage"));
			def.sell_price = static_cast<int>(items_columns.integer(row, "sell_price"));
			def.buy_price = static_cast<int>(items_columns.integer(row, "buy_price"));
			def.max_durability = std::max(0, static_cast<int>(items_columns.integer(row, "max_durability")));
			item_by_name.emplace(def.item_name, def.id);
			m_definitions.emplace(def.id, std::move(def));
		}

		std::unordered_map<std::string, int> effect_by_name;
		const hb::shared::db::row_set item_effects_rows = m_report.read(world, "item_effects", {}, {});
		const named_columns item_effects_columns(item_effects_rows);
		for (const hb::shared::db::row_set::row_view row : item_effects_rows)
		{
			effect_definition eff;
			eff.id = static_cast<int>(item_effects_columns.integer(row, "id"));
			eff.effect_name = item_effects_columns.text(row, "effect_name");
			eff.cooldown_ms = static_cast<int>(item_effects_columns.integer(row, "cooldown_ms"));
			effect_by_name.emplace(eff.effect_name, eff.id);
			m_effects.emplace(eff.id, std::move(eff));
		}

		// Routes 'item' + 'effect' rows from the unified localization table (shared/game/localization.h) to
		// their definitions by entity name; other identifiers are skipped.
		namespace loc = game::localization;
		std::size_t item_strings = 0;
		std::size_t effect_strings = 0;
		const hb::shared::db::row_set localization_rows = m_report.read(world, "localization", {}, {});
		const named_columns localization_columns(localization_rows);
		for (const hb::shared::db::row_set::row_view row : localization_rows)
		{
			const std::string key = localization_columns.text(row, "key");
			const std::size_t first = key.find('.');
			const std::size_t last = key.rfind('.');
			if (first == std::string::npos || last == first)
			{
				log::warning("localization: key '{}' is not '<identifier>.<entity>.<field>' (skipped)", key);
				continue;
			}
			const std::string_view identifier(key.c_str(), first);
			const std::string entity = key.substr(first + 1, last - first - 1);
			const std::string_view field(key.c_str() + last + 1, key.size() - last - 1);
			std::string locale = localization_columns.text(row, "locale");
			std::string text = localization_columns.text(row, "text");

			if (identifier == loc::ns_item)
			{
				const auto id = item_by_name.find(entity);
				if (id == item_by_name.end())
				{
					log::warning("localization: no item definition for '{}' (skipped)", key);
					continue;
				}
				item_definition& def = m_definitions.at(id->second);
				if (field == loc::field_name)
				{
					def.names.emplace(std::move(locale), std::move(text));
					++item_strings;
				}
				else if (field == loc::field_description)
				{
					def.descriptions.emplace(std::move(locale), std::move(text));
					++item_strings;
				}
			}
			else if (identifier == loc::ns_effect)
			{
				const auto id = effect_by_name.find(entity);
				if (id == effect_by_name.end())
				{
					log::warning("localization: no effect definition for '{}' (skipped)", key);
					continue;
				}
				// effects carry only a description template today; a stray field is simply ignored
				if (field == loc::field_description)
				{
					m_effects.at(id->second).descriptions.emplace(std::move(locale), std::move(text));
					++effect_strings;
				}
			}
			// other identifiers (archetype, map, ...) are authoring-only for the future cache; skip them here
		}

		const std::vector<unresolved_effect> unresolved = unresolved_effects(m_definitions, m_effects);
		for (const unresolved_effect& fault : unresolved)
		{
			m_report.fault("items: item '{}' (id {}) names effect_id {}, which is neither 0 (no effect) nor an "
			             "item_effects row - it has no cooldown and no description template",
			             m_definitions.at(fault.item_id).item_name, fault.item_id, fault.effect_id);
		}

		log::info("items: loaded {} definition(s), {} localized string(s); {} effect(s), {} effect string(s), {} "
		          "unresolved effect reference(s)",
		          m_definitions.size(), item_strings, m_effects.size(), effect_strings, unresolved.size());
		return true;
	}

	std::vector<unresolved_effect> item_service::unresolved_effects(
		const std::unordered_map<int, item_definition>& definitions,
		const std::unordered_map<int, effect_definition>& effects)
	{
		std::vector<unresolved_effect> faults;
		for (const auto& [item_id, definition] : definitions)
		{
			const bool no_effect = definition.effect_id == static_cast<int>(hb::shared::game::item_effect::none);
			if (!no_effect && !effects.contains(definition.effect_id))
			{
				faults.push_back(unresolved_effect{item_id, definition.effect_id});
			}
		}
		std::ranges::sort(faults, {}, &unresolved_effect::item_id);
		return faults;
	}

	const item_definition* item_service::definition_of(int item_id) const
	{
		const auto found = m_definitions.find(item_id);
		return found != m_definitions.end() ? &found->second : nullptr;
	}

	const effect_definition* item_service::effect_of(int effect_id) const
	{
		const auto found = m_effects.find(effect_id);
		return found != m_effects.end() ? &found->second : nullptr;
	}

#ifdef DEF_CLAUDE_TESTING
	bool item_service::self_test_unresolved_effects()
	{
		constexpr int known_effect = 1;
		constexpr int unknown_effect = 9;
		constexpr int negative_effect = -3;
		constexpr int first_item = 10;
		constexpr int second_item = 20;
		constexpr int third_item = 30;
		constexpr int fourth_item = 40;
		const auto item_with = [](int id, int effect_id)
		{
			item_definition definition;
			definition.id = id;
			definition.effect_id = effect_id;
			return definition;
		};
		std::unordered_map<int, item_definition> definitions;
		definitions.emplace(fourth_item, item_with(fourth_item, negative_effect));
		definitions.emplace(third_item, item_with(third_item, unknown_effect));
		definitions.emplace(second_item, item_with(second_item, known_effect));
		definitions.emplace(first_item, item_with(first_item, 0));
		std::unordered_map<int, effect_definition> effects;
		effects.emplace(known_effect, effect_definition{known_effect, "heal", 0, {}});

		const std::vector<unresolved_effect> faults = unresolved_effects(definitions, effects);
		hb::shared::util::self_test_checks check;
		check(faults.size() == 2, "item effect references: exactly the unknown and the negative id are reported");
		check(faults.size() == 2 && faults[0].item_id == third_item && faults[0].effect_id == unknown_effect &&
		          faults[1].item_id == fourth_item && faults[1].effect_id == negative_effect,
		      "item effect references: reported by ascending item id, with the id each names");
		check(unresolved_effects(definitions, {}).size() == 3,
		      "item effect references: with no effect rows every non-zero id is unresolved");
		return check.ok();
	}
#endif

} // namespace hb::server
