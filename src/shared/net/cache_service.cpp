#include "shared/net/cache_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/damage.h"
#include "shared/game/item.h"
#include "shared/game/spell.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::shared::net
{

namespace
{

using hb::shared::db::cell_int;
using hb::shared::db::cell_text;

// resource ids >= 10 are the per-locale localization slices (structure resources are 1..9); mirrors the
// numbering in the cache_resource enum (protocol.h).
[[nodiscard]] constexpr bool is_localized(cache_resource resource)
{
	return static_cast<std::uint16_t>(resource) >= 10;
}

// the localization key NAMESPACE a loc_* resource serves (the '<identifier>' segment of its keys). Mirrors
// the namespaces authored in the unified localization table (shared/game/localization.h). Empty for a
// non-localized resource.
[[nodiscard]] std::string_view namespace_of(cache_resource resource)
{
	switch (resource)
	{
	case cache_resource::loc_archetype: return "archetype";
	case cache_resource::loc_item: return "item";
	case cache_resource::loc_effect: return "effect";
	case cache_resource::loc_map: return "map";
	case cache_resource::loc_creature: return "creature";
	case cache_resource::loc_dialogue: return "dialogue";
	case cache_resource::loc_spell: return "spell";
	case cache_resource::loc_status: return "status_effect";
	case cache_resource::archetype_presets:
	default: return {};
	}
}

// all localization rows for one namespace + locale, sorted by key so the serialized bytes (and thus the
// hash) are stable across runs and machines. The structured DB layer has no LIKE, so this reads the locale's
// rows and filters by the '<namespace>.' prefix in C++ (the table is a few hundred rows).
[[nodiscard]] std::vector<localization_row> load_localization_rows(hb::shared::db::database& world,
                                                                  std::string_view name_space,
                                                                  const std::string& locale)
{
	std::vector<localization_row> rows;
	const std::string prefix = std::string(name_space) + ".";
	for (const hb::shared::db::row& record :
	     world.select("localization", {"key", "text"}, {{"locale", locale}}))
	{
		std::string key = cell_text(record, "key");
		if (key.size() < prefix.size() || key.compare(0, prefix.size(), prefix) != 0)
		{
			continue;
		}
		localization_row row;
		row.key = std::move(key);
		row.text = cell_text(record, "text");
		rows.push_back(std::move(row));
	}
	std::sort(rows.begin(), rows.end(),
	          [](const localization_row& a, const localization_row& b) { return a.key < b.key; });
	return rows;
}

// the creation archetype presets (code + seven stats), validated against the creation rules and sorted by
// name for a stable hash. This is the former login-server loader, moved here so the presets now travel the
// cache instead of a bespoke login-response field. A malformed row is logged + skipped so a bad edit cannot
// ship a broken preset; the name rides raw (localization is the loc_archetype resource's job).
[[nodiscard]] std::vector<archetype_preset> load_archetype_presets(hb::shared::db::database& world)
{
	constexpr int base = character_stat_base;
	constexpr int span_points = character_creation_points;
	static constexpr std::array<const char*, character_stat_count> stat_cols = {
		"strength", "vitality", "dexterity", "intelligence", "magic", "spirit", "agility"};

	std::vector<std::string> columns = {"code"};
	for (const char* col : stat_cols)
	{
		columns.emplace_back(col);
	}

	std::vector<archetype_preset> presets;
	for (const hb::shared::db::row& record : world.select("archetype_presets", columns, {}))
	{
		archetype_preset preset;
		preset.name = cell_text(record, "code");

		int sum = 0;
		bool valid = !preset.name.empty();
		for (std::size_t i = 0; i < character_stat_count; ++i)
		{
			const int value = static_cast<int>(cell_int(record, stat_cols[i]));
			if (value < base || value > base + span_points)
			{
				valid = false;
			}
			preset.stats[i] = static_cast<std::uint16_t>(value);
			sum += value;
		}
		if (!valid || sum != character_stat_creation_sum)
		{
			log::warning("cache: archetype preset '{}' invalid (stat sum {} != {}) - skipped", preset.name,
			             sum, character_stat_creation_sum);
			continue;
		}
		presets.push_back(std::move(preset));
	}
	// sort by name BEFORE applying the cap, so the surviving subset (and thus the hash) is deterministic no
	// matter what order SQLite scanned the rows in - a truncate-before-sort would pick a scan-order-dependent
	// subset and hash differently across runs/machines for identical data.
	std::sort(presets.begin(), presets.end(),
	          [](const archetype_preset& a, const archetype_preset& b) { return a.name < b.name; });
	if (presets.size() > max_archetype_presets)
	{
		presets.resize(max_archetype_presets);
	}
	return presets;
}

// the item DEFINITIONS the client cache carries (display + enum codes + effect), with each item's effect
// internal name baked in from item_effects so the client resolves the effect line without a second table.
// Sorted by id for a stable hash. Server-authority columns (max_usage, is_equippable) are not projected.
[[nodiscard]] std::vector<item_cache_row> load_items(hb::shared::db::database& world)
{
	std::unordered_map<int, std::string> effect_names; // item_effects.id -> effect_name
	for (const hb::shared::db::row& record : world.select("item_effects", {"id", "effect_name"}, {}))
	{
		effect_names.emplace(static_cast<int>(cell_int(record, "id")), cell_text(record, "effect_name"));
	}

	std::vector<item_cache_row> rows;
	for (const hb::shared::db::row& record : world.select("items", {}, {}))
	{
		item_cache_row row;
		row.id = static_cast<std::uint16_t>(cell_int(record, "id"));
		row.item_name = cell_text(record, "item_name");
		row.display_id = static_cast<std::uint16_t>(cell_int(record, "display_id"));
		row.equip_position = static_cast<std::uint16_t>(cell_int(record, "equip_position"));
		row.material_type = static_cast<std::uint16_t>(cell_int(record, "material_type"));
		row.item_type = static_cast<std::uint16_t>(cell_int(record, "item_type"));
		row.item_sub_type = static_cast<std::uint16_t>(cell_int(record, "item_sub_type"));
		row.effect_id = static_cast<std::uint16_t>(cell_int(record, "effect_id"));
		row.effect_type = static_cast<std::uint16_t>(cell_int(record, "effect_type"));
		row.effect_value1 = static_cast<std::int32_t>(cell_int(record, "effect_value1"));
		row.effect_value2 = static_cast<std::int32_t>(cell_int(record, "effect_value2"));
		row.max_stack = static_cast<std::int16_t>(cell_int(record, "max_stack"));
		row.damage_min = static_cast<std::uint16_t>(cell_int(record, "damage_min"));
		row.damage_max = static_cast<std::uint16_t>(cell_int(record, "damage_max"));
		row.defense = static_cast<std::uint16_t>(cell_int(record, "defense"));
		row.sex_restriction = static_cast<std::uint8_t>(cell_int(record, "sex_restriction"));
		row.sell_price = static_cast<std::int32_t>(cell_int(record, "sell_price"));
		row.buy_price = static_cast<std::int32_t>(cell_int(record, "buy_price"));
		row.max_durability = static_cast<std::uint16_t>(std::max<std::int64_t>(0, cell_int(record, "max_durability")));
		// RULE (mirrors item_service): only armor or clothing carries defense; zero it on any other type so the
		// client never shows / sums defense on a non-defensive item.
		if (row.item_type != static_cast<std::uint16_t>(hb::shared::game::item_type::armor) &&
		    row.item_type != static_cast<std::uint16_t>(hb::shared::game::item_type::clothing))
		{
			row.defense = 0;
		}
		const auto eff = effect_names.find(static_cast<int>(row.effect_id));
		if (eff != effect_names.end())
		{
			row.effect_name = eff->second;
		}
		rows.push_back(std::move(row));
	}
	std::sort(rows.begin(), rows.end(),
	          [](const item_cache_row& a, const item_cache_row& b) { return a.id < b.id; });
	return rows;
}

// the creature TEMPLATES the client cache carries (template id -> art display_id + internal name). Sorted by
// id for a stable hash. Gameplay stats (hp/damage/aggro/...) are server-only and not projected.
[[nodiscard]] std::vector<creature_cache_row> load_creatures(hb::shared::db::database& world)
{
	std::vector<creature_cache_row> rows;
	for (const hb::shared::db::row& record :
	     world.select("creatures", {"id", "display_id", "internal_name"}, {}))
	{
		creature_cache_row row;
		row.id = static_cast<std::uint16_t>(cell_int(record, "id"));
		row.display_id = static_cast<std::uint16_t>(cell_int(record, "display_id"));
		row.internal_name = cell_text(record, "internal_name");
		rows.push_back(std::move(row));
	}
	std::sort(rows.begin(), rows.end(),
	          [](const creature_cache_row& a, const creature_cache_row& b) { return a.id < b.id; });
	return rows;
}

// the NPC dialogue structure the client cache carries (offerings + greetings + talk nodes + choices, one
// consistent snapshot). Every list is sorted by id so the blob bytes - and thus the hash - are stable
// across runs and machines. Display text is NOT here (it is the loc_dialogue slice); internal_name rides
// so the client can build the 'dialogue.*' localization keys.
[[nodiscard]] npc_dialogue_cache load_npc_dialogue(hb::shared::db::database& world)
{
	npc_dialogue_cache data;
	for (const hb::shared::db::row& record :
	     world.select("npc_offerings", {"id", "creature_id", "kind", "ref_id", "sort_order"}, {}))
	{
		npc_offering_row row;
		row.id = static_cast<std::uint32_t>(cell_int(record, "id"));
		row.creature_id = static_cast<std::uint16_t>(cell_int(record, "creature_id"));
		row.kind = static_cast<std::uint8_t>(cell_int(record, "kind"));
		row.ref_id = static_cast<std::uint32_t>(cell_int(record, "ref_id")); // NULL reads as 0 = none
		row.sort_order = static_cast<std::uint16_t>(cell_int(record, "sort_order"));
		data.offerings.push_back(row);
	}
	for (const hb::shared::db::row& record :
	     world.select("npc_greetings", {"id", "creature_id", "internal_name"}, {}))
	{
		npc_greeting_row row;
		row.id = static_cast<std::uint32_t>(cell_int(record, "id"));
		row.creature_id = static_cast<std::uint16_t>(cell_int(record, "creature_id"));
		row.internal_name = cell_text(record, "internal_name");
		data.greetings.push_back(std::move(row));
	}
	for (const hb::shared::db::row& record : world.select("npc_talk_nodes", {"id", "internal_name"}, {}))
	{
		npc_talk_node_row row;
		row.id = static_cast<std::uint32_t>(cell_int(record, "id"));
		row.internal_name = cell_text(record, "internal_name");
		data.nodes.push_back(std::move(row));
	}
	for (const hb::shared::db::row& record : world.select(
	         "npc_talk_choices", {"id", "node_id", "internal_name", "action", "next_node_id", "sort_order"}, {}))
	{
		npc_talk_choice_row row;
		row.id = static_cast<std::uint32_t>(cell_int(record, "id"));
		row.node_id = static_cast<std::uint32_t>(cell_int(record, "node_id"));
		row.internal_name = cell_text(record, "internal_name");
		row.action = static_cast<std::uint8_t>(cell_int(record, "action"));
		row.next_node_id = static_cast<std::uint32_t>(cell_int(record, "next_node_id")); // NULL reads as 0
		row.sort_order = static_cast<std::uint16_t>(cell_int(record, "sort_order"));
		data.choices.push_back(std::move(row));
	}
	std::sort(data.offerings.begin(), data.offerings.end(),
	          [](const npc_offering_row& a, const npc_offering_row& b) { return a.id < b.id; });
	std::sort(data.greetings.begin(), data.greetings.end(),
	          [](const npc_greeting_row& a, const npc_greeting_row& b) { return a.id < b.id; });
	std::sort(data.nodes.begin(), data.nodes.end(),
	          [](const npc_talk_node_row& a, const npc_talk_node_row& b) { return a.id < b.id; });
	std::sort(data.choices.begin(), data.choices.end(),
	          [](const npc_talk_choice_row& a, const npc_talk_choice_row& b) { return a.id < b.id; });
	return data;
}

// the SPELL definitions the client cache carries (design/plans/spells.md 4.32). Two things happen here
// that do not happen for any other resource, and both are the point:
//
//   1. The three TOOLTIP numbers are RESOLVED from the spell's outcome set at cache-build time - the
//      first `damage` outcome's magnitude range plus its bonus, and the first `apply_status` outcome's
//      duration. The client then shows what a player must see without ever holding an outcome row, so
//      splash magnitudes, caster-stat scaling and the permission columns never reach it.
//   2. area_x_tiles / area_y_tiles are projected because they are the CLIENT'S ground preview.
//      spell_outcomes.radius - what the resolver actually reads - is deliberately NOT projected. Both
//      carry a 3 for Blizzard and they are NOT the same number.
//
// Sorted by id for a stable hash.
[[nodiscard]] std::vector<spell_cache_row> load_spells(hb::shared::db::database& world)
{
	namespace game = hb::shared::game;

	// outcome_set_id -> the tooltip numbers its entries imply. Walked once, in ordinal order, so "first"
	// means the same thing here as it does to a reader of the table.
	struct tooltip_numbers
	{
		std::int32_t damage_min = 0;
		std::int32_t damage_max = 0;
		std::int32_t status_ms = 0;
		bool has_damage = false;
		bool has_status = false;
	};
	std::map<int, std::vector<hb::shared::db::row>> by_set;
	for (const hb::shared::db::row& record :
	     world.select("spell_outcomes", {"set_id", "ordinal", "kind", "magnitude_min", "magnitude_max",
	                                     "magnitude_bonus", "duration_ms"},
	                  {}))
	{
		by_set[static_cast<int>(cell_int(record, "set_id"))].push_back(record);
	}
	std::unordered_map<int, tooltip_numbers> tooltips;
	for (auto& [set_id, records] : by_set)
	{
		std::sort(records.begin(), records.end(),
		          [](const hb::shared::db::row& a, const hb::shared::db::row& b)
		          { return cell_int(a, "ordinal") < cell_int(b, "ordinal"); });
		tooltip_numbers numbers;
		for (const hb::shared::db::row& record : records)
		{
			const auto kind = static_cast<game::outcome_kind>(cell_int(record, "kind"));
			if (kind == game::outcome_kind::damage && !numbers.has_damage)
			{
				const auto bonus = static_cast<std::int32_t>(cell_int(record, "magnitude_bonus"));
				numbers.damage_min = static_cast<std::int32_t>(cell_int(record, "magnitude_min")) + bonus;
				numbers.damage_max = static_cast<std::int32_t>(cell_int(record, "magnitude_max")) + bonus;
				numbers.has_damage = true;
			}
			else if (kind == game::outcome_kind::apply_status && !numbers.has_status)
			{
				numbers.status_ms = static_cast<std::int32_t>(cell_int(record, "duration_ms"));
				numbers.has_status = true;
			}
		}
		tooltips.emplace(set_id, numbers);
	}

	std::vector<spell_cache_row> rows;
	for (const hb::shared::db::row& record : world.select("spells", {}, {}))
	{
		spell_cache_row row;
		row.id = static_cast<std::uint16_t>(cell_int(record, "id"));
		row.spell_name = cell_text(record, "spell_name");
		row.display_id = cell_text(record, "display_id");
		row.behaviour = static_cast<std::uint16_t>(cell_int(record, "behaviour"));
		row.target_kind = static_cast<std::uint16_t>(cell_int(record, "target_kind"));
		row.area_shape = static_cast<std::uint16_t>(cell_int(record, "area_shape"));
		row.element = static_cast<std::uint16_t>(cell_int(record, "element"));
		row.category = static_cast<std::uint16_t>(cell_int(record, "category"));
		row.required_int = static_cast<std::uint16_t>(cell_int(record, "required_int"));
		row.required_level = static_cast<std::uint16_t>(cell_int(record, "required_level"));
		// THE THIRD GATE. spell_service.cpp reads this same column at the cast gate; until it was projected
		// the book had two of the three requirements and drew a spirit-gated spell as castable, which the
		// gate then refused. Projected for the same reason required_int is - so the row can grey itself and
		// say why - and enforced in exactly one place, which is still the server.
		row.required_spirit = static_cast<std::uint16_t>(cell_int(record, "required_spirit"));
		row.mana_cost = static_cast<std::int32_t>(cell_int(record, "mana_cost"));
		row.learn_cost = static_cast<std::int32_t>(cell_int(record, "learn_cost"));
		row.circle = static_cast<std::uint16_t>(cell_int(record, "circle"));
		row.cast_ms = static_cast<std::uint16_t>(cell_int(record, "cast_ms"));
		row.cooldown_ms = static_cast<std::uint16_t>(cell_int(record, "cooldown_ms"));
		// THE CAST-RANGE FLOOR, the client's half of it. The cast GATE floors the same column with the same
		// constant in server/spell_service.cpp; both must, or the book and ground preview promise a range
		// the gate does not honour (or the reverse).
		row.cast_range_tiles = static_cast<std::uint16_t>(
			std::max(static_cast<int>(cell_int(record, "cast_range_tiles")),
			         hb::shared::game::spell_view_range_tiles));
		// THE VISIBLE FOOTPRINT, projected whole so the client can DERIVE its visual from the damage
		// data instead of authoring a size of its own (spells.md 4.33). The line geometry has to travel
		// or a corridor cannot be derived at all - area_x/area_y alone describe only the impact.
		row.area_x_tiles = static_cast<std::uint16_t>(cell_int(record, "area_x_tiles"));
		row.area_y_tiles = static_cast<std::uint16_t>(cell_int(record, "area_y_tiles"));
		row.line_start_tiles = static_cast<std::uint16_t>(cell_int(record, "line_start_tiles"));
		row.line_length_tiles = static_cast<std::uint16_t>(cell_int(record, "line_length_tiles"));
		row.line_width_tiles = static_cast<std::uint16_t>(cell_int(record, "line_width_tiles"));
		row.tick_count = static_cast<std::uint16_t>(cell_int(record, "tick_count"));
		row.tick_interval_ms = static_cast<std::uint16_t>(cell_int(record, "tick_interval_ms"));
		const auto found = tooltips.find(static_cast<int>(cell_int(record, "outcome_set_id")));
		if (found != tooltips.end())
		{
			row.tooltip_damage_min = found->second.damage_min;
			row.tooltip_damage_max = found->second.damage_max;
			row.tooltip_status_ms = static_cast<std::uint16_t>(
				std::clamp<std::int32_t>(found->second.status_ms, 0, 0xffff));
		}
		rows.push_back(std::move(row));
	}
	std::sort(rows.begin(), rows.end(),
	          [](const spell_cache_row& a, const spell_cache_row& b) { return a.id < b.id; });
	return rows;
}

// ONE world.db `status_effects` RECORD PROJECTED ONTO ITS CACHE ROW, factored out of the loader below so
// it can be driven with SYNTHETIC records and no database at all. That seam exists for a reason:
// cache_service::self_test_status_effect_projection pins it, and this projection is precisely the step
// the two illusion flags were missing from while every other hop on their path - the struct field, the
// codec, the column, the seeded row and the client's read - was present and correct.
//
// `magic_protection_pct` arrives ALREADY LOOKED UP because world.db 0078 moved it off this table onto
// status_effect_damage_modifiers; everything else is read straight off the record.
[[nodiscard]] status_effect_cache_row project_status_effect_row(const hb::shared::db::row& record,
                                                                int magic_protection_pct)
{
	status_effect_cache_row row;
	row.id = static_cast<std::uint16_t>(cell_int(record, "id"));
	row.internal_name = cell_text(record, "internal_name");
	row.display_id = cell_text(record, "display_id"); // absent column / NULL -> "" = no aura drawn
	row.positive = static_cast<std::uint8_t>(cell_int(record, "positive") != 0 ? 1 : 0);
	row.defense_bonus = static_cast<std::int32_t>(cell_int(record, "defense_bonus"));
	// clamped to the same range the resolver applies, so the number a tooltip shows and the number a
	// hit is multiplied by can never disagree. SILENT here on purpose: an out-of-range row is warned
	// about ONCE at boot by spell_service, and this loader re-runs on every cache recheck timer - the
	// same fault repeated every few seconds would train the reader to ignore it.
	row.magic_protection_pct = static_cast<std::uint16_t>(
		std::clamp(magic_protection_pct, hb::shared::game::magic_protection_pct_none,
		           hb::shared::game::magic_protection_pct_immune));
	// THE THREE ILLUSION FLAGS (world.db `inverts_movement` 0101, `disguises_factions` 0103,
	// `masks_identity` 0106; spells.md 4.50 items 25-28). protocol.h says of each "Each mirrors a
	// world.db status_effects column of the same name" - this is that mirror, and until it was written
	// the fields shipped as their struct default 0 forever and all four Illusion spells landed
	// completely inert.
	//
	// NO PRESENCE TEST, and that is an argument rather than an omission. The SELECT is a `*`, so a column
	// a not-yet-migrated world.db lacks is simply absent from the record and cell_int answers 0 - and 0 is
	// exactly the pre-migration meaning of both flags, "nobody is deceived". This is the same reasoning
	// spell_service.cpp makes for its own four boolean columns, and it is NOT the reasoning the FACTOR
	// columns there get: a factor's neutral value is 1.0, which is not its type's zero, so those are
	// presence-tested. A boolean whose neutral value IS zero needs nothing.
	//
	// Normalized to 0/1 rather than passed through: world.db CHECKs both columns IN (0, 1), but the wire
	// field is a boolean and a database older than a CHECK must not be able to put a 2 on it.
	row.disguises_factions = static_cast<std::uint8_t>(cell_int(record, "disguises_factions") != 0 ? 1 : 0);
	row.inverts_movement = static_cast<std::uint8_t>(cell_int(record, "inverts_movement") != 0 ? 1 : 0);
	// The same argument a third time (world.db 0106): a boolean whose neutral value is its type's zero
	// needs no presence test, and 0 here is the pre-migration meaning "nobody's identity is masked".
	row.masks_identity = static_cast<std::uint8_t>(cell_int(record, "masks_identity") != 0 ? 1 : 0);
	return row;
}

// the STATUS catalog the client cache carries (design/plans/spells.md 4.39). This resource is what turns
// entity_status_effects' bare integer id into something a client can draw - before it existed the message
// was received and could not be interpreted at all.
//
// Read with SELECT * rather than a named column list ON PURPOSE: display_id / defense_bonus arrive in a
// migration, and naming a column that a not-yet-migrated world.db does not have makes the whole SELECT
// fail, which would empty the catalog instead of degrading one field. With * a missing column simply reads
// as its type's zero - which for a protection is "protects against nothing", the correct answer. It was
// not always: until world.db 0078 protection was a column holding percent of damage TAKEN, and that same
// zero advertised total spell immunity to every client, so it had to be repaired here before it could be
// shipped. The inversion deleted that repair rather than relocating it, and 0078 then moved the value out
// of this table entirely - see the lookup at the top of the function.
//
// The GATE columns are deliberately not projected: they are permissions and the server is their only
// authority. Sorted by id for a stable hash.
[[nodiscard]] std::vector<status_effect_cache_row> load_status_effects(hb::shared::db::database& world)
{
	// THE MAGIC PROTECTION, GATHERED FIRST, because it no longer lives on status_effects: world.db 0078
	// moved every protection into status_effect_damage_modifiers, keyed by (status_effect_id, damage_type),
	// so the one number this blob carries has to be looked up rather than read off the row.
	//
	// ONLY THE `magic` ASPECT TRAVELS, and that is deliberate rather than a first cut. Widening the blob to
	// per-aspect rows is a packet change that needs the client agent's agreement, and there is nothing to
	// show yet - no status protects against fire because nothing DEALS fire. The wire stays specific while
	// the storage becomes general; the day elemental protections exist, the two sides design it together.
	std::unordered_map<int, int> magic_protection_by_status;
	for (const hb::shared::db::row& record : world.select("status_effect_damage_modifiers", {}, {}))
	{
		if (static_cast<int>(cell_int(record, "damage_type")) !=
		    static_cast<int>(hb::shared::game::damage_type::magic))
		{
			continue;
		}
		magic_protection_by_status[static_cast<int>(cell_int(record, "status_effect_id"))] =
			static_cast<int>(cell_int(record, "protection_pct"));
	}

	std::vector<status_effect_cache_row> rows;
	for (const hb::shared::db::row& record : world.select("status_effects", {}, {}))
	{
		// SPARSE: a status with no `magic` row protects against nothing, which is the default and the safe
		// direction - never immunity.
		const auto protection = magic_protection_by_status.find(static_cast<int>(cell_int(record, "id")));
		rows.push_back(project_status_effect_row(record,
		                                         protection != magic_protection_by_status.end()
		                                             ? protection->second
		                                             : hb::shared::game::magic_protection_pct_none));
	}
	std::sort(rows.begin(), rows.end(),
	          [](const status_effect_cache_row& a, const status_effect_cache_row& b) { return a.id < b.id; });
	return rows;
}

// serialize one locale-free STRUCTURE resource to its canonical bytes (each has its own loader + codec).
// Returns an empty blob for an unknown structure resource (never happens with the registered owned set).
[[nodiscard]] std::vector<std::uint8_t> serialize_structure(hb::shared::db::database& world,
                                                            cache_resource resource)
{
	switch (resource)
	{
	case cache_resource::archetype_presets: return serialize_archetype_blob(load_archetype_presets(world));
	case cache_resource::items: return serialize_items_blob(load_items(world));
	case cache_resource::creatures: return serialize_creatures_blob(load_creatures(world));
	case cache_resource::npc_dialogue: return serialize_npc_dialogue_blob(load_npc_dialogue(world));
	case cache_resource::spells: return serialize_spells_blob(load_spells(world));
	case cache_resource::status_effects: return serialize_status_effects_blob(load_status_effects(world));
	default: return {};
	}
}

} // namespace

cache_service::entry_map cache_service::build(hb::shared::db::database& world) const
{
	entry_map entries;
	for (const cache_resource resource : m_owned)
	{
		if (!is_localized(resource))
		{
			// a locale-free STRUCTURE resource: one blob, stored under the empty locale
			resource_entry entry;
			entry.bytes = serialize_structure(world, resource);
			entry.hash = util::fnv1a_64(entry.bytes);
			entries.emplace(std::make_pair(resource, std::string()), std::move(entry));
			continue;
		}

		const std::string_view name_space = namespace_of(resource);
		for (const std::string& locale : m_locales)
		{
			const std::vector<localization_row> rows = load_localization_rows(world, name_space, locale);
			resource_entry entry;
			entry.bytes = serialize_localization_blob(rows);
			entry.hash = util::fnv1a_64(entry.bytes);
			entries.emplace(std::make_pair(resource, locale), std::move(entry));
		}
	}
	return entries;
}

bool cache_service::load(hb::shared::db::database& world, std::span<const cache_resource> owned,
                         std::span<const std::string> locales)
{
	m_owned.assign(owned.begin(), owned.end());
	m_locales.assign(locales.begin(), locales.end());
	m_entries = build(world);
	m_recheck_cursor = 0; // everything is fresh as of now, so the sweep starts from the top

	std::size_t bytes_total = 0;
	for (const auto& [key, entry] : m_entries)
	{
		bytes_total += entry.bytes.size();
	}
	log::info("cache: serving {} resource(s) across {} locale(s) - {} entr(y/ies), {} byte(s)",
	          m_owned.size(), m_locales.size(), m_entries.size(), bytes_total);
	return true;
}

cache_sync_response cache_service::handle(const cache_sync_request& request) const
{
	cache_sync_response response;
	response.resources.reserve(request.resources.size());
	for (const cache_sync_request::entry& requested : request.resources)
	{
		cache_sync_response::entry out;
		out.resource = requested.resource;
		const cache_resource resource = static_cast<cache_resource>(requested.resource);
		const std::string locale = is_localized(resource) ? request.locale : std::string();
		const auto found = m_entries.find({resource, locale});
		if (found != m_entries.end())
		{
			out.server_hash = found->second.hash;
			out.changed = requested.client_hash != found->second.hash;
			if (out.changed)
			{
				out.bytes = found->second.bytes;
			}
		}
		// a resource this service does not own stays changed=false / hash 0: the client keeps its copy and
		// fetches it from the server/phase that is its authority.
		response.resources.push_back(std::move(out));
	}
	return response;
}

std::vector<cache_update> cache_service::recheck_next(hb::shared::db::database& world,
                                                      const std::string& push_locale)
{
	std::vector<cache_update> updates;
	if (m_owned.empty())
	{
		return updates;
	}
	if (m_recheck_cursor >= m_owned.size())
	{
		m_recheck_cursor = 0; // owned set shrank under us (only load() can do that); start the sweep over
	}
	const cache_resource resource = m_owned[m_recheck_cursor];
	m_recheck_cursor = (m_recheck_cursor + 1) % m_owned.size();

	// ALL OF THE RESOURCE'S LOCALES ARE REBUILT TOGETHER, even though only push_locale's bytes are ever
	// sent. That is not tidiness: `changed` has to mean "this resource's data moved", and a sweep that
	// rebuilt one locale at a time could find a non-pushed locale changed and then push the OTHER locale's
	// stale bytes - the whole-set recheck this replaces could not, because it rebuilt everything before it
	// pushed anything. The slice is a resource, so that property survives.
	bool changed = false;
	if (!is_localized(resource))
	{
		resource_entry entry;
		entry.bytes = serialize_structure(world, resource);
		entry.hash = util::fnv1a_64(entry.bytes);
		const auto key = std::make_pair(resource, std::string());
		const auto previous = m_entries.find(key);
		changed = previous == m_entries.end() || previous->second.hash != entry.hash;
		m_entries[key] = std::move(entry);
	}
	else
	{
		const std::string_view name_space = namespace_of(resource);
		for (const std::string& locale : m_locales)
		{
			const std::vector<localization_row> rows = load_localization_rows(world, name_space, locale);
			resource_entry entry;
			entry.bytes = serialize_localization_blob(rows);
			entry.hash = util::fnv1a_64(entry.bytes);
			const auto key = std::make_pair(resource, locale);
			const auto previous = m_entries.find(key);
			if (previous == m_entries.end() || previous->second.hash != entry.hash)
			{
				changed = true;
			}
			m_entries[key] = std::move(entry);
		}
	}
	if (!changed)
	{
		return updates; // the common case: no data edit since this resource's last pass
	}

	const std::string locale = is_localized(resource) ? push_locale : std::string();
	const auto found = m_entries.find({resource, locale});
	if (found == m_entries.end())
	{
		return updates; // the pushed locale is not one this service loaded; nothing to send
	}
	cache_update update;
	update.resource = static_cast<std::uint16_t>(resource);
	update.server_hash = found->second.hash;
	update.bytes = found->second.bytes;
	updates.push_back(std::move(update));
	return updates;
}

#ifdef DEF_CLAUDE_TESTING
bool cache_service::self_test_status_effect_projection()
{
	bool ok = true;
	const auto check = [&ok](bool condition, const char* what)
	{
		if (condition)
		{
			hb::log::info("self-test ok: {}", what);
		}
		else
		{
			hb::log::error("self-test FAIL: {}", what);
			ok = false;
		}
	};

	// one synthetic status_effects record; `set` adds a column, and a column simply left out of the map is
	// EXACTLY what world.db's SELECT * yields on a database the migration has not reached yet.
	const auto seeded = [](std::initializer_list<std::pair<const char*, std::int64_t>> columns)
	{
		hb::shared::db::row record;
		record["id"] = static_cast<std::int64_t>(17);
		record["internal_name"] = std::string("illusion_movement");
		record["display_id"] = std::string("aura_illusion");
		record["positive"] = static_cast<std::int64_t>(0);
		record["defense_bonus"] = static_cast<std::int64_t>(3);
		for (const auto& [name, flag] : columns)
		{
			record[name] = flag;
		}
		return record;
	};
	constexpr int protection_none = hb::shared::game::magic_protection_pct_none;

	// --- THE PRE-MIGRATION RECORD, WHICH IS THE WHOLE NO-PRESENCE-TEST ARGUMENT ---
	//
	// Neither column exists on a world.db older than 0101 / 0103. The projection must answer 0 for both,
	// because 0 is not merely "the default" - it is the pre-migration BEHAVIOUR, "nobody is deceived".
	// This is the assertion that says the two reads are safe without a record.find() guard, and it is the
	// line that would fail first if a later edit made either flag's neutral value something other than 0.
	const status_effect_cache_row unmigrated = project_status_effect_row(seeded({}), protection_none);
	check(unmigrated.disguises_factions == 0 && unmigrated.inverts_movement == 0 &&
	          unmigrated.masks_identity == 0,
	      "status projection: a record missing every illusion column reads 0 (the pre-migration meaning)");

	// --- AND A SEEDED 1 REACHES THE ROW, WHICH IS THE BUG THIS TEST WAS WRITTEN FOR ---
	//
	// Pinned SEPARATELY per flag, in both directions, because the failure the loader actually had was not
	// a wrong value - it was no read at all, and a single both-flags-set case would also pass if one of
	// the two reads were later deleted or if both were wired to the same column.
	const status_effect_cache_row disguise = project_status_effect_row(
		seeded({{"disguises_factions", 1}, {"inverts_movement", 0}, {"masks_identity", 0}}),
		protection_none);
	check(disguise.disguises_factions == 1 && disguise.inverts_movement == 0 &&
	          disguise.masks_identity == 0,
	      "status projection: a seeded disguises_factions reaches the cache row, and only it");
	const status_effect_cache_row mirrored = project_status_effect_row(
		seeded({{"disguises_factions", 0}, {"inverts_movement", 1}, {"masks_identity", 0}}),
		protection_none);
	check(mirrored.inverts_movement == 1 && mirrored.disguises_factions == 0 &&
	          mirrored.masks_identity == 0,
	      "status projection: a seeded inverts_movement reaches the cache row, and only it");
	// world.db 0106. Pinned in isolation for the same reason the other two are - the failure this whole
	// self-test exists for was a MISSING READ, and a case that set several flags at once would still pass
	// with one of the reads deleted or two of them wired to the same column.
	const status_effect_cache_row masked = project_status_effect_row(
		seeded({{"disguises_factions", 0}, {"inverts_movement", 0}, {"masks_identity", 1}}),
		protection_none);
	check(masked.masks_identity == 1 && masked.disguises_factions == 0 && masked.inverts_movement == 0,
	      "status projection: a seeded masks_identity reaches the cache row, and only it");
	// THE SHAPE 0106 ACTUALLY SEEDS ON `illusion` (16), and the reason masks_identity is a second flag
	// rather than a wider enum on the first: Illusion is a strict SUPERSET of Confusion (the 1999 notify
	// strings, Client/Game.cpp:39302-39318), so the two flags must COMPOSE on one row. A projection that
	// treated them as alternatives would pass every isolated case above and still break the actual seed.
	const status_effect_cache_row illusion = project_status_effect_row(
		seeded({{"disguises_factions", 1}, {"inverts_movement", 0}, {"masks_identity", 1}}),
		protection_none);
	check(illusion.disguises_factions == 1 && illusion.masks_identity == 1,
	      "status projection: illusion's disguises_factions and masks_identity compose on one row");
	const status_effect_cache_row honest = project_status_effect_row(
		seeded({{"disguises_factions", 0}, {"inverts_movement", 0}, {"masks_identity", 0}}),
		protection_none);
	check(honest.disguises_factions == 0 && honest.inverts_movement == 0 && honest.masks_identity == 0,
	      "status projection: an explicitly 0 illusion column stays 0");

	// A value world.db's CHECK forbids but an older database can still hold. The wire field is a boolean;
	// anything non-zero must arrive as exactly 1 rather than travelling as itself.
	const status_effect_cache_row odd = project_status_effect_row(
		seeded({{"disguises_factions", 2}, {"inverts_movement", -1}, {"masks_identity", 7}}),
		protection_none);
	check(odd.disguises_factions == 1 && odd.inverts_movement == 1 && odd.masks_identity == 1,
	      "status projection: a non-zero illusion column normalizes to exactly 1");

	// --- THE SIX FIELDS THAT WERE ALREADY THERE, so appending two did not disturb a neighbour ---
	check(disguise.id == 17 && disguise.internal_name == "illusion_movement" &&
	          disguise.display_id == "aura_illusion" && disguise.positive == 0 &&
	          disguise.defense_bonus == 3,
	      "status projection: the six pre-existing fields still project unchanged");
	const status_effect_cache_row protected_row = project_status_effect_row(seeded({}), 250);
	check(protected_row.magic_protection_pct == hb::shared::game::magic_protection_pct_immune,
	      "status projection: magic protection is still clamped to the resolver's range");

	// --- THE LAST HOP: THE BYTES A CLIENT ACTUALLY PARSES ---
	//
	// The projection being right is only half the path. This runs the row through the same codec the cache
	// blob uses and reads it back, so the three flags are pinned at their real offsets - appended after
	// magic_protection_pct, three trailing u8 in declaration order (disguises_factions, inverts_movement,
	// masks_identity). A codec edit that inserted a field ahead of them, or dropped one of the three
	// reads, would leave the loader correct and the client still deceived by nothing.
	//
	// AND THE SIZE IS ASSERTED, not merely the values, because this row is SHARED CODE THAT LINKS INTO
	// THE WORLD SERVER: widening it is a packet-contract change. On 2026-09-08 a client-only widening
	// left the server writing narrow rows, the client's parser ran off the end and returned {}, and the
	// status catalogue went from 18 rows to 0 with no error anywhere. A round trip alone cannot see that
	// - both halves of it move together - so the byte count is written down here as the number the other
	// side must parse.
	status_effect_cache_row both = disguise;
	both.inverts_movement = 1;
	both.masks_identity = 1;
	both.magic_protection_pct = 40;
	const std::vector<std::uint8_t> blob = serialize_status_effects_blob({both});
	// u16 count + u16 id + two length-prefixed strings + u8 positive + i32 defense + u16 protection +
	// three u8 flags. The strings are what they are seeded as above, so this is an exact number.
	const std::size_t expected_bytes = sizeof(std::uint16_t) + sizeof(std::uint16_t) +
	                                   sizeof(std::uint16_t) + both.internal_name.size() +
	                                   sizeof(std::uint16_t) + both.display_id.size() +
	                                   sizeof(std::uint8_t) + sizeof(std::int32_t) +
	                                   sizeof(std::uint16_t) + 3 * sizeof(std::uint8_t);
	check(blob.size() == expected_bytes,
	      "status blob: one row is exactly the three-flag byte layout the client must parse");
	const std::vector<status_effect_cache_row> parsed = parse_status_effects_blob(blob);
	check(parsed.size() == 1, "status blob: one row in, one row out");
	if (parsed.size() == 1)
	{
		check(parsed.front().disguises_factions == 1 && parsed.front().inverts_movement == 1 &&
		          parsed.front().masks_identity == 1,
		      "status blob: all three illusion flags survive the round trip to the client's parser");
		check(parsed.front().id == both.id && parsed.front().internal_name == both.internal_name &&
		          parsed.front().display_id == both.display_id &&
		          parsed.front().positive == both.positive &&
		          parsed.front().defense_bonus == both.defense_bonus &&
		          parsed.front().magic_protection_pct == both.magic_protection_pct,
		      "status blob: every field ahead of the three flags keeps its offset");
	}
	// A row that sets ONLY masks_identity, so the flag cannot be riding on a neighbour's byte.
	const std::vector<status_effect_cache_row> parsed_masked =
		parse_status_effects_blob(serialize_status_effects_blob({masked}));
	check(parsed_masked.size() == 1 && parsed_masked.front().masks_identity == 1 &&
	          parsed_masked.front().disguises_factions == 0 &&
	          parsed_masked.front().inverts_movement == 0,
	      "status blob: masks_identity alone survives the round trip, and only it");

	return ok;
}
#endif

} // namespace hb::shared::net
