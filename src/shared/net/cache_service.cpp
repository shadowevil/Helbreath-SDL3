#include "shared/net/cache_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/damage.h"
#include "shared/game/item.h"
#include "shared/game/spell.h"
#include "shared/util/hash.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <map>
#include <optional>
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

// the widest status duration spell_cache_row::tooltip_status_ms can carry (it is a u16). An authored
// duration above it is clamped rather than wrapped: a tooltip promising 65 s instead of 66 s is a small
// lie, one promising 0.5 s is a different spell.
inline constexpr std::int32_t tooltip_status_ms_max = 0xffff;

// WHAT ONE OUTCOME SET LETS A TOOLTIP QUOTE. Factored out of the loader below - with the walk that fills
// it - so both can be driven with SYNTHETIC records and no database at all; that seam is what
// cache_service::self_test_spell_tooltip_projection pins.
struct spell_tooltip_numbers
{
	// THE SPELL'S HEADLINE MAGNITUDE BAND, and it is a MAGNITUDE rather than a damage - see the field pair
	// on spell_cache_row for the full argument and the precedence rule. `magnitude_bonus` is already folded
	// in, because the bonus is part of the number a player is promised.
	std::int32_t magnitude_min = 0;
	std::int32_t magnitude_max = 0;
	std::int32_t status_ms = 0; // the first `apply_status` row's duration_ms
	// --- THE ONE HOP A FIELD SPELL NEEDS (world.db 0093/0094; ground_fields.md 7) ---
	//
	// A field spell's own set holds a single `place_field` row that carries NO magnitude of its own: the
	// numbers a player stands in live one hop away, on the set named by `field_outcome_set_id`. That is
	// exactly the distinction 0094 section 9 measured and worked around with literal prose, and following
	// the reference is the fix it reported as a server change.
	std::int32_t field_duration_ms = 0; // the place_field row's own duration_ms = the field's LIFETIME
	std::int32_t field_damage_min = 0;  // the PAYLOAD set's headline band, applied at each cell EACH TICK
	std::int32_t field_damage_max = 0;
	int field_payload_set_id = 0; // the set the band above is copied from; 0 = this set places no field
	bool has_magnitude = false;
	bool has_status = false;
	bool has_field = false;
};

// IS THIS THE KIND OF OUTCOME WHOSE MAGNITUDE A TOOLTIP MAY QUOTE?
//
// FOUR KINDS, ONE BAND, and the widening is the whole point: `damage` was the only kind read here until
// 2026-09-08, so a heal, a pool restore and a pool drain had no magnitude to show at all and a description
// written as "Restores {damage_min}-{damage_max} health" printed literal braces at the player. world.db
// migration 0059 recorded that gap in as many words and left five spells - Heal, Great Heal, Stamina
// Recovery, Great Stamina Recovery, Stamina Drain - authored as prose because of it.
//
// `place_field` IS DELIBERATELY NOT ON THIS LIST even though it is the fifth kind that could claim a
// magnitude. Its own magnitude columns are unread by the resolver and 0 on every authored row, and the
// numbers a field spell wants are its PAYLOAD's - a different quantity, on a different set, in a different
// unit (per tick, not per cast). It gets its own pair of fields rather than borrowing this one.
[[nodiscard]] constexpr bool quotable_magnitude(hb::shared::game::outcome_kind kind)
{
	namespace game = hb::shared::game;
	return kind == game::outcome_kind::damage || kind == game::outcome_kind::heal ||
	       kind == game::outcome_kind::restore_pool || kind == game::outcome_kind::drain_pool;
}

// WALK ONE OUTCOME SET AND ANSWER WHAT A TOOLTIP MAY QUOTE FROM IT. `records` may arrive in any order:
// it is ordered by `ordinal` here, so "first" means the same thing it means to a reader of the table, and
// a caller cannot change the answer by handing the rows over in a different order.
//
// FIRST-WINS, ACROSS ALL FOUR MAGNITUDE KINDS TOGETHER. A set holding both a `damage` row and a `heal` row
// - a drain that feeds the caster, say - shows whichever sits at the LOWER ordinal, and the author decides
// which by putting it first. The alternative (damage always wins) would make `ordinal` stop meaning what
// it says for one special case, and a single description cannot say "and also" anyway.
[[nodiscard]] spell_tooltip_numbers scan_outcome_set(const std::vector<hb::shared::db::row>& records)
{
	namespace game = hb::shared::game;

	std::vector<const hb::shared::db::row*> ordered;
	ordered.reserve(records.size());
	for (const hb::shared::db::row& record : records)
	{
		ordered.push_back(&record);
	}
	std::sort(ordered.begin(), ordered.end(),
	          [](const hb::shared::db::row* a, const hb::shared::db::row* b)
	          { return cell_int(*a, "ordinal") < cell_int(*b, "ordinal"); });

	spell_tooltip_numbers numbers;
	for (const hb::shared::db::row* record : ordered)
	{
		const auto kind = static_cast<game::outcome_kind>(cell_int(*record, "kind"));
		if (quotable_magnitude(kind) && !numbers.has_magnitude)
		{
			const auto bonus = static_cast<std::int32_t>(cell_int(*record, "magnitude_bonus"));
			numbers.magnitude_min = static_cast<std::int32_t>(cell_int(*record, "magnitude_min")) + bonus;
			numbers.magnitude_max = static_cast<std::int32_t>(cell_int(*record, "magnitude_max")) + bonus;
			numbers.has_magnitude = true;
		}
		else if (kind == game::outcome_kind::apply_status && !numbers.has_status)
		{
			numbers.status_ms = static_cast<std::int32_t>(cell_int(*record, "duration_ms"));
			numbers.has_status = true;
		}
		else if (kind == game::outcome_kind::place_field && !numbers.has_field)
		{
			// THE LIFETIME IS ON THIS ROW AND NEVER ON THE SPELL (spell_service.h says so of the column
			// itself), so this duration_ms is the field's own and is NOT the `apply_status` duration above -
			// Poison Cloud's cloud hangs for 30 s while the venom it leaves bites for 8 s. Reading one for
			// the other is the mistake this branch exists to make impossible.
			numbers.field_duration_ms = static_cast<std::int32_t>(cell_int(*record, "duration_ms"));
			numbers.field_payload_set_id = static_cast<int>(cell_int(*record, "field_outcome_set_id"));
			numbers.has_field = true;
		}
	}
	return numbers;
}

// EVERY SET'S TOOLTIP NUMBERS, WITH THE FIELD PAYLOAD HOP FOLLOWED. Two passes, and they cannot be one:
// a `place_field` row names a payload set that may be walked LATER than the set naming it, so the band to
// copy is not known until every set has been scanned once.
[[nodiscard]] std::unordered_map<int, spell_tooltip_numbers> project_spell_tooltips(
	const std::map<int, std::vector<hb::shared::db::row>>& by_set)
{
	std::unordered_map<int, spell_tooltip_numbers> tooltips;
	tooltips.reserve(by_set.size());
	for (const auto& [set_id, records] : by_set)
	{
		tooltips.emplace(set_id, scan_outcome_set(records));
	}
	// PASS TWO READS ONLY WHAT PASS ONE WROTE. field_damage_* is written here and `magnitude_*` never is,
	// so the copy cannot chain through a second field and the iteration order cannot change the answer.
	// (The boot validator refuses a `place_field` inside a payload set anyway - a field that re-places
	// itself every tick - but this holds without leaning on that.)
	for (auto& [set_id, numbers] : tooltips)
	{
		if (!numbers.has_field || numbers.field_payload_set_id == 0)
		{
			continue;
		}
		const auto payload = tooltips.find(numbers.field_payload_set_id);
		if (payload == tooltips.end())
		{
			continue; // a dangling reference; the boot validator warns about it and drops the row
		}
		numbers.field_damage_min = payload->second.magnitude_min;
		numbers.field_damage_max = payload->second.magnitude_max;
	}
	return tooltips;
}

// --- THE DAMAGE-TYPE MODEL'S TWO PROJECTIONS INTO THE CACHE (world.db 0112; design/plans/spells.md 4.73b) ---
//
// A spell row's `element` and a status row's `magic_protection_pct` are both answers the model now gives,
// and both used to be read straight off a key that 0112 made stale. They are derived here with the SAME
// shared walk and the SAME gate spell_service uses (shared/game/damage.h), so the ink on a book row and the
// number in a ward's tooltip cannot disagree with what the server's resolver judges.
//
// SILENT on purpose, like every other projection in this file: these loaders re-run on the cache recheck
// timer, and spell_service already says at boot - once - everything that could be wrong with the forest.

// world.db `aspects` as code -> parent (0 = a root). Empty on a database without the table.
[[nodiscard]] std::unordered_map<int, int> load_aspect_parents(hb::shared::db::database& world)
{
	std::unordered_map<int, int> parents;
	for (const hb::shared::db::row& record : world.select("aspects", {}, {}))
	{
		const int id = static_cast<int>(cell_int(record, "id"));
		if (id > static_cast<int>(hb::shared::game::damage_type::none))
		{
			parents.emplace(id, static_cast<int>(cell_int(record, "parent_id")));
		}
	}
	return parents;
}

// the parent-lookup shape hb::shared::game::aspect_closure_of and damage_model_seeded ask for
[[nodiscard]] auto parent_lookup_over(const std::unordered_map<int, int>& parents)
{
	return [&parents](int type_code) -> std::optional<int>
	{
		const auto found = parents.find(type_code);
		return found != parents.end() ? std::optional<int>(found->second) : std::nullopt;
	};
}

// WHAT ONE SPELL DISPLAYS AS, from its declared types - PURE, so self_test_spell_tooltip_projection can drive
// both kinds of forest with synthetic rows. On a seeded forest it is display_element_of the union of every
// declared ELEMENT's closure (a declaration that is not one is ignored, exactly as spell_service refuses it),
// so a spell with none is Magic. Below 0112 the forest is not trusted - its closures carry no `elemental` -
// and the row keeps the legacy `spells.element` column, byte for byte what it shipped before.
[[nodiscard]] std::uint16_t project_spell_element(const std::unordered_map<int, int>& parents,
                                                  const std::vector<int>& declared, std::int64_t legacy_element)
{
	namespace game = hb::shared::game;

	const auto parent_of = parent_lookup_over(parents);
	if (!game::damage_model_seeded(parent_of))
	{
		return static_cast<std::uint16_t>(legacy_element);
	}
	game::aspect_set carried;
	for (const int type_code : declared)
	{
		const game::aspect_set closure = game::aspect_closure_of(type_code, parent_of);
		if (game::is_elemental_pass(closure))
		{
			carried.add_all(closure);
		}
	}
	return static_cast<std::uint16_t>(game::display_element_of(carried));
}

// WHICH status_effect_damage_modifiers ROW IS "MAGIC PROTECTION": the `elemental` row on a seeded forest,
// where 0112 keys the ward, and the `magic` row below it, where 0080 put it. PURE, for the same reason.
[[nodiscard]] hb::shared::game::damage_type magic_protection_type(const std::unordered_map<int, int>& parents)
{
	namespace game = hb::shared::game;

	return game::damage_model_seeded(parent_lookup_over(parents)) ? game::damage_type::elemental
	                                                              : game::damage_type::magic;
}

// the SPELL definitions the client cache carries (design/plans/spells.md 4.32). Two things happen here
// that do not happen for any other resource, and both are the point:
//
//   1. The TOOLTIP numbers are RESOLVED from the spell's outcome set at cache-build time - the first
//      magnitude-bearing outcome's range plus its bonus, the first `apply_status` outcome's duration, and
//      for a field spell the lifetime and per-tick band that live one hop away on its payload set. The
//      client then shows what a player must see without ever holding an outcome row, so splash
//      magnitudes, caster-stat scaling and the permission columns never reach it.
//   2. area_x_tiles / area_y_tiles are projected because they are the CLIENT'S ground preview.
//      spell_outcomes.radius - what the resolver actually reads - is deliberately NOT projected. Both
//      carry a 3 for Blizzard and they are NOT the same number.
//
// Sorted by id for a stable hash.
[[nodiscard]] std::vector<spell_cache_row> load_spells(hb::shared::db::database& world)
{
	// SELECT * RATHER THAN A NAMED COLUMN LIST, for the reason load_status_effects states below: naming a
	// column a not-yet-migrated world.db does not have makes the WHOLE select fail, which would empty every
	// tooltip number in the catalogue instead of degrading one. The field columns arrived in 0093 and are
	// exactly that case - absent on an older database, where cell_int answers 0, which is `field_shape` 0,
	// "not a field", and the correct pre-migration answer.
	std::map<int, std::vector<hb::shared::db::row>> by_set;
	for (const hb::shared::db::row& record : world.select("spell_outcomes", {}, {}))
	{
		by_set[static_cast<int>(cell_int(record, "set_id"))].push_back(record);
	}
	const std::unordered_map<int, spell_tooltip_numbers> tooltips = project_spell_tooltips(by_set);

	// THE FOREST AND EVERY SPELL'S DECLARED TYPES, for the displayed element (project_spell_element). Read once
	// per rebuild beside the outcome rows, never per spell.
	const std::unordered_map<int, int> aspect_parents = load_aspect_parents(world);
	std::unordered_map<int, std::vector<int>> declared_by_spell;
	for (const hb::shared::db::row& record : world.select("spell_aspects", {}, {}))
	{
		declared_by_spell[static_cast<int>(cell_int(record, "spell_id"))].push_back(
			static_cast<int>(cell_int(record, "aspect_id")));
	}
	const std::vector<int> nothing_declared;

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
		// THE DISPLAYED ELEMENT IS DERIVED, NOT READ (world.db 0112; spells.md 4.73b) - the projection of the
		// spell's declared types, with Magic as 0. `spells.element` is consulted only below 0112, and 0112 leaves
		// the column untouched precisely so a database that is behind still ships what it always shipped.
		const auto declared = declared_by_spell.find(static_cast<int>(cell_int(record, "id")));
		row.element = project_spell_element(
			aspect_parents, declared != declared_by_spell.end() ? declared->second : nothing_declared,
			cell_int(record, "element"));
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
			row.tooltip_damage_min = found->second.magnitude_min;
			row.tooltip_damage_max = found->second.magnitude_max;
			row.tooltip_status_ms = static_cast<std::uint16_t>(
				std::clamp<std::int32_t>(found->second.status_ms, 0, tooltip_status_ms_max));
			// THE FIELD PAIR STAYS OFF THE PAIR ABOVE. A field spell's own set has no magnitude-bearing row,
			// so tooltip_damage_max is 0 for all six and the client binds no {damage_min} for them - which is
			// what keeps "per cast" and "per tick" from ever arriving under one token name.
			row.tooltip_field_duration_ms =
				static_cast<std::uint32_t>(std::max<std::int32_t>(0, found->second.field_duration_ms));
			row.tooltip_field_damage_min = found->second.field_damage_min;
			row.tooltip_field_damage_max = found->second.field_damage_max;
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
	// ONLY THE MAGIC PROTECTION ROW TRAVELS, and that is deliberate rather than a first cut. Widening the blob
	// to per-type rows is a packet change that needs the client agent's agreement; the wire stays specific
	// while the storage becomes general, and the day a Fire Protection exists the two sides design it together.
	//
	// WHICH ROW THAT IS MOVED IN world.db 0112 (spells.md 4.73b). Magic Protection and Absolute Magic
	// Protection are keyed on the hidden `elemental` group now, not on `magic`, so reading `magic` here would
	// have shipped both tooltips a 0 - "turning aside 0%" under a ward that halves every spell.
	// magic_protection_type answers `elemental` on a seeded forest and `magic` below it.
	const int magic_protection_key = static_cast<int>(magic_protection_type(load_aspect_parents(world)));
	std::unordered_map<int, int> magic_protection_by_status;
	for (const hb::shared::db::row& record : world.select("status_effect_damage_modifiers", {}, {}))
	{
		if (static_cast<int>(cell_int(record, "damage_type")) != magic_protection_key)
		{
			continue;
		}
		magic_protection_by_status[static_cast<int>(cell_int(record, "status_effect_id"))] =
			static_cast<int>(cell_int(record, "protection_pct"));
	}

	std::vector<status_effect_cache_row> rows;
	for (const hb::shared::db::row& record : world.select("status_effects", {}, {}))
	{
		// SPARSE: a status with no Magic Protection row protects against nothing, which is the default and the safe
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

cache_service::resource_entry cache_service::make_entry(std::vector<std::uint8_t> bytes)
{
	resource_entry entry;
	entry.bytes = std::move(bytes);
	entry.hash = util::fnv1a_64(entry.bytes);
	return entry;
}

cache_service::entry_map cache_service::build(hb::shared::db::database& world) const
{
	entry_map entries;
	for (const cache_resource resource : m_owned)
	{
		if (!is_localized(resource))
		{
			// a locale-free STRUCTURE resource: one blob, stored under the empty locale
			entries.emplace(std::make_pair(resource, std::string()),
			                make_entry(serialize_structure(world, resource)));
			continue;
		}

		const std::string_view name_space = namespace_of(resource);
		for (const std::string& locale : m_locales)
		{
			const std::vector<localization_row> rows = load_localization_rows(world, name_space, locale);
			entries.emplace(std::make_pair(resource, locale),
			                make_entry(serialize_localization_blob(rows)));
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
		resource_entry entry = make_entry(serialize_structure(world, resource));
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
			resource_entry entry = make_entry(serialize_localization_blob(rows));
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
	hb::shared::util::self_test_checks check;

	// --- WHICH ROW IS MAGIC PROTECTION (world.db 0112; spells.md 4.73b) ---
	//
	// The tooltip number is read off ONE modifier row, and 0112 moved that row from `magic` to `elemental`.
	// Reading the old key on a new database ships "0%" under a ward that halves every spell, and reading the
	// new key on an old database does the same - so both directions are pinned.
	{
		namespace game = hb::shared::game;
		const std::unordered_map<int, int> parents_0112 = {
			{static_cast<int>(game::damage_type::magic), static_cast<int>(game::damage_type::elemental)},
			{static_cast<int>(game::damage_type::fire), static_cast<int>(game::damage_type::elemental)},
			{static_cast<int>(game::damage_type::elemental), static_cast<int>(game::damage_type::none)}};
		const std::unordered_map<int, int> parents_0111 = {
			{static_cast<int>(game::damage_type::magic), static_cast<int>(game::damage_type::none)},
			{static_cast<int>(game::damage_type::retired_energy), static_cast<int>(game::damage_type::magic)}};
		check(magic_protection_type(parents_0112) == game::damage_type::elemental,
		      "status projection: on a 0112 forest the tooltip's Magic Protection is the `elemental` row");
		check(magic_protection_type(parents_0111) == game::damage_type::magic,
		      "status projection: below 0112 the tooltip's Magic Protection is still the `magic` row");
		check(magic_protection_type({}) == game::damage_type::magic,
		      "status projection: with no forest at all the tooltip reads the `magic` row, as before 0111");
	}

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

	return check.ok();
}

bool cache_service::self_test_spell_tooltip_projection()
{
	namespace game = hb::shared::game;
	hb::shared::util::self_test_checks check;

	// --- THE SPELL ROW'S DISPLAYED ELEMENT (world.db 0112; spells.md 4.73b) ---
	//
	// Derived from the declared types rather than read off `spells.element`, which 0112 leaves stale on purpose.
	// The case that matters is Magic Missile: its column still reads 2 (once `air`, now lightning) while its
	// declaration says Magic, and a projection that read the column would put it back under Lightning.
	{
		const int elemental = static_cast<int>(game::damage_type::elemental);
		const int root = static_cast<int>(game::damage_type::none);
		const std::unordered_map<int, int> parents_0112 = {
			{static_cast<int>(game::damage_type::earth), elemental},
			{static_cast<int>(game::damage_type::lightning), elemental},
			{static_cast<int>(game::damage_type::fire), elemental},
			{static_cast<int>(game::damage_type::ice), elemental},
			{static_cast<int>(game::damage_type::magic), elemental},
			{static_cast<int>(game::damage_type::physical), root},
			{static_cast<int>(game::damage_type::melee), static_cast<int>(game::damage_type::physical)},
			{elemental, root}};
		const std::unordered_map<int, int> parents_0111 = {
			{static_cast<int>(game::damage_type::lightning), root},
			{static_cast<int>(game::damage_type::retired_electric), static_cast<int>(game::damage_type::lightning)}};
		const auto code = [](game::damage_element element) { return static_cast<std::uint16_t>(element); };
		const auto declares = [](game::damage_type type) { return std::vector<int>{static_cast<int>(type)}; };

		check(project_spell_element(parents_0112, declares(game::damage_type::fire), code(game::damage_element::fire)) ==
		          code(game::damage_element::fire),
		      "spell element: a Fire declaration displays as Fire");
		check(project_spell_element(parents_0112, declares(game::damage_type::lightning),
		                            code(game::damage_element::lightning)) == code(game::damage_element::lightning),
		      "spell element: a Lightning declaration displays as Lightning");
		check(project_spell_element(parents_0112, declares(game::damage_type::magic),
		                            code(game::damage_element::lightning)) == code(game::damage_element::magic),
		      "spell element: a Magic declaration displays as Magic (0) whatever the legacy column still says");
		check(project_spell_element(parents_0112, {}, code(game::damage_element::ice)) == code(game::damage_element::magic),
		      "spell element: a spell declaring nothing is Magic, not its legacy column");
		check(project_spell_element(parents_0112, declares(game::damage_type::melee),
		                            code(game::damage_element::lightning)) == code(game::damage_element::magic),
		      "spell element: a Physical declaration is ignored, exactly as spell_service refuses it");
		check(project_spell_element(parents_0111, declares(game::damage_type::retired_electric),
		                            code(game::damage_element::lightning)) == code(game::damage_element::lightning),
		      "spell element: below 0112 the row keeps its legacy spells.element, byte for byte");
		check(project_spell_element({}, {}, code(game::damage_element::fire)) == code(game::damage_element::fire),
		      "spell element: with no forest at all the row keeps its legacy spells.element");
	}

	// one synthetic spell_outcomes record. A column left out is EXACTLY what a SELECT * yields on a
	// database the migration has not reached - cell_int answers 0 - so the outcomes below name only the
	// columns they mean.
	const auto outcome = [](int ordinal, game::outcome_kind kind,
	                        std::initializer_list<std::pair<const char*, std::int64_t>> columns)
	{
		hb::shared::db::row record;
		record["ordinal"] = static_cast<std::int64_t>(ordinal);
		record["kind"] = static_cast<std::int64_t>(static_cast<int>(kind));
		for (const auto& [name, value] : columns)
		{
			record[name] = value;
		}
		return record;
	};
	const auto band = [&outcome](int ordinal, game::outcome_kind kind, int min, int max, int bonus)
	{
		return outcome(ordinal, kind,
		               {{"magnitude_min", min}, {"magnitude_max", max}, {"magnitude_bonus", bonus}});
	};

	// --- THE FOUR MAGNITUDE KINDS, EACH ALONE, WHICH IS THE WIDENING ITSELF ---
	//
	// Pinned one kind per case rather than as a set, because the failure being guarded against is a kind
	// silently dropping OFF the list: a single case holding all four would still pass with three of them
	// deleted, and the symptom in game is a brace token printed at the player, not a wrong number.
	check(scan_outcome_set({band(1, game::outcome_kind::damage, 3, 9, 0)}).magnitude_min == 3,
	      "spell tooltip: a `damage` outcome feeds the headline band (the case that always worked)");
	const spell_tooltip_numbers healed = scan_outcome_set({band(1, game::outcome_kind::heal, 4, 12, 0)});
	check(healed.has_magnitude && healed.magnitude_min == 4 && healed.magnitude_max == 12,
	      "spell tooltip: a `heal` outcome feeds the headline band (Heal's authored 4-12)");
	const spell_tooltip_numbers restored =
		scan_outcome_set({band(1, game::outcome_kind::restore_pool, 8, 18, 0)});
	check(restored.has_magnitude && restored.magnitude_min == 8 && restored.magnitude_max == 18,
	      "spell tooltip: a `restore_pool` outcome feeds the headline band (Stamina Recovery's 8-18)");
	const spell_tooltip_numbers drained =
		scan_outcome_set({band(1, game::outcome_kind::drain_pool, 8, 18, 0)});
	check(drained.has_magnitude && drained.magnitude_min == 8 && drained.magnitude_max == 18,
	      "spell tooltip: a `drain_pool` outcome feeds the headline band (Stamina Drain's 8-18)");
	check(scan_outcome_set({band(1, game::outcome_kind::damage, 3, 9, 2)}).magnitude_max == 11,
	      "spell tooltip: magnitude_bonus is folded into both ends of the band");

	// --- AND THE KINDS THAT MUST NOT FEED IT ---
	//
	// `place_field` is the one that matters. Its own magnitude columns are unread by the resolver and 0 on
	// every authored row, but a row CAN carry them, and quoting them would put a number on a field spell
	// that nothing in the game ever applies.
	const spell_tooltip_numbers status_only = scan_outcome_set(
		{outcome(1, game::outcome_kind::apply_status, {{"duration_ms", 8000}, {"magnitude_min", 12}})});
	check(!status_only.has_magnitude && status_only.magnitude_min == 0 && status_only.status_ms == 8000,
	      "spell tooltip: an `apply_status` magnitude is not the headline band, but its duration is read");
	const spell_tooltip_numbers placer_only =
		scan_outcome_set({band(1, game::outcome_kind::place_field, 99, 99, 0)});
	check(!placer_only.has_magnitude && placer_only.magnitude_min == 0 && placer_only.magnitude_max == 0,
	      "spell tooltip: a `place_field` row's OWN magnitude is never the headline band");

	// --- FIRST-WINS, BY ORDINAL, ACROSS KINDS ---
	//
	// Both directions, because a rule that only ever sees damage-then-heal would also be satisfied by
	// "damage always wins" - which is the rule that was rejected.
	const spell_tooltip_numbers heal_first =
		scan_outcome_set({band(1, game::outcome_kind::heal, 4, 12, 0),
		                  band(2, game::outcome_kind::damage, 30, 40, 0)});
	check(heal_first.magnitude_min == 4 && heal_first.magnitude_max == 12,
	      "spell tooltip: a heal at the lower ordinal wins over a damage row below it");
	const spell_tooltip_numbers damage_first =
		scan_outcome_set({band(1, game::outcome_kind::damage, 30, 40, 0),
		                  band(2, game::outcome_kind::heal, 4, 12, 0)});
	check(damage_first.magnitude_min == 30 && damage_first.magnitude_max == 40,
	      "spell tooltip: a damage row at the lower ordinal wins over a heal below it");
	// The rows handed over in DESCENDING ordinal. "First" has to mean the table's first, not the caller's,
	// or the answer would depend on the order SQLite happened to return - which no test of a sorted input
	// can see.
	const spell_tooltip_numbers unordered =
		scan_outcome_set({band(2, game::outcome_kind::heal, 4, 12, 0),
		                  band(1, game::outcome_kind::damage, 30, 40, 0)});
	check(unordered.magnitude_min == 30,
	      "spell tooltip: the walk orders by `ordinal`, so the caller's row order cannot change it");

	// --- THE ONE HOP, WHICH IS THE WHOLE SECOND HALF OF THIS TEST ---
	//
	// Poison Cloud's exact authored shape (world.db 0094): its own set holds ONE place_field row with a
	// 30 s lifetime naming a payload set; the payload holds the 1-6 band a body in the cloud takes each
	// tick plus the 8 s venom it leaves behind. Four numbers that a careless read confuses pairwise, so
	// each is asserted against the wrong one it would be mistaken for.
	constexpr int spell_set = 37;
	constexpr int payload_set = 43;
	constexpr int field_lifetime_ms = 30000;
	constexpr int venom_ms = 8000;
	std::map<int, std::vector<hb::shared::db::row>> authored;
	authored[spell_set] = {outcome(1, game::outcome_kind::place_field,
	                               {{"duration_ms", field_lifetime_ms},
	                                {"tick_ms", 1000},
	                                {"field_shape", 1},
	                                {"field_outcome_set_id", payload_set},
	                                {"magnitude_min", 99},
	                                {"magnitude_max", 99}})};
	authored[payload_set] = {band(1, game::outcome_kind::damage, 1, 6, 0),
	                         outcome(2, game::outcome_kind::apply_status, {{"duration_ms", venom_ms}})};
	const std::unordered_map<int, spell_tooltip_numbers> projected = project_spell_tooltips(authored);
	const spell_tooltip_numbers& cloud = projected.at(spell_set);
	check(cloud.has_field && cloud.field_duration_ms == field_lifetime_ms,
	      "spell tooltip: the field's LIFETIME is the place_field row's own duration_ms");
	check(cloud.field_damage_min == 1 && cloud.field_damage_max == 6,
	      "spell tooltip: the field band is the PAYLOAD set's, not the placing row's own 99");
	check(cloud.status_ms == 0,
	      "spell tooltip: the payload's 8 s venom is not the placing spell's status duration");
	check(cloud.field_duration_ms != venom_ms,
	      "spell tooltip: the 30 s lifetime and the 8 s venom are never the same number");
	check(!cloud.has_magnitude && cloud.magnitude_min == 0 && cloud.magnitude_max == 0,
	      "spell tooltip: a field spell's headline band stays 0, so {damage_min} binds only per-cast");

	// THE REFERENCE POINTS BOTH WAYS, which is what makes the two passes necessary. A payload set with a
	// HIGHER id than the set naming it is walked after it, so a single-pass projection would copy a band
	// that had not been scanned yet - and would silently answer 0.
	std::map<int, std::vector<hb::shared::db::row>> backward;
	backward[9] = {outcome(1, game::outcome_kind::place_field,
	                       {{"duration_ms", 12000}, {"field_shape", 1}, {"field_outcome_set_id", 2}})};
	backward[2] = {band(1, game::outcome_kind::damage, 2, 8, 0)};
	const std::unordered_map<int, spell_tooltip_numbers> resolved_backward =
		project_spell_tooltips(backward);
	check(resolved_backward.at(9).field_damage_min == 2 && resolved_backward.at(9).field_damage_max == 8,
	      "spell tooltip: a payload set with a LOWER id than its placer resolves");
	std::map<int, std::vector<hb::shared::db::row>> forward;
	forward[2] = {outcome(1, game::outcome_kind::place_field,
	                      {{"duration_ms", 12000}, {"field_shape", 1}, {"field_outcome_set_id", 9}})};
	forward[9] = {band(1, game::outcome_kind::damage, 2, 8, 0)};
	const std::unordered_map<int, spell_tooltip_numbers> resolved_forward = project_spell_tooltips(forward);
	check(resolved_forward.at(2).field_damage_min == 2 && resolved_forward.at(2).field_damage_max == 8,
	      "spell tooltip: a payload set with a HIGHER id than its placer resolves (the two-pass case)");

	// A DANGLING REFERENCE. The boot validator drops such a row with a warning, so the cache must simply
	// answer nothing rather than fault - and the duration must still be honest, because the row's lifetime
	// is on the row itself and does not depend on the reference at all.
	std::map<int, std::vector<hb::shared::db::row>> dangling;
	dangling[1] = {outcome(1, game::outcome_kind::place_field,
	                       {{"duration_ms", 5000}, {"field_shape", 1}, {"field_outcome_set_id", 404}})};
	const std::unordered_map<int, spell_tooltip_numbers> resolved_dangling =
		project_spell_tooltips(dangling);
	const spell_tooltip_numbers& orphan = resolved_dangling.at(1);
	check(orphan.field_damage_min == 0 && orphan.field_damage_max == 0 && orphan.field_duration_ms == 5000,
	      "spell tooltip: a payload reference to a set that is not there yields no band and no crash");

	// --- THE LAST HOP: THE BYTES A CLIENT ACTUALLY PARSES ---
	//
	// The three field numbers are APPENDED, so this pins them at their real offsets and asserts the row's
	// exact byte count. The count is the number the other side must parse and is written down here for the
	// same reason the status blob's is: on 2026-09-08 a widening that landed on one side only ran the
	// reader off the end, parse returned {}, and a catalogue went to zero rows with no error anywhere. A
	// round trip alone cannot see that, because both halves of it move together.
	spell_cache_row wire;
	wire.id = 37;
	wire.spell_name = "poison_cloud";
	wire.display_id = "fog_green";
	wire.tooltip_damage_min = 11;
	wire.tooltip_damage_max = 22;
	wire.tooltip_status_ms = 4000;
	wire.tooltip_field_duration_ms = field_lifetime_ms;
	wire.tooltip_field_damage_min = 1;
	wire.tooltip_field_damage_max = 6;
	wire.circle = 5;
	wire.tick_count = 1;
	const std::vector<std::uint8_t> blob = serialize_spells_blob({wire});
	// u16 row count, then per row: 21 u16 (id + the eight requirement/classification fields + the eleven
	// timing/geometry fields + tooltip_status_ms), two length-prefixed strings, 6 i32 (mana, learn, the
	// headline pair, the field pair) and 1 u32 (the field lifetime).
	constexpr std::size_t row_u16_count = 21;
	constexpr std::size_t row_i32_count = 6;
	const std::size_t expected_bytes = sizeof(std::uint16_t) + row_u16_count * sizeof(std::uint16_t) +
	                                   row_i32_count * sizeof(std::int32_t) + sizeof(std::uint32_t) +
	                                   sizeof(std::uint16_t) + wire.spell_name.size() +
	                                   sizeof(std::uint16_t) + wire.display_id.size();
	check(blob.size() == expected_bytes,
	      "spell blob: one row is exactly the byte layout the client must parse");
	const std::vector<spell_cache_row> parsed = parse_spells_blob(blob);
	check(parsed.size() == 1, "spell blob: one row in, one row out");
	if (parsed.size() == 1)
	{
		check(parsed.front().tooltip_field_duration_ms == wire.tooltip_field_duration_ms &&
		          parsed.front().tooltip_field_damage_min == wire.tooltip_field_damage_min &&
		          parsed.front().tooltip_field_damage_max == wire.tooltip_field_damage_max,
		      "spell blob: all three field tooltip numbers survive the round trip");
		check(parsed.front().id == wire.id && parsed.front().spell_name == wire.spell_name &&
		          parsed.front().display_id == wire.display_id && parsed.front().circle == wire.circle &&
		          parsed.front().tick_count == wire.tick_count &&
		          parsed.front().tooltip_damage_min == wire.tooltip_damage_min &&
		          parsed.front().tooltip_damage_max == wire.tooltip_damage_max &&
		          parsed.front().tooltip_status_ms == wire.tooltip_status_ms,
		      "spell blob: every field ahead of the three keeps the offset it had");
	}

	return check.ok();
}
#endif

} // namespace hb::shared::net
