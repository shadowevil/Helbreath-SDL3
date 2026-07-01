#include "item_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/item.h"
#include "shared/util/log.h"

#include <string>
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
	m_definitions.clear();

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
		def.effect_id = static_cast<int>(cell_int(row, "effect_id"));
		def.effect_value1 = static_cast<int>(cell_int(row, "effect_value1"));
		def.effect_value2 = static_cast<int>(cell_int(row, "effect_value2"));
		def.effect_type = static_cast<int>(cell_int(row, "effect_type"));
		def.max_usage = static_cast<int>(cell_int(row, "max_usage"));
		m_definitions.emplace(def.id, std::move(def));
	}

	// attach the localized text: one row per (item, field, locale). field 0 = name, 1 = description
	// (item_text_field). A row whose item_id has no definition, or whose field code is unknown, is skipped.
	std::size_t localized_rows = 0;
	for (const hb::shared::db::row& row : world.select("item_localization", {}, {}))
	{
		const int item_id = static_cast<int>(cell_int(row, "item_id"));
		const auto found = m_definitions.find(item_id);
		if (found == m_definitions.end())
		{
			log::warning("item_localization: no item definition for item_id {} (skipped)", item_id);
			continue;
		}
		const auto field = static_cast<hb::shared::game::item_text_field>(cell_int(row, "field"));
		std::string locale = cell_text(row, "locale");
		std::string text = cell_text(row, "text");
		switch (field)
		{
		case hb::shared::game::item_text_field::name:
			found->second.names.emplace(std::move(locale), std::move(text));
			break;
		case hb::shared::game::item_text_field::description:
			found->second.descriptions.emplace(std::move(locale), std::move(text));
			break;
		default:
			log::warning("item_localization: item {} has unknown text field {} (skipped)", item_id,
			             static_cast<int>(field));
			continue;
		}
		++localized_rows;
	}

	// the use-effect catalog (item_effects): one row per distinct effect, keyed by its stable id.
	m_effects.clear();
	for (const hb::shared::db::row& row : world.select("item_effects", {}, {}))
	{
		effect_definition eff;
		eff.id = static_cast<int>(cell_int(row, "id"));
		eff.effect_name = cell_text(row, "effect_name");
		eff.cooldown_ms = static_cast<int>(cell_int(row, "cooldown_ms"));
		m_effects.emplace(eff.id, std::move(eff));
	}

	// attach the localized effect templates: one row per (effect, field, locale). field 0 = description
	// (effect_text_field), the template with {v1}/{v2} keys. Skipped if the effect_id has no definition.
	std::size_t effect_localized_rows = 0;
	for (const hb::shared::db::row& row : world.select("effect_localization", {}, {}))
	{
		const int effect_id = static_cast<int>(cell_int(row, "effect_id"));
		const auto found = m_effects.find(effect_id);
		if (found == m_effects.end())
		{
			log::warning("effect_localization: no effect definition for effect_id {} (skipped)", effect_id);
			continue;
		}
		const auto field = static_cast<hb::shared::game::effect_text_field>(cell_int(row, "field"));
		std::string locale = cell_text(row, "locale");
		std::string text = cell_text(row, "text");
		switch (field)
		{
		case hb::shared::game::effect_text_field::description:
			found->second.descriptions.emplace(std::move(locale), std::move(text));
			break;
		default:
			log::warning("effect_localization: effect {} has unknown text field {} (skipped)", effect_id,
			             static_cast<int>(field));
			continue;
		}
		++effect_localized_rows;
	}

	log::info("items: loaded {} definition(s), {} localized string(s); {} effect(s), {} effect string(s)",
	          m_definitions.size(), localized_rows, m_effects.size(), effect_localized_rows);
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
