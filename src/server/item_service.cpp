#include "item_service.h"

#include "named_columns.h"

#include "shared/game/item.h"
#include "shared/game/localization.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <optional>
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

		// item + effect DEFINITIONS keyed by their own ids. Items are indexed by internal NAME after the read, since the
		// unified localization table is keyed by a namespaced name ('item.<name>' / 'effect.<name>'), not by id.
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
			for (std::size_t slot = 0; slot < def.effect_ids.size(); ++slot)
			{
				def.effect_ids[slot] = static_cast<int>(items_columns.integer(row, effect_slot_columns[slot]));
			}
			def.max_usage = static_cast<int>(items_columns.integer(row, "max_usage"));
			def.sell_price = static_cast<int>(items_columns.integer(row, "sell_price"));
			def.buy_price = static_cast<int>(items_columns.integer(row, "buy_price"));
			def.max_durability = std::max(0, static_cast<int>(items_columns.integer(row, "max_durability")));
			m_definitions.emplace(def.id, std::move(def));
		}
		const items_by_name item_ids_by_name = index_by_name(m_definitions);

		const hb::shared::db::row_set item_effects_rows = m_report.read(world, "item_effects", {}, {});
		const named_columns item_effects_columns(item_effects_rows);
		for (const hb::shared::db::row_set::row_view row : item_effects_rows)
		{
			effect_definition eff;
			eff.id = static_cast<int>(item_effects_columns.integer(row, "id"));
			eff.effect_name = item_effects_columns.text(row, "effect_name");
			eff.kind = static_cast<int>(item_effects_columns.integer(row, "kind"));
			eff.trigger = static_cast<int>(item_effects_columns.integer(row, "trigger_type"));
			eff.value_min = static_cast<int>(item_effects_columns.integer(row, "value_min"));
			eff.value_max = static_cast<int>(item_effects_columns.integer(row, "value_max"));
			eff.cooldown_ms = static_cast<int>(item_effects_columns.integer(row, "cooldown_ms"));
			if (value_band_inverted(eff))
			{
				m_report.fault("items: effect '{}' (id {}) has value_max {} below value_min {} - read as the fixed {}",
				               eff.effect_name, eff.id, eff.value_max, eff.value_min, eff.value_min);
				eff.value_max = eff.value_min;
			}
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
				const std::size_t bound = bind_item_text(m_definitions, item_ids_by_name, entity, field, locale, text);
				if (bound == 0 && !item_ids_by_name.contains(entity))
				{
					log::warning("localization: no item definition for '{}' (skipped)", key);
					continue;
				}
				item_strings += bound > 0 ? 1 : 0; // one string, however many items share its name
			}
			else if (identifier == loc::ns_effect)
			{
				// Effect text is keyed by KIND (HB-0388), so it binds to every configured row of that kind.
				const std::optional<game::item_effect> kind = game::item_effect_of_key(entity);
				if (!kind.has_value())
				{
					log::warning("localization: no effect kind for '{}' (skipped)", key);
					continue;
				}
				// effects carry only a description template today; a stray field is simply ignored
				if (field == loc::field_description)
				{
					for (auto& [effect_id, effect] : m_effects)
					{
						if (effect.kind == static_cast<int>(*kind))
						{
							effect.descriptions.emplace(locale, text);
						}
					}
					++effect_strings;
				}
			}
			// other identifiers (archetype, map, ...) are authoring-only for the future cache; skip them here
		}

		const std::vector<unresolved_effect> unresolved = unresolved_effects(m_definitions, m_effects);
		for (const unresolved_effect& fault : unresolved)
		{
			m_report.fault("items: item '{}' (id {}) names effect {} in a slot, which is neither 0 (empty) nor an "
			             "item_effects row - the slot does nothing",
			             m_definitions.at(fault.item_id).item_name, fault.item_id, fault.effect_id);
		}

		log::info("items: loaded {} definition(s), {} localized string(s); {} effect(s), {} effect string(s), {} "
		          "unresolved effect reference(s)",
		          m_definitions.size(), item_strings, m_effects.size(), effect_strings, unresolved.size());
		return true;
	}

	bool item_service::value_band_inverted(const effect_definition& effect)
	{
		// summon_pet's two values are a pet id and a tier, not a band (ck_item_effects_value_range_or_pet).
		return effect.kind != static_cast<int>(hb::shared::game::item_effect::summon_pet) &&
		       effect.value_max < effect.value_min;
	}

	const effect_definition* item_service::effect_fired_on(const item_definition& item,
	                                                       hb::shared::game::effect_trigger trigger) const
	{
		for (const int effect_id : item.effect_ids)
		{
			const effect_definition* effect = effect_of(effect_id);
			if (effect != nullptr && effect->trigger == static_cast<int>(trigger) &&
			    effect->kind != static_cast<int>(hb::shared::game::item_effect::none))
			{
				return effect;
			}
		}
		return nullptr;
	}

	item_service::items_by_name item_service::index_by_name(const std::unordered_map<int, item_definition>& definitions)
	{
		items_by_name index;
		for (const auto& [item_id, definition] : definitions)
		{
			index[definition.item_name].push_back(item_id);
		}
		return index;
	}

	std::size_t item_service::bind_item_text(std::unordered_map<int, item_definition>& definitions,
	                                         const items_by_name& index, const std::string& item_name,
	                                         std::string_view field, const std::string& locale, const std::string& text)
	{
		namespace loc = hb::shared::game::localization;
		const auto ids = index.find(item_name);
		if (ids == index.end())
		{
			return 0;
		}
		// A family of items may share one name (HB-0388: the wands differ by stats, not text), so every one is bound.
		std::size_t bound = 0;
		for (const int item_id : ids->second)
		{
			item_definition& definition = definitions.at(item_id);
			if (field == loc::field_name)
			{
				definition.names.emplace(locale, text);
				++bound;
			}
			else if (field == loc::field_description)
			{
				definition.descriptions.emplace(locale, text);
				++bound;
			}
		}
		return bound;
	}

	std::vector<unresolved_effect> item_service::unresolved_effects(
		const std::unordered_map<int, item_definition>& definitions,
		const std::unordered_map<int, effect_definition>& effects)
	{
		std::vector<unresolved_effect> faults;
		for (const auto& [item_id, definition] : definitions)
		{
			for (const int effect_id : definition.effect_ids)
			{
				if (effect_id != hb::shared::game::no_item_effect && !effects.contains(effect_id))
				{
					faults.push_back(unresolved_effect{item_id, effect_id});
				}
			}
		}
		std::ranges::stable_sort(faults, {}, &unresolved_effect::item_id);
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
		constexpr std::size_t second_slot = 1;
		const auto item_with = [](int id, int effect_id)
		{
			item_definition definition;
			definition.id = id;
			definition.effect_ids.front() = effect_id;
			return definition;
		};
		std::unordered_map<int, item_definition> definitions;
		definitions.emplace(fourth_item, item_with(fourth_item, negative_effect));
		definitions.emplace(third_item, item_with(third_item, unknown_effect));
		definitions.emplace(second_item, item_with(second_item, known_effect));
		definitions.emplace(first_item, item_with(first_item, 0));
		std::unordered_map<int, effect_definition> effects;
		effect_definition heal_row;
		heal_row.id = known_effect;
		heal_row.effect_name = "small_heal";
		effects.emplace(known_effect, heal_row);

		const std::vector<unresolved_effect> faults = unresolved_effects(definitions, effects);
		hb::shared::util::self_test_checks check;
		// HB-0388: every slot is checked, not only the first.
		std::unordered_map<int, item_definition> second_slot_fault = definitions;
		second_slot_fault.at(second_item).effect_ids[second_slot] = unknown_effect;
		const std::vector<unresolved_effect> slot_faults = unresolved_effects(second_slot_fault, effects);
		check(slot_faults.size() == 3 && slot_faults.front().item_id == second_item &&
		          slot_faults.front().effect_id == unknown_effect,
		      "item effect references: an unknown row in slot 2 is reported beside a known slot 1");
		check(faults.size() == 2, "item effect references: exactly the unknown and the negative id are reported");
		check(faults.size() == 2 && faults[0].item_id == third_item && faults[0].effect_id == unknown_effect &&
		          faults[1].item_id == fourth_item && faults[1].effect_id == negative_effect,
		      "item effect references: reported by ascending item id, with the id each names");
		check(unresolved_effects(definitions, {}).size() == 3,
		      "item effect references: with no effect rows every non-zero id is unresolved");
		return check.ok();
	}

	bool item_service::self_test_shared_name_text()
	{
		namespace loc = hb::shared::game::localization;
		constexpr int first_wand = 19;
		constexpr int second_wand = 20;
		constexpr int other_item = 31;
		const std::string family_name = "magic_wand";
		const std::string locale = "en";
		const std::string name_text = "Magic Wand";
		const std::string description_text = "A wand.";
		const auto item_named = [](int id, const std::string& name)
		{
			item_definition definition;
			definition.id = id;
			definition.item_name = name;
			return definition;
		};
		std::unordered_map<int, item_definition> definitions;
		definitions.emplace(first_wand, item_named(first_wand, family_name));
		definitions.emplace(second_wand, item_named(second_wand, family_name));
		definitions.emplace(other_item, item_named(other_item, "dagger"));
		const items_by_name index = index_by_name(definitions);

		hb::shared::util::self_test_checks check;
		check(bind_item_text(definitions, index, family_name, loc::field_name, locale, name_text) == 2 &&
		          bind_item_text(definitions, index, family_name, loc::field_description, locale, description_text) == 2,
		      "item text: a name shared by two items binds to both");
		const item_definition& first = definitions.at(first_wand);
		const item_definition& second = definitions.at(second_wand);
		check(first.names.contains(locale) && second.names.contains(locale) &&
		          first.names.at(locale) == name_text && second.names.at(locale) == name_text &&
		          second.descriptions.contains(locale) && second.descriptions.at(locale) == description_text,
		      "item text: both items sharing the name carry its name and description, not only the first id");
		check(definitions.at(other_item).names.empty(), "item text: an item with another name is untouched");
		check(bind_item_text(definitions, index, "no_such_item", loc::field_name, locale, name_text) == 0,
		      "item text: an unknown name binds nothing");
		return check.ok();
	}

	bool item_service::self_test_effect_slots()
	{
		namespace game = hb::shared::game;
		constexpr int wand_id = 1;
		constexpr int potion_id = 2;
		constexpr int bare_id = 3;
		constexpr int mana_save_row = 11;
		constexpr int heal_row = 12;
		constexpr int inert_row = 13;
		constexpr int missing_row = 99;
		constexpr std::size_t third_slot = 2;
		constexpr std::size_t fourth_slot = 3;
		const auto row = [](int id, game::item_effect kind, game::effect_trigger trigger)
		{
			effect_definition effect;
			effect.id = id;
			effect.kind = static_cast<int>(kind);
			effect.trigger = static_cast<int>(trigger);
			return effect;
		};
		item_service catalog;
		catalog.self_test_define_effect(row(mana_save_row, game::item_effect::mana_save, game::effect_trigger::on_cast));
		catalog.self_test_define_effect(row(heal_row, game::item_effect::heal, game::effect_trigger::on_item_use));
		catalog.self_test_define_effect(row(inert_row, game::item_effect::none, game::effect_trigger::on_item_use));
		item_definition wand;
		wand.id = wand_id;
		wand.effect_ids.front() = mana_save_row;
		item_definition potion;
		potion.id = potion_id;
		potion.effect_ids = {missing_row, inert_row, heal_row, game::no_item_effect};
		item_definition bare;
		bare.id = bare_id;

		hb::shared::util::self_test_checks check;
		const effect_definition* use = catalog.effect_fired_on(potion, game::effect_trigger::on_item_use);
		check(use != nullptr && use->id == heal_row && potion.effect_ids[third_slot] == heal_row,
		      "item effect slots: the use effect is the first slot firing on_item_use that does something - a missing "
		      "and an inert row before it are passed over");
		check(catalog.effect_fired_on(wand, game::effect_trigger::on_item_use) == nullptr &&
		          catalog.effect_fired_on(wand, game::effect_trigger::on_cast) != nullptr,
		      "item effect slots: a wand's on_cast row is no use effect, and is found as on_cast");
		check(catalog.effect_fired_on(bare, game::effect_trigger::on_item_use) == nullptr &&
		          potion.effect_ids[fourth_slot] == game::no_item_effect,
		      "item effect slots: an item with every slot empty fires nothing");
		return check.ok();
	}

	void item_service::self_test_define(item_definition definition)
	{
		const int id = definition.id;
		m_definitions.insert_or_assign(id, std::move(definition));
	}

	void item_service::self_test_define_effect(effect_definition effect)
	{
		const int id = effect.id;
		m_effects.insert_or_assign(id, std::move(effect));
	}
#endif

} // namespace hb::server
