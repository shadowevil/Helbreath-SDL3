#include "spell_service.h"

#include "shared/db/cell_readers.h"
#include "shared/game/localization.h"
#include "shared/game/spell.h"
#include "shared/util/log.h"

#include <algorithm>
#include <map>
#include <utility>

namespace hb::server
{

namespace
{

using hb::shared::db::cell_int;
using hb::shared::db::cell_real;
using hb::shared::db::cell_text;

namespace game = hb::shared::game;

// The BOOT VALIDATOR for one outcome row: does its kind carry the reference and the numbers it needs?
// This is the gate the schema cannot express - SQLite has no upper-bound CHECK on the enum columns (see
// migration 0055's header for why), so a kind that is out of range, or one whose typed reference is
// missing, is caught here. A bad row is DROPPED and logged rather than resolving something wrong.
// Returns the reason it is invalid, or an empty view when the row is sound.
[[nodiscard]] std::string_view outcome_fault(const spell_outcome_def& outcome)
{
	switch (static_cast<game::outcome_kind>(outcome.kind))
	{
	case game::outcome_kind::none:
		return "kind 'none' does nothing";
	case game::outcome_kind::damage:
	case game::outcome_kind::heal:
		if (outcome.magnitude_max <= 0)
		{
			return "a damage/heal outcome with no magnitude";
		}
		return {};
	case game::outcome_kind::apply_status:
		if (outcome.status_effect_id == 0)
		{
			return "apply_status without a status_effect_id";
		}
		if (outcome.duration_ms <= 0)
		{
			return "apply_status without a duration";
		}
		return {};
	case game::outcome_kind::remove_status:
		if (outcome.status_effect_id == 0)
		{
			return "remove_status without a status_effect_id";
		}
		return {};
	case game::outcome_kind::restore_pool:
	case game::outcome_kind::drain_pool:
		// THE POOL SELECTOR IS MANDATORY for these two and only these two. A row that leaves it at the
		// column default names no vital, so it would move nothing at cast time while looking authored -
		// which is exactly the silent nothing this validator exists to turn into a boot warning.
		switch (static_cast<game::stat_pool>(outcome.pool))
		{
		case game::stat_pool::none:
			return "restore_pool/drain_pool without a pool (spell_outcomes.pool is still 0)";
		case game::stat_pool::hp:
		case game::stat_pool::mp:
		case game::stat_pool::sp:
			break;
		default:
			return "restore_pool/drain_pool names an unknown pool code";
		}
		if (outcome.magnitude_max <= 0)
		{
			return "a restore_pool/drain_pool outcome with no magnitude";
		}
		return {};
	case game::outcome_kind::create_item:
		if (outcome.item_id == 0)
		{
			return "create_item without an item_id";
		}
		if (outcome.quantity <= 0)
		{
			return "create_item without a quantity";
		}
		return {};
	case game::outcome_kind::summon:
		if (outcome.creature_id == 0)
		{
			return "summon without a creature_id";
		}
		return {};
	case game::outcome_kind::satiate_hunger:
		return "satiate_hunger is an ITEM outcome - no spell feeds you";
	case game::outcome_kind::teleport:
	case game::outcome_kind::resurrect:
		return {}; // shape-valid; the resolver refuses the kinds it has not implemented yet
	default:
		return "unknown outcome kind";
	}
}

} // namespace

bool spell_service::load(hb::shared::db::database& world)
{
	m_spells.clear();
	m_by_name.clear();
	m_statuses.clear();

	// the status catalog first - an outcome referencing a status that is not here is a dangling row, and
	// SQLite's foreign key already forbids it, so this is only ever a completeness check for the resolver.
	//
	// SELECT * rather than a named column list: naming a column a not-yet-migrated world.db lacks makes
	// the whole statement fail, which would empty the catalog rather than lose one field. The cost of that
	// tolerance is that an ABSENT column is indistinguishable from a zero at the call site - so the three
	// aura columns are checked for PRESENCE on the first row and named individually in a boot warning,
	// because "every shield grants +0 defence" is precisely the silent nothing bug 0018 is about.
	bool status_columns_checked = false;
	for (const hb::shared::db::row& record : world.select("status_effects", {}, {}))
	{
		if (!status_columns_checked)
		{
			status_columns_checked = true;
			for (const char* column : {"defense_bonus", "magic_damage_pct", "display_id"})
			{
				if (record.find(column) == record.end())
				{
					log::warning("spells: world.db status_effects has no '{}' column - every status reads "
					             "it as its default and the aura wave is inert until the migration that "
					             "adds it is applied (design/plans/spells.md 4.39)",
					             column);
				}
			}
		}
		status_effect_definition status;
		status.id = static_cast<int>(cell_int(record, "id"));
		status.internal_name = cell_text(record, "internal_name");
		status.positive = cell_int(record, "positive") != 0;
		status.exclusive_group = static_cast<int>(cell_int(record, "exclusive_group"));
		status.reapply_policy = static_cast<int>(cell_int(record, "reapply_policy"));
		status.max_stacks = std::max(1, static_cast<int>(cell_int(record, "max_stacks")));
		status.default_tick_ms = static_cast<int>(cell_int(record, "default_tick_ms"));
		status.blocks_move = cell_int(record, "blocks_move") != 0;
		status.blocks_attack = cell_int(record, "blocks_attack") != 0;
		status.blocks_cast = cell_int(record, "blocks_cast") != 0;
		status.blocks_pickup = cell_int(record, "blocks_pickup") != 0;
		status.speed_scale_pct = std::max(1, static_cast<int>(cell_int(record, "speed_scale_pct")));
		status.damage_floor_hp = static_cast<int>(cell_int(record, "damage_floor_hp"));
		status.defense_bonus = static_cast<int>(cell_int(record, "defense_bonus"));
		status.display_id = cell_text(record, "display_id");
		// THE ONE COLUMN THAT MUST NOT DEFAULT TO ZERO. An absent column reads as 0, and 0 here means
		// "takes 0% of incoming spell damage" - blanket immunity for anything carrying any status. So an
		// absent column is repaired to `unchanged` rather than trusted, and a present one is clamped into
		// range: an out-of-range value is authoring, not a schema fault, and the CHECK may not exist yet.
		const bool has_magic_pct = record.find("magic_damage_pct") != record.end();
		const int authored_magic_pct = has_magic_pct
			                               ? static_cast<int>(cell_int(record, "magic_damage_pct"))
			                               : game::magic_damage_pct_unchanged;
		status.magic_damage_pct = std::clamp(authored_magic_pct, game::magic_damage_pct_immune,
		                                     game::magic_damage_pct_unchanged);
		if (authored_magic_pct != status.magic_damage_pct)
		{
			// SAID OUT LOUD, because the schema deliberately carries no upper-bound CHECK on this column
			// (world.db 0061, so a future vulnerability status can author 150 without a table rebuild) -
			// which means the only thing stopping an above-100 value from becoming an undesigned damage
			// AMPLIFIER is this clamp. A silent clamp would be authored content that looks wired and is
			// not, which is exactly design/bugs/0018's shape. Amplification is a mechanic, not a number:
			// it needs a decision before it needs a row.
			log::warning("spells: status '{}' (id {}) authors magic_damage_pct {} - clamped to {}. Only "
			             "MITIGATION is implemented ({}..{}); a value above {} would be an amplifier and "
			             "no such mechanic exists yet (design/plans/spells.md 4.39)",
			             status.internal_name, status.id, authored_magic_pct, status.magic_damage_pct,
			             game::magic_damage_pct_immune, game::magic_damage_pct_unchanged,
			             game::magic_damage_pct_unchanged);
		}
		m_statuses.emplace(status.id, std::move(status));
	}

	// the outcome rows, grouped by set. Sorted by (ordinal, id) so the apply ORDER is deterministic and
	// matches the order a reader of the table sees - the ordinal is not unique (rows in one roll_group
	// deliberately share one), so the id is the tie-break.
	std::map<int, std::vector<spell_outcome_def>> outcomes_by_set;
	std::size_t dropped_outcomes = 0;
	bool outcome_columns_checked = false;
	for (const hb::shared::db::row& record : world.select("spell_outcomes", {}, {}))
	{
		// PRESENCE, NOT VALUE - the same check the status columns above need, and for the same reason: this
		// is a SELECT *, so a column the migration has not added yet is simply absent from the row and
		// cell_int reads it as 0. For emits_beats a 0 means "never drawn", so trusting the reader on an
		// unmigrated world.db would make EVERY spell in the catalogue invisible at once. Checked on the
		// first row only; a table's column set does not vary between its rows.
		if (!outcome_columns_checked)
		{
			outcome_columns_checked = true;
			if (record.find("emits_beats") == record.end())
			{
				log::warning("spells: world.db spell_outcomes has no 'emits_beats' column - every outcome "
				             "is treated as DRAWN (the visible default) and a splash authored to be unseen "
				             "will still draw until world.db migration 0063 is applied "
				             "(design/plans/spells.md 4.42)");
			}
		}
		spell_outcome_def outcome;
		outcome.id = static_cast<int>(cell_int(record, "id"));
		outcome.ordinal = static_cast<int>(cell_int(record, "ordinal"));
		outcome.kind = static_cast<int>(cell_int(record, "kind"));
		outcome.target = static_cast<int>(cell_int(record, "target"));
		outcome.pool = static_cast<int>(cell_int(record, "pool")); // migration 0058; 0 = none
		outcome.radius = static_cast<int>(cell_int(record, "radius"));
		outcome.chance_pct = static_cast<int>(cell_int(record, "chance_pct"));
		outcome.roll_group = static_cast<int>(cell_int(record, "roll_group"));
		outcome.roll_weight = static_cast<int>(cell_int(record, "roll_weight"));
		outcome.magnitude_min = static_cast<int>(cell_int(record, "magnitude_min"));
		outcome.magnitude_max = static_cast<int>(cell_int(record, "magnitude_max"));
		outcome.magnitude_bonus = static_cast<int>(cell_int(record, "magnitude_bonus"));
		outcome.scale_stat = static_cast<int>(cell_int(record, "scale_stat"));
		outcome.scale_floor = static_cast<int>(cell_int(record, "scale_floor"));
		outcome.scale_percent_per = cell_real(record, "scale_percent_per");
		outcome.duration_ms = static_cast<int>(cell_int(record, "duration_ms"));
		outcome.tick_ms = static_cast<int>(cell_int(record, "tick_ms"));
		outcome.item_id = static_cast<int>(cell_int(record, "item_id"));                 // NULL reads as 0
		outcome.status_effect_id = static_cast<int>(cell_int(record, "status_effect_id")); // NULL reads as 0
		outcome.creature_id = static_cast<int>(cell_int(record, "creature_id"));           // NULL reads as 0
		outcome.quantity = std::max(1, static_cast<int>(cell_int(record, "quantity")));
		outcome.grants_experience = cell_int(record, "grants_experience") != 0;
		// migration 0063. ABSENT reads as DRAWN, never as hidden - the fallback is deliberately the noisy
		// side of the fault (spells.md 4.42), and the boot warning above names the column once.
		outcome.emits_beats = record.find("emits_beats") == record.end() ||
		                      cell_int(record, "emits_beats") != 0;

		const std::string_view fault = outcome_fault(outcome);
		if (!fault.empty())
		{
			log::warning("spells: outcome {} (set {}, ordinal {}) dropped - {}", outcome.id,
			             cell_int(record, "set_id"), outcome.ordinal, fault);
			++dropped_outcomes;
			continue;
		}
		if (outcome.status_effect_id != 0 && m_statuses.find(outcome.status_effect_id) == m_statuses.end())
		{
			log::warning("spells: outcome {} names status_effect {} which is not in the catalog - dropped",
			             outcome.id, outcome.status_effect_id);
			++dropped_outcomes;
			continue;
		}
		outcomes_by_set[static_cast<int>(cell_int(record, "set_id"))].push_back(std::move(outcome));
	}
	for (auto& [set_id, list] : outcomes_by_set)
	{
		std::sort(list.begin(), list.end(), [](const spell_outcome_def& a, const spell_outcome_def& b)
		{
			return a.ordinal != b.ordinal ? a.ordinal < b.ordinal : a.id < b.id;
		});
		// THE WEIGHTED PICK-ONE, checked as a GROUP rather than per row - the one shape the row-at-a-time
		// validator above cannot see. A non-zero roll_group whose members all carry roll_weight 0 can never
		// pick a winner, so every one of its outcomes is silently skipped at cast time; the rows are
		// individually legal (the CHECK allows 0) and only the group is wrong. Rows are KEPT - dropping them
		// would not make the spell work either - and the fault is named at boot instead.
		std::map<int, int> group_weight;
		for (const spell_outcome_def& outcome : list)
		{
			if (outcome.roll_group != 0)
			{
				group_weight[outcome.roll_group] += std::max(0, outcome.roll_weight);
			}
		}
		for (const auto& [group, weight] : group_weight)
		{
			if (weight <= 0)
			{
				log::warning("spells: outcome set {} roll_group {} has no positive roll_weight - none of its "
				             "outcomes can ever be picked",
				             set_id, group);
			}
		}
	}

	bool spell_columns_checked = false;
	for (const hb::shared::db::row& record : world.select("spells", {}, {}))
	{
		// PRESENCE, NOT VALUE - the same first-row check the status and outcome columns above need, and for
		// the same reason: this is a SELECT *, so a column the migration has not added yet is simply absent
		// and cell_int reads it as 0. A 0 beat_step_ms is a LEGAL authoring choice (no ramp at all), so the
		// reader cannot tell "not migrated" from "authored flat" - which would silently collapse every
		// spell's schedule to one instant and take the sweep out of Blizzard without a word.
		if (!spell_columns_checked)
		{
			spell_columns_checked = true;
			if (record.find("beat_step_ms") == record.end())
			{
				log::warning("spells: world.db spells has no 'beat_step_ms' column - every spell keeps the "
				             "OLD {} ms/tile ramp, so bolts stay slow and Blizzard's picture stays compressed "
				             "until world.db migration 0066 is applied (design/plans/spells.md 4.45)",
				             spell_beat_step_fallback_ms);
			}
		}
		spell_definition spell;
		spell.id = static_cast<int>(cell_int(record, "id"));
		spell.spell_name = cell_text(record, "spell_name");
		spell.display_id = cell_text(record, "display_id");
		spell.outcome_set_id = static_cast<int>(cell_int(record, "outcome_set_id")); // NULL reads as 0
		spell.behaviour = static_cast<int>(cell_int(record, "behaviour"));
		spell.target_kind = static_cast<int>(cell_int(record, "target_kind"));
		spell.area_shape = static_cast<int>(cell_int(record, "area_shape"));
		spell.element = static_cast<int>(cell_int(record, "element"));
		spell.category = static_cast<int>(cell_int(record, "category"));
		spell.required_int = static_cast<int>(cell_int(record, "required_int"));
		spell.required_level = static_cast<int>(cell_int(record, "required_level"));
		spell.mana_cost = static_cast<int>(cell_int(record, "mana_cost"));
		spell.circle = static_cast<int>(cell_int(record, "circle"));
		spell.learnable = cell_int(record, "learnable") != 0;
		spell.buyable = cell_int(record, "buyable") != 0;
		spell.learn_cost = static_cast<int>(cell_int(record, "learn_cost"));
		spell.cast_ms = static_cast<int>(cell_int(record, "cast_ms"));
		spell.cooldown_ms = static_cast<int>(cell_int(record, "cooldown_ms"));
		spell.duration_ms = static_cast<int>(cell_int(record, "duration_ms"));
		// THE BEAT RAMP (migration 0066). An ABSENT column falls back to the 1999 cadence rather than to the
		// reader's 0, because 0 means "no ramp" here and would be indistinguishable from an unmigrated
		// database; the boot warning above names the column once. A PRESENT value is clamped, because the
		// schema deliberately carries no upper-bound CHECK (the same reason as magic_damage_pct: adding one
		// to an existing column needs a table rebuild) - so this clamp is the only thing standing between an
		// authored typo and a schedule the wire cannot state.
		const bool has_beat_step = record.find("beat_step_ms") != record.end();
		const int authored_beat_step_ms = has_beat_step
			                                  ? static_cast<int>(cell_int(record, "beat_step_ms"))
			                                  : spell_beat_step_fallback_ms;
		spell.beat_step_ms = std::clamp(authored_beat_step_ms, 0, max_beat_offset_ms);
		if (authored_beat_step_ms != spell.beat_step_ms)
		{
			log::warning("spells: '{}' (id {}) authors beat_step_ms {} - clamped to {}. The ramp rides the "
			             "wire as spell_beat.offset_ms, a u16, so a step outside 0..{} cannot describe even "
			             "a one-tile schedule (design/plans/spells.md 4.45)",
			             spell.spell_name, spell.id, authored_beat_step_ms, spell.beat_step_ms,
			             max_beat_offset_ms);
		}
		// THE CAST-RANGE FLOOR, applied at load so every gate downstream reads one already-floored number.
		// A spell reaches at least as far as the player can see; the column stays meaningful for a spell
		// deliberately shorter than that. See hb::shared::game::spell_view_range_tiles - and note that
		// cache_service.cpp floors the CLIENT'S copy with the same constant, because a gate and a book
		// that disagree about range is the same fault a live mana edit produced on 2026-09-06.
		spell.cast_range_tiles = std::max(static_cast<int>(cell_int(record, "cast_range_tiles")),
		                                  hb::shared::game::spell_view_range_tiles);
		spell.area_x_tiles = static_cast<int>(cell_int(record, "area_x_tiles"));
		spell.area_y_tiles = static_cast<int>(cell_int(record, "area_y_tiles"));
		spell.line_start_tiles = static_cast<int>(cell_int(record, "line_start_tiles"));
		spell.line_length_tiles = static_cast<int>(cell_int(record, "line_length_tiles"));
		spell.line_width_tiles = static_cast<int>(cell_int(record, "line_width_tiles"));
		spell.tick_count = std::max(1, static_cast<int>(cell_int(record, "tick_count")));
		spell.tick_interval_ms = static_cast<int>(cell_int(record, "tick_interval_ms"));
		spell.hits_per_tick = std::max(1, static_cast<int>(cell_int(record, "hits_per_tick")));
		spell.max_hits_per_target_per_tick =
			static_cast<int>(cell_int(record, "max_hits_per_target_per_tick"));
		spell.max_hits_per_target_total = static_cast<int>(cell_int(record, "max_hits_per_target_total"));
		spell.retarget_each_tick = cell_int(record, "retarget_each_tick") != 0;
		spell.can_target_self = cell_int(record, "can_target_self") != 0;
		spell.can_target_friendly = cell_int(record, "can_target_friendly") != 0;
		spell.can_target_enemy = cell_int(record, "can_target_enemy") != 0;
		spell.requires_wand = cell_int(record, "requires_wand") != 0;

		if (spell.spell_name.empty())
		{
			log::warning("spells: id {} has no internal name - skipped", spell.id);
			continue;
		}
		const auto set = outcomes_by_set.find(spell.outcome_set_id);
		if (set != outcomes_by_set.end())
		{
			spell.outcomes = set->second;
		}
		else if (spell.outcome_set_id != 0)
		{
			log::warning("spells: '{}' names outcome set {} which has no surviving rows - it will cast nothing",
			             spell.spell_name, spell.outcome_set_id);
		}
		// An `unimplemented` behaviour is deliberately KEPT rather than dropped: it is a legitimate seeded
		// state (the cast gate refuses it, the book greys it), and dropping it would hide the spell from
		// the client cache and make an authored-but-unbuilt spell invisible instead of visibly disabled.
		if (spell.behaviour == static_cast<int>(game::spell_behaviour::unimplemented))
		{
			log::info("spells: '{}' (id {}) has no resolver yet - castable = no", spell.spell_name, spell.id);
		}
		m_by_name.emplace(spell.spell_name, spell.id);
		m_spells.emplace(spell.id, std::move(spell));
	}

	// attach the localized text from the UNIFIED localization table, routing only the 'spell' namespace
	// (the item/effect/creature/... rows belong to their own loaders). Keys are '<identifier>.<entity>.
	// <field>' and internal names carry no dots, so the key splits at its first + last dot.
	namespace loc = game::localization;
	std::size_t strings = 0;
	for (const hb::shared::db::row& record : world.select("localization", {}, {}))
	{
		const std::string key = cell_text(record, "key");
		const std::size_t first = key.find('.');
		const std::size_t last = key.rfind('.');
		if (first == std::string::npos || last == first)
		{
			continue; // item_service already warns about a malformed key; do not warn twice
		}
		if (std::string_view(key.c_str(), first) != loc::ns_spell)
		{
			continue;
		}
		const std::string entity = key.substr(first + 1, last - first - 1);
		const std::string_view field(key.c_str() + last + 1, key.size() - last - 1);
		const auto id = m_by_name.find(entity);
		if (id == m_by_name.end())
		{
			log::warning("localization: no spell definition for '{}' (skipped)", key);
			continue;
		}
		spell_definition& spell = m_spells.at(id->second);
		std::string locale = cell_text(record, "locale");
		std::string text = cell_text(record, "text");
		if (field == loc::field_name)
		{
			spell.names.emplace(std::move(locale), std::move(text));
			++strings;
		}
		else if (field == loc::field_description)
		{
			spell.descriptions.emplace(std::move(locale), std::move(text));
			++strings;
		}
	}

	log::info("spells: loaded {} spell(s), {} status(es), {} localized string(s){}", m_spells.size(),
	          m_statuses.size(), strings,
	          dropped_outcomes != 0 ? " - SOME OUTCOME ROWS WERE DROPPED (see the warnings above)" : "");
	return true;
}

const spell_definition* spell_service::definition_of(int spell_id) const
{
	const auto found = m_spells.find(spell_id);
	return found != m_spells.end() ? &found->second : nullptr;
}

const spell_definition* spell_service::definition_of_name(std::string_view spell_name) const
{
	const auto found = m_by_name.find(std::string(spell_name));
	return found != m_by_name.end() ? definition_of(found->second) : nullptr;
}

const status_effect_definition* spell_service::status_of(int status_effect_id) const
{
	const auto found = m_statuses.find(status_effect_id);
	return found != m_statuses.end() ? &found->second : nullptr;
}

} // namespace hb::server
