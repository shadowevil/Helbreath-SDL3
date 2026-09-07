#pragma once

#include "shared/db/database.h"
#include "shared/game/spell.h"

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

// THE BEAT RAMP'S PRE-MIGRATION FALLBACK, in milliseconds per TILE of distance from the caster: the 1999
// client's own controller cadence, eight frames at 80 ms (reference/original/Client/Game.cpp:15287, case
// 191). This is what a world.db that predates spells.beat_step_ms ramps at.
//
// IT IS NOT THE COLUMN'S DEFAULT, and the difference is deliberate. The column defaults to 40 (user's
// number, 2026-09-06); this constant stays at the OLD 80 so an unmigrated database keeps behaving exactly
// as it did rather than silently picking up the new tuning. Loud and old beats quiet and new - the boot
// warning in the loader is how the gap gets noticed.
//
// The ramp is per-spell (design/plans/spells.md 4.45) because one shared number was doing two unrelated
// jobs: a SWEEP CADENCE for a corridor spell, and for a single-tile direct spell the entire arrival time.
// Nothing overrides the column today - at 40 the bolts land within 4% of their authored speed_tiles and
// Blizzard's wire span (440 ms) falls under its authored storm (483 ms), so the client stops compressing
// the picture and no per-row value is needed. The column exists for tunability, not for a current
// disagreement.
inline constexpr int spell_beat_step_fallback_ms = 80;
// The largest beat offset the WIRE can state: hb::shared::net::spell_beat::offset_ms is a u16. Derived
// rather than written out, because it is that field's ceiling and nothing else - if the field ever widens,
// this follows it. An authored beat_step_ms is clamped to it at load: a value above this cannot describe
// even a ONE-tile ramp, so it is authoring nonsense rather than a schedule.
inline constexpr int max_beat_offset_ms = std::numeric_limits<std::uint16_t>::max();

// One entry of a spell's outcome set (world.db spell_outcomes): what actually happens, to whom, for how
// much. Named, typed fields rather than value1..valueN - the 1999 file gave m_sValue4 eight incompatible
// meanings and nothing in the data said which applied.
//
// `radius` is what the RESOLVER reads to find targets. It is deliberately NOT the same number as
// spells.area_x_tiles / area_y_tiles, which are the CLIENT's ground preview and never reach this side of
// the code (design/plans/spells.md 4.32 - two columns both carry an area and they are not interchangeable).
struct spell_outcome_def
{
	int id = 0;
	int ordinal = 0;         // apply order, low to high. LOAD-BEARING: damage lands before a freeze, so a
	                         // target the corridor kills is not left as a frozen corpse.
	int kind = 0;            // hb::shared::game::outcome_kind
	int target = 0;          // hb::shared::game::outcome_target
	int pool = 0;            // hb::shared::game::stat_pool - WHICH vital restore_pool / drain_pool moves.
	                         // Read by those two kinds ONLY; `heal` is HP-only and ignores it (spells.md 4.38).
	int radius = 0;          // tiles, for the two area targets; 0 = the single tile
	int chance_pct = 100;    // rolled PER TARGET (the original's per-target resistance roll inside the loop)
	int roll_group = 0;      // 0 = always applies; a non-zero group is one weighted pick-one, resolved ONCE
	                         // per cast in resolve_spell_cast - the loser is never scheduled, so it
	                         // contributes no application AND no beat (its visual would be a lie)
	int roll_weight = 1;     // relative weight inside roll_group; 0 = never picked
	// magnitude as a plain RANGE, never dice: data declares the range, CODE owns the curve. The bonus is
	// SEPARATE because scaling multiplies the roll and the bonus is a guaranteed floor it must not multiply.
	int magnitude_min = 0;
	int magnitude_max = 0;
	int magnitude_bonus = 0;
	int scale_stat = 0;      // hb::shared::game::stat_code (MAG is the potency stat, never INT)
	int scale_floor = 0;     // points at or below this contribute nothing
	double scale_percent_per = 0.0; // + this % of the ROLL per point above the floor
	int duration_ms = 0;     // how long THIS entry's status lasts
	int tick_ms = 0;         // makes it periodic
	int item_id = 0;         // 0 = none (NULL in the table)
	int status_effect_id = 0;
	int creature_id = 0;
	int quantity = 1;
	bool grants_experience = false; // 1999 paid experience for the AIMED roll only, never for splash
	// WHETHER THIS OUTCOME IS DRAWN (spells.md 4.42). The visual is still DERIVED from the damage data
	// (4.33); this is the one thing an outcome may now say about itself - "apply me, do not draw me". 0
	// emits no beat and therefore no projectile, while the damage, the caps, the chance roll and the
	// spell_hit readout all run exactly as they would with 1.
	//
	// It exists because the derivation has no other way to express a narrow animation over a wider
	// payload: Energy Bolt's radius-1 splash is nine tiles and drew nine bolts for a spell the user
	// describes as a single cast. It is PRESENTATION ONLY and must never gate application.
	//
	// DEFAULTS TO TRUE, including when the column is absent - an outcome that silently stopped drawing is
	// far harder to diagnose than one that draws too much, so the failure is toward the visible side.
	bool emits_beats = true;
};

// One spell (world.db spells + its outcome set): everything needed to decide whether a cast may happen,
// what it costs, how it sequences, and what it then does. Nothing about what it LOOKS like - that is the
// client's data/spells.json, reached through display_id, which the server never validates.
struct spell_definition
{
	// An ARBITRARY primary key, NOT the 1999 magic number (spells.md 4.40; world.db migration 0060 reseeds
	// the table onto auto-increment, so Blizzard's 91 became 7 and nothing joins on either). Nothing in this
	// server may hardcode one. It is stable only in the sense that the wire and the client cache carry it
	// between a reseed and the next; the durable key for a spell is its `spell_name`, which is what
	// player.db character_spells stores.
	int id = 0;
	std::string spell_name;     // canonical internal name, lowercase (localization key + raw fallback)
	std::string display_id;     // client display catalog key; VISUAL ONLY
	int outcome_set_id = 0;     // 0 = the cast does nothing yet

	int behaviour = 0;          // hb::shared::game::spell_behaviour - which resolver runs
	int target_kind = 0;        // hb::shared::game::spell_target
	int area_shape = 0;         // hb::shared::game::spell_area
	int element = 0;            // hb::shared::game::damage_element
	int category = 0;           // hb::shared::game::spell_category

	int required_int = 0;       // INT gates LEARNING; this is the cast-time backstop
	int required_level = 0;
	int mana_cost = 0;
	int circle = 0;
	bool learnable = true;
	bool buyable = false;
	int learn_cost = 0;

	int cast_ms = 0;            // wind-up; the caster is rooted for it
	int cooldown_ms = 0;
	int duration_ms = 0;        // how long a FIELD this spell places persists (0 for a plain cast)
	// THE BEAT RAMP, per spell (world.db migration 0066; design/plans/spells.md 4.45). Milliseconds of
	// schedule per tile of distance from the caster, so a tile `reach` away is due at reach * this.
	//
	// It is the one number the DAMAGE DEADLINE is computed from, which is what settles the ownership
	// question this column was deferred over: the client's authored `speed_tiles` is display data and
	// stays the authority only for local, display-only casts that have no beat. Here the server is the
	// truth, and the client fits its picture to the schedule rather than the other way round.
	//
	// 0 is a legitimate authoring choice - no ramp, the whole footprint at offset 0 - and reproduces the
	// single instant resolution that shipped before the beat schedule existed.
	int beat_step_ms = spell_beat_step_fallback_ms;

	int cast_range_tiles = 0;
	int area_x_tiles = 0;       // the CLIENT's ground-preview half-extents. NEVER read to resolve.
	int area_y_tiles = 0;
	int line_start_tiles = 0;   // first line step resolved
	int line_length_tiles = 0;  // last line step resolved
	int line_width_tiles = 0;   // half-width around each step (1 = the four-arm plus the original walks)

	int tick_count = 1;         // 1 reproduces 1999 exactly (one instant resolution)
	int tick_interval_ms = 0;
	int hits_per_tick = 1;
	int max_hits_per_target_per_tick = 0; // 0 = uncapped
	int max_hits_per_target_total = 0;    // 0 = uncapped
	bool retarget_each_tick = true;       // resolve the target set FRESH at each tick

	bool can_target_self = false;
	bool can_target_friendly = false;
	bool can_target_enemy = true;
	bool requires_wand = true;

	std::vector<spell_outcome_def> outcomes; // sorted by ordinal, then by id

	// localized text by locale (unified localization table, 'spell.<spell_name>.name' / '.description').
	// Held for the cache path and for logs; NEVER resolved server-side onto the wire.
	std::unordered_map<std::string, std::string> names;
	std::unordered_map<std::string, std::string> descriptions;
};

// One entry of the status catalog (world.db status_effects). The GATE columns are the design move: a row
// that only combines them is DATA and needs no code - blocks_move + blocks_cast IS Paralyze, a bare
// speed_scale_pct of 150 IS the 1999 Frozen, tick + damage_floor_hp IS Poison. Only a gate that is not
// yet a column is CODE.
struct status_effect_definition
{
	int id = 0;
	std::string internal_name;
	bool positive = false;      // 1 = a boon, 0 = an affliction (display + future dispel rules)
	int exclusive_group = 0;    // two statuses sharing a non-zero group cannot coexist
	int reapply_policy = 0;     // hb::shared::game::reapply_policy
	int max_stacks = 1;
	int default_tick_ms = 0;    // 0 = not periodic
	bool blocks_move = false;
	bool blocks_attack = false;
	bool blocks_cast = false;
	bool blocks_pickup = false;
	int speed_scale_pct = 100;  // 150 = acts 50% slower
	int damage_floor_hp = 0;    // 1 = its own ticks never kill (poison's rule)
	// THE FIRST TWO COLUMNS A STATUS MOVES A NUMBER WITH (design/plans/spells.md 4.39). Everything above
	// this line gates an ACTION; these change a COMPUTED VALUE, which is a different kind of column and
	// the reason the milestone that added them was "build the first read".
	//
	// They compose differently on purpose, and the difference is the design: defense_bonus SUMS across
	// every live status (two shields stack, in the same unit as items.defense) while magic_damage_pct
	// MULTIPLIES (two 70% cuts leave 49%, never 40%) - so neither can be pushed past its own limit by
	// piling statuses on, and neither needs a cap of its own to be safe.
	int defense_bonus = 0;      // flat, same unit as items.defense; SUMS across live statuses
	int magic_damage_pct = hb::shared::game::magic_damage_pct_unchanged; // MULTIPLIES; 100 = unchanged
	std::string display_id;     // the AURA art key; VISUAL ONLY, never validated here (like spells.display_id)
};

// Loads the spell catalog, its outcome sets and the shared status catalog from world.db (the static
// authoring layer) and answers lookups. Read-only after load, exactly like item_service / creature_service.
//
// The BOOT VALIDATOR lives here and is the third of the three gates the schema cannot express (the other
// two are the CHECK constraints and the seed generator). SQLite deliberately carries no upper-bound CHECK
// on the enum columns - relaxing one would need a table rebuild - so SEMANTICS are checked here: a row
// whose kind requires a reference it does not carry is DROPPED and logged rather than resolving something
// wrong at cast time. An `unimplemented` behaviour is kept, not dropped: it is a legitimate seeded state
// that the cast gate refuses and the spell book greys.
class spell_service
{
public:
	// Loads world.db spells + spell_outcomes + status_effects, then attaches 'spell.*' text from the
	// unified localization table. Returns false only on a hard failure; an empty catalog is fine (logged).
	[[nodiscard]] bool load(hb::shared::db::database& world);

	[[nodiscard]] const spell_definition* definition_of(int spell_id) const;
	// By internal NAME - the shape player.db character_spells stores (a cross-database reference, matched
	// with a BINARY compare against a lowercase-only column, so a capitalization drift cannot occur).
	[[nodiscard]] const spell_definition* definition_of_name(std::string_view spell_name) const;
	[[nodiscard]] const status_effect_definition* status_of(int status_effect_id) const;

	[[nodiscard]] std::size_t definition_count() const { return m_spells.size(); }
	[[nodiscard]] std::size_t status_count() const { return m_statuses.size(); }

private:
	std::unordered_map<int, spell_definition> m_spells;             // by spells.id
	std::unordered_map<std::string, int> m_by_name;                 // spell_name -> spells.id
	std::unordered_map<int, status_effect_definition> m_statuses;   // by status_effects.id
};

} // namespace hb::server
