#include "item_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/item.h"
#include "shared/game/localization.h"
#include "shared/util/log.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace hb::server
{

	namespace
	{

		// The SQLite-storage-class-tolerant column readers now live in shared/db so every server service shares one
		// copy (this file and creature_service.cpp used to declare them independently).
		using hb::shared::db::cell_int;
		using hb::shared::db::cell_text;

	} // namespace

	bool item_service::load(hb::shared::db::database& world)
	{
		namespace game = hb::shared::game;
		m_definitions.clear();
		m_effects.clear();

		// item + effect DEFINITIONS keyed by their own ids. Also index each by its internal NAME, since the
		// unified localization table is keyed by a namespaced name ('item.<name>' / 'effect.<name>'), not by id.
		std::unordered_map<std::string, int> item_by_name;
		for (const hb::shared::db::row& row : world.select("items", {}, {}))
		{
			item_definition def;
			def.id = static_cast<int>(cell_int(row, "id"));
			def.item_name = cell_text(row, "item_name");
			def.display_id = static_cast<int>(cell_int(row, "display_id"));
			def.equip_position = static_cast<int>(cell_int(row, "equip_position"));
			def.material_type = static_cast<int>(cell_int(row, "material_type"));
			def.item_type = static_cast<int>(cell_int(row, "item_type"));
			def.item_sub_type = static_cast<int>(cell_int(row, "item_sub_type"));
			def.is_equippable = cell_int(row, "is_equippable") != 0;
			def.max_stack = static_cast<int>(cell_int(row, "max_stack"));
			def.damage_min = static_cast<int>(cell_int(row, "damage_min"));
			def.damage_max = static_cast<int>(cell_int(row, "damage_max"));
			def.defense = static_cast<int>(cell_int(row, "defense"));
			def.sex_restriction = static_cast<int>(cell_int(row, "sex_restriction"));
			// RULE: only armor or clothing carries defense. A weapon/consumable/resource with a non-zero defense is a
			// mis-author - ignore it (zero it) and warn, so defense can never leak onto a non-defensive item.
			const bool defensive = def.item_type == static_cast<int>(game::item_type::armor) ||
			                       def.item_type == static_cast<int>(game::item_type::clothing);
			if (def.defense != 0 && !defensive)
			{
				log::warning("item '{}' (type {}) has defense {} but is not armor/clothing - ignored", def.item_name,
				             def.item_type, def.defense);
				def.defense = 0;
			}
			def.effect_id = static_cast<int>(cell_int(row, "effect_id"));
			def.effect_value1 = static_cast<int>(cell_int(row, "effect_value1"));
			def.effect_value2 = static_cast<int>(cell_int(row, "effect_value2"));
			def.effect_type = static_cast<int>(cell_int(row, "effect_type"));
			def.max_usage = static_cast<int>(cell_int(row, "max_usage"));
			def.sell_price = static_cast<int>(cell_int(row, "sell_price"));
			def.buy_price = static_cast<int>(cell_int(row, "buy_price"));
			def.max_durability = std::max(0, static_cast<int>(cell_int(row, "max_durability")));
			item_by_name.emplace(def.item_name, def.id);
			m_definitions.emplace(def.id, std::move(def));
		}

		std::unordered_map<std::string, int> effect_by_name;
		for (const hb::shared::db::row& row : world.select("item_effects", {}, {}))
		{
			effect_definition eff;
			eff.id = static_cast<int>(cell_int(row, "id"));
			eff.effect_name = cell_text(row, "effect_name");
			eff.cooldown_ms = static_cast<int>(cell_int(row, "cooldown_ms"));
			effect_by_name.emplace(eff.effect_name, eff.id);
			m_effects.emplace(eff.id, std::move(eff));
		}

		// attach the localized text from the UNIFIED localization table. Every row is keyed
		// '<identifier>.<entity>.<field>' (see shared/game/localization.h); route 'item' + 'effect' rows to their
		// definitions by the entity (internal) name and skip any other identifier ('archetype', 'map', ... -
		// authored here for the future cache, not this loader's concern). Internal names have no dots, so the key
		// splits at its first + last dot.
		namespace loc = game::localization;
		std::size_t item_strings = 0;
		std::size_t effect_strings = 0;
		for (const hb::shared::db::row& row : world.select("localization", {}, {}))
		{
			const std::string key = cell_text(row, "key");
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
			std::string locale = cell_text(row, "locale");
			std::string text = cell_text(row, "text");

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

		log::info("items: loaded {} definition(s), {} localized string(s); {} effect(s), {} effect string(s)",
		          m_definitions.size(), item_strings, m_effects.size(), effect_strings);
		return true;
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

} // namespace hb::server
