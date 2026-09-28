#pragma once

#include "shared/db/database.h"
#include "shared/game/damage.h"
#include "shared/game/spell.h"
#include "shared/util/claude_testing.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::server
{

	// THE BEAT RAMP'S PRE-MIGRATION FALLBACK, in milliseconds per TILE of distance from the caster: the 1999
	// client's own controller cadence, eight frames at 80 ms (working/reference/original/Client/Game.cpp:15287, case
	// 191). This is what a world.db that predates spells.beat_step_ms ramps at.
	//
	// IT IS NOT THE COLUMN'S DEFAULT, and the difference is deliberate. The column defaults to 40 (user's
	// number, 2026-09-06); this constant stays at the OLD 80 so an unmigrated database keeps behaving exactly
	// as it did rather than silently picking up the new tuning. Loud and old beats quiet and new - the boot
	// warning in the loader is how the gap gets noticed.
	//
	// The ramp is per-spell (.claude/design/plans/spells.md 4.45) because one shared number was doing two unrelated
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

	// --- WHAT AN OUTCOME DRAWS (world.db spell_outcomes.emits_beats; .claude/design/plans/spells.md 4.42) ---
	//
	// A separate question from what the outcome DOES, and the only thing an outcome may now say about its own
	// appearance - the visual is otherwise DERIVED from the damage footprint (4.33). None of these four modes
	// changes application by a single tile: the damage, the hit caps, the chance roll, the occupancy graze and
	// the spell_hit readout are identical whichever is authored. They change the PICTURE ONLY.
	//
	// The column exists because the derivation has no other way to express an animation that is narrower than
	// its payload, and there are exactly three shapes of that:
	//
	//   `none`          - the outcome is invisible and something ELSE in the set draws. Energy Bolt's radius-1
	//                     splash: nine damaged tiles, no bolts, because its aimed outcome already drew the one
	//                     bolt the spell is. Useless on an AREA-ONLY spell, whose box is its only outcome - a
	//                     spell set entirely to `none` draws nothing at all.
	//   `per_tile`      - the historical behaviour and every pre-0063 row: one beat per damaged tile. Correct
	//                     for a spell whose picture really is a field of impacts, which is Blizzard's storm.
	//   `single_at_aim` - ONE beat, at the resolved aim tile. The answer for an AREA-ONLY spell that depicts a
	//                     single event over a wide footprint - one gust, one meteor, one quake. Chill Wind is
	//                     two radius-2 outcomes, so `per_tile` drew 25 little gusts and `none` would have
	//                     drawn nothing; this is the mode it needed (user, 2026-09-06).
	//   `direct_only`   - one beat per IMPACT tile, and none on the tiles splashed around them. The picture is
	//                     the outcome's direct set (tile_source::direct, the same flag splash_damage_pct is
	//                     paid off), which on a corridor is exactly its walked spine - ONE tile per step,
	//                     however wide the step is painted.
	//
	// --- WHY `direct_only` EXISTS, WHICH IS THE ONE LINE A FUTURE READER NEEDS (user, 2026-09-08) ---
	//
	// IT ENCODES "ONE THING TRAVELLING ALONG THE LINE" versus "MANY THINGS FALLING ACROSS IT", and that is the
	// distinction the user drew between Earth Shock Wave and Blizzard: *"Blizzard draws correctly because it
	// shows more ice dropping. However Earth Shock Wave is supposed to be a single line of continuously
	// repeated art unlike blizzards."*
	//
	// THE ARTEFACT IT REMOVES IS ARITHMETIC, NOT A BUG. A corridor with a splash `radius` paints a SQUARE of
	// that half-extent at every walked step (world_runtime::collect_line_tiles), so a radius-1 corridor's
	// footprint is a band THREE TILES WIDE - and a beat's offset is Chebyshev distance from the caster, so for
	// an east-running corridor the tiles at y-1, y and y+1 share an offset and arrive in lockstep. Under
	// `per_tile` that is three parallel rows sweeping together, from ONE outcome. Under `direct_only` it is
	// the spine alone: one line, swept by the same ramp, with the damage footprint completely untouched.
	//
	// SO IT IS OPT-IN, PER OUTCOME, AND NOTHING MOVES ONTO IT WITHOUT A MIGRATION SAYING SO. Every corridor
	// spell with a splash radius has the same three-row picture, and on BLIZZARD it is CORRECT - a storm
	// should drop ice across a band, which is why its four outcomes stay on `per_tile`. This mode is not a
	// repair applied to a class of rows; it is a second reading of one shape, chosen row by row.
	//
	// The set is CLOSED at these four. An unknown value is authoring or a schema that has run ahead of this
	// code, never a fifth behaviour, and the loader repairs it to `per_tile` - the same direction the absent
	// column falls, and for the same reason: an outcome that silently stopped drawing is far harder to
	// diagnose than one that draws too much.
	inline constexpr int beat_mode_none = 0;
	inline constexpr int beat_mode_per_tile = 1;
	inline constexpr int beat_mode_single_at_aim = 2;
	inline constexpr int beat_mode_direct_only = 3;

	[[nodiscard]] inline constexpr bool is_known_beat_mode(int mode)
	{
		return mode == beat_mode_none || mode == beat_mode_per_tile || mode == beat_mode_single_at_aim ||
		       mode == beat_mode_direct_only;
	}

	// DOES AN OUTCOME IN THIS MODE DRAW A BEAT ON THIS TILE OF ITS FOOTPRINT, asked once per tile during the
	// resolver's sweep. PURE, and lifted out of the sweep on purpose: it is the whole of what the two
	// footprint-walking modes mean, so a self-test can drive it over a real collected corridor without
	// standing up a session, a map and a cast.
	//
	// THE TWO MODES THAT DO NOT WALK THE FOOTPRINT ANSWER `false` HERE AND THAT IS NOT A REFUSAL TO DRAW.
	// `none` draws nowhere; `single_at_aim` has already dropped its one beat ABOVE the sweep, at a tile that
	// need not be in the footprint at all. Both must skip the sweep's beat block entirely, the beat_tiles
	// insert included - claiming a tile and then declining to draw it would make a later outcome on the same
	// tile see a repeat and draw nothing either (see the sweep for why that would make a set's picture depend
	// on its ordinal order).
	//
	// `direct` IS tile_source::direct, carried by whichever collector produced the tile. It is NOT re-derived
	// from coordinates here and must not be: the union of a corridor's per-step squares is lossy, so once the
	// tiles are flattened, comparing positions cannot separate a spine tile from a splashed one.
	[[nodiscard]] inline constexpr bool beat_mode_draws_tile(int mode, bool direct)
	{
		return mode == beat_mode_per_tile || (mode == beat_mode_direct_only && direct);
	}

	// --- MULTI-STRIKE (world.db spell_outcomes.strike_count / scatter_radius; spells.md 4.48) ---
	//
	// An outcome used to be ONE point with ONE radius around it, so "three strikes somewhere in a 9x9, each
	// splashing" was unexpressible - it needs two radii and a count. These are the defaults that mean "not a
	// multi-strike outcome", and they are chosen so that EVERY ROW WRITTEN BEFORE THE COLUMNS EXISTED IS
	// UNCHANGED BY CONSTRUCTION: a count of 1 scattered over nothing is the single point the resolver has
	// always taken, and the resolver does not even enter the multi-strike path for it.
	inline constexpr int strike_count_single = 1;
	inline constexpr int scatter_radius_none = 0;
	// THE PER-STRIKE STAGGER (world.db spell_outcomes.strike_step_ms). 0 = every strike is due at its own
	// tile's distance ramp and nothing else, which is exactly the volley 4.48 shipped with.
	inline constexpr int strike_step_none_ms = 0;
	// THE PER-STRIKE HIT CAP (world.db spell_outcomes.max_hits_per_target_per_strike). 0 = uncapped, the same
	// convention spells.max_hits_per_target_per_tick / _total already use.
	inline constexpr int hits_per_strike_uncapped = 0;
	// The most sub-strikes one outcome may author. DERIVED, not chosen: each strike is exactly one beat
	// (4.48), and one spell_cast_resolved carries at most hb::shared::net::max_spell_beats of them, so a count
	// above that cannot be DRAWN however faithfully it is resolved - and the applications it would schedule
	// grow as count x (2 x radius + 1)^2, which is where an authoring typo stops being a wide spell and starts
	// being a stalled world loop. spell_service.cpp static_asserts the two numbers agree; the value is
	// restated here rather than included, exactly as max_beat_offset_ms restates the wire field's width.
	inline constexpr int max_strike_count = 256;

	// --- WHAT MULTI-STRIKE MEANS, IN ONE PLACE ---
	//
	// `scatter_radius` is a HALF-EXTENT like every other area in this schema, so it names a SQUARE around the
	// outcome's anchor (the aim, or the caster for a caster-centred target). Two rules hang off the pair and
	// both are load-bearing:
	//
	//   1. THE STRIKES land inside the SCATTER square - `strike_count` of them, rolled ONCE per cast.
	//   2. THE OUTCOME'S WHOLE DAMAGED AREA IS THE BOX max(scatter_radius, radius), and each strike's own
	//      `radius` splash is CLIPPED into THAT box (PM, 2026-09-07). Without a clip, "a 3x3 damage area with
	//      splash damage per strike" - the user's own words for Energy Strike - is a contradiction, because
	//      scatter 1 plus splash 1 would damage a 5x5. With it, one number the user can name IS the size the
	//      player was promised.
	//
	// WHY THE BOX IS THE MAX AND NOT THE SCATTER ALONE (amended PM, 2026-09-07, the same day the clip
	// landed). The first spelling of rule 2 made the scatter square the damaged area outright, which reads
	// identically for every spell whose scatter is the wider of the two - and that is every row seeded to
	// date. It cannot express "multiple hits on a single tile but spread damage as well" (user, on Mass
	// Lightning Arrow): multiple hits on ONE tile is scatter 0, a scatter-only box is then one tile, and the
	// splash that was supposed to spread is clipped away entirely. `scatter_radius` was quietly carrying two
	// jobs - where the strikes land, and how big the damaged area is - which coincide only while it is the
	// larger number. Taking the max splits the jobs without adding a column and without a special case at
	// scatter 0, which would have left the general case (any radius above the scatter) wrong.
	//
	// THE AMENDMENT MOVES NO TILE ON ANY ROW SEEDED SO FAR. All eight multi-strike outcomes in world.db have
	// radius <= scatter_radius, so max(scatter_radius, radius) is scatter_radius and the box is byte-identical
	// to the scatter-only one (verified against the live world.db, 2026-09-07).
	//
	// A strike near the edge of the box therefore splashes INWARD only. Nothing wraps and nothing extends.
	// The map bound still applies on top of this, the way it always has for a footprint tile.

	// --- PERSISTENT GROUND FIELDS (world.db migration 0093; .claude/design/plans/ground_fields.md 7) ---
	//
	// The SHAPE an outcome_kind::place_field row lays on the ground. `field_shape` 0 is "not a field" and is
	// what EVERY row written before 0093 carries, which is what makes the five new columns inert on the whole
	// existing catalogue by construction rather than by inspection.
	//
	// THESE NUMBERS ARE **NOT** Magic.cfg's Value11 AND MUST NOT BE NAMED OFF IT (sql agent, 2026-09-07).
	// Value11 is 1 = wall, 2 = field; this column is 1 = RECT, 2 = WALL - inverted. ground_fields.md 7 claims
	// the column "mirrors Value11 one for one" and that sentence is simply wrong; the plan's own decoding
	// table in section 2 contradicts it, and world.db 0093's header carries the correction. Anyone
	// transcribing the 1999 config into these constants will get both shapes backwards.
	inline constexpr int field_shape_none = 0;  // not a field - every row that predates migration 0093
	inline constexpr int field_shape_rect = 1;  // field_width x field_height, centred on the aim
	inline constexpr int field_shape_wall = 2;  // field_width cells laid ACROSS the cast direction

	[[nodiscard]] inline constexpr bool is_known_field_shape(int shape)
	{
		return shape == field_shape_none || shape == field_shape_rect || shape == field_shape_wall;
	}

	// THE MOST CELLS ONE PLACEMENT MAY PUT ON THE GROUND (ground_fields.md 9). Not a game rule - a bound on
	// the WIRE. Every cell is its own ground_field_appeared, so a mis-authored 40x40 would be 1600 messages
	// to every observer in range, at 24 bytes each, in one frame. 64 is a Cloud Kill's 25 with room to spare
	// and is far past anything the six seeded spells author.
	//
	// IT IS ENFORCED AT PLACEMENT, not by clamping the authored width and height at load. Clamping the
	// dimensions would have to pick which of the two to shrink, and there is no honest answer for a 40x40 -
	// "the first 64 tiles it reached" is at least a shape a reader can recognise as truncated. The LOADER
	// still warns when width x height exceeds this, so the fault is named at boot rather than discovered as a
	// field that is mysteriously the wrong size.
	inline constexpr int max_field_cells = 64;

	// THE DAMAGED AREA'S HALF-EXTENT, as ONE named expression rather than a `std::max` open-coded wherever a
	// footprint is needed. Both numbers are authored, neither is derived from the other, and the box is
	// simply the wider reach of the two: the scatter when the strikes spread further than they splash, the
	// splash when a concentrated volley still spreads damage.
	[[nodiscard]] inline constexpr int strike_box_radius(int scatter_radius, int splash_radius)
	{
		return std::max(scatter_radius, splash_radius);
	}

	// --- THE CORRIDOR'S PER-STEP SPLASH (spell_outcomes.radius on a line_caster_to_target row) ---
	//
	// `radius` used to be read on exactly two of the five targets - the two areas - and was SILENTLY INERT on
	// a corridor: collect_line_tiles took the spell's line columns and never looked at the outcome at all.
	// That is why "Blizzard still does not have splash damage" was true no matter what the row said (user,
	// 2026-09-07), and why Earth Shock Wave's "damage and splash damage along the way" (decision 4.50 item 1)
	// was unexpressible. It is now honoured: each Bresenham step's tile carries a SQUARE of half-extent
	// `radius`, and the squares union along the path.
	//
	// IT IS A UNION WITH THE 1999 PLUS, NEVER A SECOND HELPING OF IT. `spells.line_width_tiles` already
	// widens the same corridor - a four-arm PLUS of that half-width at every step - so the two columns
	// describe one footprint from two directions and a naive "push the square as well" would push the plus's
	// five tiles TWICE per step and double the damage on the corridor's spine. The resolver emits the square
	// and then only the arms that reach BEYOND it, so:
	//
	//   - `radius` 0 is the plus alone: the same tiles in the same order as before this existed;
	//   - `radius` >= `line_width_tiles` subsumes the plus entirely (a radius-1 square IS the width-1 plus
	//     plus its four diagonal corners), and the width column goes inert on that spell;
	//   - `radius` < `line_width_tiles` keeps the arms that stick out past the square.
	//
	// STEPS STILL OVERLAP EACH OTHER, and that stays the mechanic it always was (collect_line_tiles): an
	// entity standing in the corridor really is rolled once per step that covers it. Only the WITHIN-a-step
	// double-count is excluded, because it would be a new rule wearing an old one's name.
	inline constexpr int line_splash_none = 0;
	// THE CEILING, DERIVED rather than chosen, exactly as max_strike_count is. A corridor's cost grows as
	// steps x (2 x radius + 1)^2 - far faster than an area outcome's, which is why the corridor gets a bound
	// the two area targets never needed - and one step's splash square alone cannot be DRAWN once it exceeds
	// the whole beat schedule. 15 x 15 = 225 fits hb::shared::net::max_spell_beats; 17 x 17 = 289 does not.
	// spell_service.cpp static_asserts that against the wire constant, so if either number moves the build
	// stops there instead of a typo quietly stalling the world loop.
	inline constexpr int max_line_splash_radius = 7;

	// --- DIRECT VERSUS SPLASH DAMAGE (world.db spell_outcomes.splash_damage_pct; user, 2026-09-07) ---
	//
	// `radius` said how FAR a damage outcome reached and NOTHING about how the damage fell off across that
	// reach, so every tile of the clipped box paid the same roll - "rolled 8 grazed 8 paid 8" on a neighbour
	// tile, read straight off a live resolution record. Energy Strike therefore had a 3x3 of full hits and no
	// splash to speak of, which is the report this column answers: *"Energy Strike should have splash damage.
	// But I would also state we need to specify a splash damage percentage value which could show on the
	// spell tooltip - this would give us the ability to control it"* (user, 2026-09-07).
	//
	// THE RULE, in one sentence: within ONE damage outcome the IMPACT TILE pays its roll in full, and every
	// other tile that outcome covers pays `splash_damage_pct` percent of THAT SAME ROLL.
	//
	// WHICH TILE IS THE IMPACT is a property of the outcome's SHAPE, and there are exactly three answers:
	//
	//   multi-strike            EACH STRIKE'S OWN TILE. Eight strikes are eight impacts, so a target standing
	//                           where one landed takes a full hit while a target one tile over takes the
	//                           splash - and a tile that is one strike's impact and another strike's splash
	//                           is BOTH, as two separate applications, because the footprint deliberately
	//                           de-duplicates nothing.
	//   line_caster_to_target   THE BRESENHAM PATH ITSELF, every step of it. *"Blizzard and Earth Shock Wave,
	//                           Bloody Shock Wave - those are line damage attacks, which means they should
	//                           have a line of direct damage instead of a single tile"* (user, 2026-09-07).
	//                           So the line is direct and EVERYTHING ELSE the corridor covers is splash: the
	//                           other eight tiles of each step's square AND the 1999 plus's arms. That second
	//                           half is the easiest part of this rule to get wrong, because collect_line_tiles
	//                           unions the square with the arms and a union loses which tile came from where -
	//                           so directness is recorded AS THE TILE IS PUSHED and never re-derived after.
	//   anything else           THE ANCHOR: the aim for the two aimed targets and for an area around the aim,
	//                           the caster's own tile for the two caster-centred ones. A single-tile outcome
	//                           is its own impact and has no splash at all, whatever the column says.
	//
	// IT IS KEYED ON THE OUTCOME'S TARGET AND NEVER ON A SPELL NAME (PM, 2026-09-07). Earth Shock Wave does
	// not exist yet - it is item 1 of the 31 remaining spells - and must inherit the corridor reading on the
	// day it is authored, without anyone remembering to add it to a list. Lightning Bolt is the case that
	// proves the point from the other side: *"Lightning Bolt doesn't have damage along it's bolt, only at
	// impact"* (user), which is fixed by taking its corridor outcome off the ROW, not by special-casing the
	// spell here.
	inline constexpr int splash_damage_pct_none = 0;
	inline constexpr int splash_damage_pct_full = 100;
	// THE PRE-MIGRATION FALLBACK, and it is deliberately NOT the column's default. The column defaults to 50
	// (the user's number: *"by default splash damage should offer 50% of base damage"*); this constant is
	// 100, the arithmetic identity - splash pays exactly what the impact pays and not one number moves. So a
	// world.db that predates the column keeps behaving precisely as it did rather than silently halving every
	// area spell in the catalogue at once, and the boot warning in the loader is how the gap gets noticed.
	// Loud and old beats quiet and new: the same asymmetry, for the same reason, as spell_beat_step_fallback_ms.
	inline constexpr int splash_damage_pct_fallback = splash_damage_pct_full;
	// THE FLOOR A NON-ZERO SPLASH ROUNDS UP TO. A splash that silently deals nothing is the bug this column
	// exists to fix wearing a smaller hat - a 1-damage roll at 50% reading as 0 would look exactly like "there
	// is no splash" all over again - so it pays 1. Scoped as narrowly as it can be: it applies only where the
	// roll was already above zero AND the percentage is above zero, so `splash_damage_pct` 0 still means no
	// splash damage at all and a resisted roll of 0 still pays 0.
	inline constexpr int splash_damage_floor = 1;

	// WHAT ONE APPLICATION PAYS, given its roll and the outcome's percentage. Pure and constexpr, so the
	// self-test drives it directly - the rounding is the half of this that drifts without anyone noticing.
	//
	// APPLIED TO THE ROLL, NEVER TO THE BAND (PM, 2026-09-07). The magnitude is rolled once per application
	// and then scaled, so a splash hit is half of what THAT PARTICULAR strike rolled rather than a fresh draw
	// from a halved band. One roll per application is what the resolver already does, and it keeps the
	// variance honest: a separate draw would narrow the spread as well as the average, which is a different
	// change nobody asked for.
	//
	// ROUNDED HALF AWAY FROM ZERO, matching the std::lround the occupancy graze and the magic mitigation both
	// use, and done in integers so it can be constexpr - for a positive roll (rolled * pct + 50) / 100 IS
	// lround. THEN FLOORED, which is the one place this deliberately differs from the graze: the graze has NO
	// floor (a 5% occupancy of a small roll legitimately comes out at 0) because it says how much of you was
	// standing there, whereas this says what the spell does and must not round a real splash away to nothing.
	//
	// 100 RETURNS THE ROLL UNTOUCHED rather than arithmetically equal to it. That is the acceptance test for
	// the whole change stated as code: seeded at 100 not one number moves, as a property of the function and
	// not as a claim about its rounding.
	[[nodiscard]] inline constexpr int splash_scaled_magnitude(int rolled, int splash_damage_pct)
	{
		if (splash_damage_pct >= splash_damage_pct_full)
		{
			return rolled; // the identity: a splash tile pays what the impact tile pays
		}
		if (rolled <= 0)
		{
			return rolled; // a resisted hit rolled 0 and stays 0 - the floor below must never lift it to 1
		}
		if (splash_damage_pct <= splash_damage_pct_none)
		{
			return 0; // the outcome damages its impact tile alone, however wide its radius is
		}
		// WIDENED BEFORE THE MULTIPLY. magnitude_max is an authored int and the percentage is at most 99, so
		// a large authored band would overflow the product in an int well before the divide brings it back.
		const std::int64_t scaled =
			(static_cast<std::int64_t>(rolled) * splash_damage_pct + splash_damage_pct_full / 2) /
			splash_damage_pct_full;
		return static_cast<int>(std::max<std::int64_t>(scaled, splash_damage_floor));
	}

	// DID THIS APPLICATION TAKE THE OUTCOME'S WHOLE PAYLOAD? True on an impact tile always, and on a splashed
	// tile only where the outcome authors NO falloff at all.
	//
	// IT EXISTS FOR `grants_experience`, and it is the answer to a regression that arrives WITH the column
	// rather than with any code (sql agent, 2026-09-07). 1999 paid experience "for the AIMED roll only, never
	// for splash", and until now that was enforced STRUCTURALLY: a spell's direct roll and its splash were two
	// rows, the direct one carrying grants_experience 1 and the splash one 0. Migration 0084 collapses nine of
	// those pairs into one row each - so a single row carrying grants_experience 1 now covers a whole 3x3, and
	// without a gate every splashed tile starts paying experience the day the migration applies.
	//
	// WHY IT IS NOT SIMPLY `direct`, which is the obvious gate and is wrong on the live catalogue. Nine damage
	// outcomes today are AREA-ONLY or VOLLEY-ONLY with grants_experience 1 and no direct sibling at all -
	// chill_wind and mass_chill_wind among them, whose radius is the STORM'S EXTENT rather than a blast and
	// which the user has ruled stay at 100. Gating those on the impact tile would pay experience only for a
	// kill on the exact aim tile and nothing for the other 24, which is a balance change nobody asked for.
	//
	// SO THE RULE FOLLOWS THE PAYLOAD, NOT THE GEOMETRY: you are paid for a kill you took the full hit for. At
	// 100 every tile takes the full hit and every tile pays, which is precisely today's behaviour on every row
	// in the catalogue - so this is a strict no-op until a row authors a falloff, and the acceptance test
	// ("seeded at 100, not one number moves") holds for experience exactly as it does for damage.
	[[nodiscard]] inline constexpr bool takes_full_payload(int splash_damage_pct, bool direct)
	{
		return direct || splash_damage_pct >= splash_damage_pct_full;
	}

	// One entry of a spell's outcome set (world.db spell_outcomes): what actually happens, to whom, for how
	// much. Named, typed fields rather than value1..valueN - the 1999 file gave m_sValue4 eight incompatible
	// meanings and nothing in the data said which applied.
	//
	// `radius` is what the RESOLVER reads to find targets. It is deliberately NOT the same number as
	// spells.area_x_tiles / area_y_tiles, which are the CLIENT's ground preview and never reach this side of
	// the code (.claude/design/plans/spells.md 4.32 - two columns both carry an area and they are not interchangeable).
	struct spell_outcome_def
	{
		int id = 0;
		int ordinal = 0;         // apply order, low to high. LOAD-BEARING: damage lands before a freeze, so a
		                         // target the corridor kills is not left as a frozen corpse.
		int kind = 0;            // hb::shared::game::outcome_kind
		int target = 0;          // hb::shared::game::outcome_target
		int pool = 0;            // hb::shared::game::stat_pool - WHICH vital restore_pool / drain_pool moves.
		                         // Read by those two kinds ONLY; `heal` is HP-only and ignores it (spells.md 4.38).
		int radius = 0;          // tiles, for the two area targets; 0 = the single tile. On a MULTI-STRIKE
		                         // outcome it means something narrower and is read on every target: each
		                         // STRIKE's own splash, clipped to the max(scatter_radius, radius) box - so
		                         // it is also half of what SIZES that box (see the block above). On a
		                         // LINE_CASTER_TO_TARGET row it is the PER-STEP splash: every Bresenham step
		                         // carries a square of this half-extent, unioned with the 1999 plus and with
		                         // each other along the path (see the corridor block above). It was inert
		                         // there until 2026-09-07 and 0 still means exactly what it meant then.
		                         //
		                         // IT NO LONGER SAYS HOW HARD ANY OF THAT REACH HITS. `splash_damage_pct`
		                         // below splits the reach into an IMPACT tile and everything else, so this
		                         // column is now purely the SIZE of the footprint - see the direct-versus-
		                         // splash block above the struct for which tile the impact is on each shape.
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
		// HOW THIS OUTCOME IS DRAWN: one of beat_mode_none / beat_mode_per_tile / beat_mode_single_at_aim /
		// beat_mode_direct_only, read from the `emits_beats` column (see the block above the struct for what
		// each mode is for).
		//
		// NAMED FOR THE MODE, NOT FOR THE COLUMN, deliberately: while this was a bool, `if
		// (outcome.emits_beats)` was the natural way to ask "does it draw?", and that spelling stays
		// compilable but silently WRONG once 2 exists - it reads true for a mode whose whole point is that it
		// does not draw per tile. A rename makes every existing use site a compile error the author has to
		// look at, which is the only reliable way to find them.
		//
		// PRESENTATION ONLY, in every mode. It must never gate application.
		int beat_mode = beat_mode_per_tile;
		// --- MULTI-STRIKE (world.db migration 0072; spells.md 4.48). See the block above the struct. ---
		//
		// The pair is read together and never apart: `strike_count` sub-strikes are scattered inside the
		// `scatter_radius` square around this outcome's anchor, each splashing `radius` around itself, clipped
		// to the strike_box_radius() box. The defaults are exactly today's single point, and the resolver checks
		// is_multi_strike() rather than either field on its own - so a row that authors neither never reaches
		// a line of the new path and cannot be changed by it.
		int strike_count = strike_count_single;   // >= 1 (schema CHECK), clamped to max_strike_count at load
		int scatter_radius = scatter_radius_none; // >= 0 (schema CHECK), tiles, a half-extent
		// --- THE STAGGER, AUTHORED (world.db migration 0073; supersedes the derived one 4.48 shipped) ---
		//
		// Milliseconds added per STRIKE, in roll order: strike i is due at its own tile's distance ramp PLUS
		// i * this. 0 reproduces the derived behaviour exactly, so every row that does not author it is
		// unchanged.
		//
		// WHY IT IS A COLUMN AND NOT DERIVED. 4.48 said the stagger was free: beat_offset_of_tile ramps by
		// Chebyshev distance from the caster, so a strike that scattered further out is simply due later, and
		// no column was needed. That reasoning is arithmetically true and was wrong in practice, because the
		// spread it produces is bounded by the SCATTER, not by the volley. Inside Lightning Strike's 5x5 the
		// reach differs by at most 2 tiles - about 80 ms at the seeded beat_step_ms of 40 - and 80 ms across
		// six strikes reads to a player as one simultaneous flash (user, 2026-09-07: "Lightning strike happens
		// all at once instead of like Mass Magic Missile"). A derived stagger also SHRINKS as the scatter
		// tightens, which is backwards: the tighter the volley, the more the eye needs the strikes separated
		// in time to count them at all. So the rhythm of a volley is now authored next to the volley.
		//
		// IT IS ADDED TO THE RAMP, NEVER SUBSTITUTED FOR IT. The ramp is the flight from the caster and it is
		// still real; this is when each strike is THROWN. Both terms go into one expression, because an
		// offset_ms is an ARRIVAL time (4.44) and the damage deadline is the same number - the picture and the
		// damage cannot be allowed to drift apart over a long volley any more than over a short one.
		int strike_step_ms = strike_step_none_ms; // >= 0 (schema CHECK), clamped to max_beat_offset_ms at load
		// --- DIRECT VERSUS SPLASH (world.db migration 0084; user, 2026-09-07) ---
		//
		// What a tile that is NOT this outcome's impact tile pays, as a percentage of the SAME roll the impact
		// tile would have paid. 100 is the arithmetic identity and is what every row resolved as before the
		// column existed; 0 means the outcome damages its impact tile alone, however wide its `radius` is. The
		// block above the struct says which tile the impact is for each of the three shapes, and
		// splash_scaled_magnitude() is the arithmetic.
		//
		// READ BY THE `damage` KIND ONLY, deliberately. It is loaded for every row because it is a column on
		// every row, but a heal, a restore and a status magnitude are not damage and do not fall off - the
		// request is a "splash damage percentage" worth "50% of base damage", and quietly weakening the edge
		// of an area heal would be a mechanic nobody asked for. `drain_pool` has no resolver yet and is the
		// one unbuilt kind that should read this on the day it gets one.
		//
		// IT COMPOSES WITH THE OCCUPANCY GRAZE RATHER THAN COMPETING WITH IT (spells.md 4.4b): a moving target
		// caught in a splash tile pays roll x splash_pct x share, in that order, and the resolution record
		// prints both terms so "why did I take 2" stays answerable from one line.
		int splash_damage_pct = splash_damage_pct_fallback; // 0..100 (schema CHECK), clamped again at load
		// --- PERSISTENT GROUND FIELDS (world.db migration 0093; ground_fields.md 7) ---
		//
		// READ BY outcome_kind::place_field AND BY NOTHING ELSE. All five default to the "not a field" state,
		// which is what every pre-0093 row carries, so the whole existing catalogue is untouched by their
		// existence rather than merely unchanged in practice.
		int field_shape = field_shape_none; // field_shape_rect / field_shape_wall; 0 = not a field
		// FULL TILE COUNTS, NOT HALF-EXTENTS, and this is the ONLY place in this schema where that is true.
		// `radius`, `scatter_radius`, `area_x_tiles` and every other area number here is a half-extent; these
		// two are counts, because "a five-tile wall" is how a wall is described and 5 is not expressible as a
		// half-extent at all. Scoped to field_shape != 0 precisely so no other row's meaning moves - the same
		// scoping that made this acceptable here and got it refused for the strike spells (spells.md 4.49).
		//
		// On a WALL, `field_width` is the number of cells across the cast direction and `field_height` is
		// UNREAD. An even count cannot be centred exactly: the placer puts the extra cell on the positive
		// side (width 4 -> offsets -1..+2), which is stated here because it is the only arbitrary choice in
		// the geometry and it must not be re-decided differently by a future reader.
		int field_width = 0;
		int field_height = 0;
		// WHICH "ONE PER TILE" BUCKET THIS FIELD OCCUPIES (ground_fields.md 6a). The client matches its live
		// instances BY EFFECT and the server does not know effects, so a key of (tile, spell_id) would let a
		// Fire Wall cast over a Fire Field draw ONE flame (they share fire_column_2) and tick TWICE - a
		// player seeing one fire and taking two fires' damage. Fields that share an effect are authored to
		// share a group, and the server's key is (map, tile, field_group).
		//
		// 0 IS A REAL GROUP, not "ungrouped". Two fields both left at the default therefore replace each
		// other on a tile, which is the safe direction: the failure of a forgotten group is one field too
		// few, never a stack of invisible ones.
		int field_group = 0;
		// THE OUTCOME SET APPLIED AT EACH CELL ON EACH TICK, as if that cell were the aim. 0 = none (the
		// column is nullable and NULL reads as 0), which the boot validator refuses on a place_field row.
		//
		// A REFERENCE RATHER THAN NEW VOCABULARY: Fire Wall is one `damage` row, Poison Cloud is `damage`
		// plus `apply_status` -> poison, Ice Storm is one `damage` at area_around_target radius 2. Nothing
		// about a field needed a new outcome kind to describe what it does to you.
		int field_outcome_set_id = 0;
	};

	// IS THIS OUTCOME MULTI-STRIKE? The one predicate the whole change is gated on, written once so the
	// question cannot be asked two slightly different ways in two places.
	//
	// EITHER field alone is enough. A `scatter_radius` above 0 with a count of 1 is a legitimate authoring -
	// one strike landing somewhere random in a square, which is exactly Lightning Strike's "a volley in a
	// random radius 2" with the volley turned down to one - and it must take the scattered path, not the
	// aimed one. The inverse pair (count above 1, scatter 0) is equally legal and means N strikes stacked on
	// the anchor tile.
	[[nodiscard]] inline constexpr bool is_multi_strike(const spell_outcome_def& outcome)
	{
		return outcome.strike_count > strike_count_single || outcome.scatter_radius > scatter_radius_none;
	}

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
		// WHAT THIS SPELL DISPLAYS AS - hb::shared::game::damage_element, carried on every spell_hit and every
		// field it places. DERIVED AT LOAD on a world.db at 0112 or later: display_element_of(aspects) below, so
		// the ink on a damage number is decided by the same data as the wards that judge the hit. `spells.element`
		// is consulted only when the damage model is NOT seeded, because below 0112 the forest is not read and
		// the column is the only honest display value left (spell_service.cpp's loader says why).
		int element = 0;
		int category = 0;           // hb::shared::game::spell_category

		int required_int = 0;       // INT gates LEARNING; this is the cast-time backstop
		int required_level = 0;
		// SPIRIT, the first requirement that is neither INT nor level (world.db 0096; spells.md 4.50 item 8).
		// 0 = no requirement, which is every row shipped so far and what an unmigrated world.db reads as.
		//
		// IT IS NOT ON THE SPELL CACHE ROW YET, and that is a KNOWN gap rather than an oversight: the client's
		// book greys a row from the cached required_int and required_level, so a spell gated on spirit alone
		// would display as castable and be refused at the gate. Adding it to spell_cache_row is a wire change
		// that must be agreed with the client agent, and nothing is seeded above 0 until it is.
		int required_spirit = 0;
		int mana_cost = 0;
		int circle = 0;
		bool learnable = true;
		bool buyable = false;
		int learn_cost = 0;

		int cast_ms = 0;            // wind-up; the caster is rooted for it
		int cooldown_ms = 0;
		// `spells.duration_ms` IS RETIRED AND IS DELIBERATELY NOT LOADED (world.db 0093's header; ground_fields.md
		// 7). Migration 0055 wrote it as "how long a FIELD this spell places persists", which is exactly the
		// number persistent ground fields needed - and it was the wrong column for it. A LIFETIME BELONGS ON THE
		// PLACEMENT OUTCOME, spell_outcomes.duration_ms, where a rider's duration already lives, where the table
		// CHECK already guards it, and where one cast placing two fields with different lifetimes is expressible
		// at all. The column reads 0 on all 34 live rows, so nothing was ever using it.
		//
		// The COLUMN still exists - SQLite cannot drop or re-comment one without a table rebuild - so this
		// absence is the only thing stopping it being picked up again by someone who sees it in the table and
		// assumes it means what 0055 said. Do not re-add the read.
		// THE BEAT RAMP, per spell (world.db migration 0066; .claude/design/plans/spells.md 4.45). Milliseconds of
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
		// HALF-WIDTH AROUND EACH STEP, as the 1999 four-arm PLUS (1 = the plus the original walks). It is NOT
		// the only column that widens a corridor any more: spell_outcomes.radius carries a per-step SQUARE and
		// the two are unioned, so this one only decides the arms that reach past that square. On a row whose
		// radius is >= this, it contributes nothing at all (see max_line_splash_radius above).
		int line_width_tiles = 0;

		int tick_count = 1;         // 1 reproduces 1999 exactly (one instant resolution)
		int tick_interval_ms = 0;
		int hits_per_tick = 1;
		// --- THE THREE HIT CAPS COUNT DAMAGE APPLICATIONS ONLY (user, 2026-09-07) ---
		//
		// All three are budgets of HITS, and outcome_kind::damage is the only kind that is one. A status, a
		// removal, a heal, a restore and an item grant resolve without spending from any of them, so a spell
		// capped at 3 can still land three damage rolls AND its rider. Charging a rider was the fault these
		// read as fixed: the rider sorts last, the damage ate the budget first, and no column value could
		// repair it (Mass Ice Strike would have needed 34). Enforced in one gated block in apply_spell_beat.
		int max_hits_per_target_per_tick = 0; // 0 = uncapped
		int max_hits_per_target_total = 0;    // 0 = uncapped
		// --- THE PER-STRIKE HIT CAP (world.db migration 0073; user, 2026-09-07) ---
		//
		// The most times ONE STRIKE may hit ONE target. 0 = uncapped, like its two siblings above. The user's
		// rule, verbatim: "The hits are per spawned projectile per target. So if a target is hit by multiple
		// projectiles, hits can be more than 2." A strike IS a spawned projectile - one strike, one beat, one
		// sprite (4.48) - so the cap is scoped to it and the counter restarts at each strike.
		//
		// IT SITS ON THE SPELL, BESIDE THE OTHER TWO, even though a strike belongs to an outcome (PM,
		// 2026-09-07). Splitting one family of caps across two tables is worse than one number reaching down
		// a level, and all three are read at the same point in apply_spell_beat.
		//
		// IT COMPOSES WITH THEM, it does not replace them. _per_tick and _total span the WHOLE cast - every
		// outcome and every strike of it; this one is counted per (outcome, strike, target). All three are
		// tested and the tightest wins.
		//
		// ON A NON-MULTI-STRIKE OUTCOME the whole outcome is one strike, so this reads as "per outcome, per
		// target" - which is NOT the same as _per_tick unless the spell has exactly one outcome, since
		// _per_tick also counts what every OTHER outcome landed on that target.
		int max_hits_per_target_per_strike = hits_per_strike_uncapped; // 0 = uncapped
		bool retarget_each_tick = true;       // resolve the target set FRESH at each tick

		bool can_target_self = false;
		bool can_target_friendly = false;
		bool can_target_enemy = true;
		bool requires_wand = true;
		// THE NO-DAMAGE-ZONE EXEMPTION (world.db 0081; .claude/design/plans/spells.md 4.57). false = the zone gate
		// refuses this spell, true = it does not. It is the user's chosen ANSWER to "is this spell allowed
		// here", deliberately AUTHORED rather than derived from the outcome set, because "does it deal damage"
		// and "may it be cast here" come apart the moment a design wants a damaging spell permitted or a
		// harmless one refused.
		//
		// THE DEFAULT IS THE REFUSING ONE, on the column and here: a row the loader cannot see (a world.db
		// older than 0081) and a spell nobody thought about both read false, so a forgotten flag costs a
		// convenience rather than letting a damaging spell into a town. See spell_service.cpp's boot warning
		// for the other half of hard rule 9 - an authored flag CAN disagree with the outcomes it summarises,
		// and the loader says so without disabling anything.
		bool castable_in_no_damage_zone = false;

		std::vector<spell_outcome_def> outcomes; // sorted by ordinal, then by id

		// WHAT A HIT OF THIS SPELL CARRIES - the CLOSURE, computed ONCE at load (world.db 0112; spells.md 4.73b).
		// world.db stores what a spell DECLARES, one row in `spell_aspects`; this is each declared element plus
		// its ancestors through `aspects.parent_id`, and NOTHING ELSE - there is no `magic` floor any more.
		// `fire_ball` declares `fire` and carries {fire, elemental}; `heal` declares `magic` and carries {magic,
		// elemental}.
		//
		// COMPUTED HERE SO NOTHING ON THE DAMAGE PATH EVER WALKS A PARENT. It is read at four sites (the beat
		// resolver's damage arithmetic and rider gate, and the field tick's two equivalents) and it is a
		// membership test at each, so the whole cost of the model is paid at boot.
		//
		// THE DEFAULT IS THE MAGIC ELEMENT, hb::shared::game::magic_pass_aspects(). It is what a spell declaring
		// no element carries, and what EVERY spell carries on a world.db below 0112 - where a Magic Protection
		// row keyed on either `magic` (0111) or `elemental` (0112) still catches it.
		hb::shared::game::aspect_set aspects = hb::shared::game::magic_pass_aspects();

		// localized text by locale (unified localization table, 'spell.<spell_name>.name' / '.description').
		// Held for the cache path and for logs; NEVER resolved server-side onto the wire.
		std::unordered_map<std::string, std::string> names;
		std::unordered_map<std::string, std::string> descriptions;
	};

	// ONE NODE OF THE DAMAGE-TYPE FOREST (world.db `aspects`; re-seeded by 0112 to nine rows - `physical` and
	// `elemental` the roots, `melee` and `arrow` under the first, the five elements under the second). A map
	// from code to this and nothing more.
	//
	// THE PARENT IS THE ONLY COLUMN WITH ANY MECHANISM BEHIND IT, and it is the reason 0111 stores a
	// DECLARED aspect rather than a closure: duplicating the parent relation into sixty-four spell rows
	// would let them drift from it and would leave this column read by nothing, which is the exact defect
	// world.db 0108 was written to clear out.
	struct aspect_node
	{
		std::string internal_name; // lowercase; the client labels the CODE through lang.json, never this
		// 0 = A ROOT. The column is nullable and NULL reads as 0, which is also `damage_type::none` - and
		// those two meanings coincide correctly here, because an aspect whose parent is "none" is a root.
		int parent_id = 0;
	};

	// THE world.db SCHEMA THAT CARRIES status_effects.persists_through_death (spells.md 4.79). Below it the column is
	// absent and every status reads as not persisting - the ruling's own default, death clears every status - and
	// spell_service::load says so as an error with both numbers, the way the damage model's gate names
	// damage_model_world_schema.
	inline constexpr int persists_through_death_world_schema = 116;

	// One entry of the status catalog (world.db status_effects). The GATE columns are the design move: a row
	// that only combines them is DATA and needs no code - blocks_move + blocks_cast IS Paralyze, a bare
	// speed_modifier_factor of 0.667 IS the 1999 Frozen, tick + damage_floor_hp IS Poison. Only a gate not
	// yet a column is CODE.
	struct status_effect_definition
	{
		int id = 0;
		std::string internal_name;
		bool positive = false;      // 1 = a boon, 0 = an affliction (display + future dispel rules)
		int exclusive_group = 0;    // two statuses sharing a non-zero group cannot coexist
		int reapply_policy = 0;     // hb::shared::game::reapply_policy; load disables a row naming no policy
		int max_stacks = 1;
		int default_tick_ms = 0;    // 0 = not periodic
		bool blocks_move = false;
		bool blocks_attack = false;
		bool blocks_cast = false;
		bool blocks_pickup = false;
		// ENDS THE MOMENT THE CARRIER TAKES A HARMFUL BLOW (world.db 0096; spells.md 4.50 item 15). This is
		// the ONE column that separates Hold Person from Paralyze, and the pair is deliberately asymmetric:
		// Hold Person is LONGER (30 s) and breakable, Paralyze is SHORTER (15 s) and absolute. Neither is a
		// gate on an action, which is why it is not part of status_gates - it is a REACTION to damage, read
		// on the single apply_health_delta path every blow in the world already funnels through.
		//
		// FALSE IS THE SAFE DEFAULT and is what an unmigrated world.db reads: a hold that outlives its
		// breaker runs its stated duration and expires visibly, while a hold that vanished for no reason
		// would be indistinguishable from the status system dropping it.
		bool breaks_on_damage = false;
		// --- THE TWO ACTION-BREAK COLUMNS (world.db 0104; Invisibility becomes indefinite, user 2026-09-08) ---
		//
		// THEY ARE THE SAME KIND OF COLUMN AS breaks_on_damage AND NOT A GATE. A gate says "you may not do
		// this"; these say "doing this ends the status" - the carrier acts freely, and the acting is what
		// costs them the state. So they are read at the ACTION, exactly where breaks_on_damage is read at the
		// blow, and they are deliberately NOT part of status_gates (which folds only the four blocks_*, the
		// speed factor and the cast-success shift).
		//
		// WHY TWO COLUMNS AND NOT ONE "breaks_on_action". Because a future status genuinely wants one without
		// the other - a concealment that survives your own spells but not your blade is a different spell from
		// one that survives neither, and collapsing them would make that authoring impossible without code.
		// Invisibility happens to seed both, which is a property of Invisibility rather than of the mechanism.
		//
		// FALSE IS THE SAFE DEFAULT and is what an unmigrated world.db reads: no status ends because its
		// carrier did anything, which is exactly how the world behaved before the migration (the 0018 rule).
		//
		// ENDS WHEN THE CARRIER BEGINS AN INCANTATION. Read at the point handle_spell_arm starts the wind-up -
		// past all five aimless gates, so an arm refused for silence, an unknown or unlearned spell, a
		// cooldown, a stat requirement or missing mana breaks nothing, and immediately BEFORE the
		// spell_cast_begin broadcast, so the caster is re-streamed before any observer is handed a rune circle.
		//
		// THE NAME SAYS "cast" AND THE MOMENT IS THE WIND-UP (user, 2026-09-08). That is not sloppiness: the
		// three break columns all fire when the world can SEE the act, not when the act completes, and for a
		// spell the visible moment is the incantation - arming draws a rune circle at the caster's feet and
		// the spell's name over their head for every observer (decision 4.35). So an armed-then-CANCELLED cast
		// breaks this, and so does one refused at an aim gate a wind-up later, and so does a fizzle. You gave
		// yourself away by starting; stopping does not put the light back. Whatever the cast then goes on to
		// do - land, resist, find nobody - happens to a caster who has already been seen.
		bool breaks_on_cast = false;
		// ENDS WHEN THE CARRIER COMMITS AN ATTACK. Read where handle_attack stamps last_attack_seconds - past
		// every validation gate, so a refused swing (out of reach, a forbidden target, still on the swing
		// floor) breaks nothing. A PEACE-STANCE swing and a swing inside a no-damage zone DO break it: both
		// commit the swing, play the animation and consume the cooldown, and the rule is about the act rather
		// than the damage. That is the deliberate opposite of breaks_on_damage, which reads a zero delta as
		// "nothing was taken" - the two columns answer different questions about the same swing.
		bool breaks_on_attack = false;
		// SURVIVES ITS CARRIER'S DEATH (world.db 0116; spells.md 4.79). The ruling is "death clears every status", and
		// this is its one exception, written as data rather than as a list in code - the user, the same day: "Except
		// for statuses that may, in the future, persist through death." Vocabulary ahead of its first use: no row sets
		// it today, exactly as 0096 landed breaks_on_damage.
		//
		// READ AT ONE PLACE, world_runtime::status_survives_death, through the shed kill_player and kill_creature both
		// run. A survivor stays in the set the death broadcasts, keeps its clock on the corpse, takes no tick there, and
		// is what a revive stands up with. It does NOT survive a logout: no live status is persisted at all.
		//
		// FALSE IS THE SAFE DEFAULT and is what a world.db below 0116 reads, which is the ruling itself - every status
		// clears. The loader still says so as an ERROR when the column is missing (persists_through_death_world_schema).
		bool persists_through_death = false;
		// --- THE SYSTEM-SPELL COLUMNS (world.db 0101; spells.md 4.50 items 20, 22, 27) ---
		//
		// EACH ONE IS A GATE ON A SYSTEM THAT ALREADY EXISTS, which is the whole reason they are columns rather
		// than resolvers: the chat delivery loop, the entity streamer and the move validator were all built
		// before any of these spells were specified, and each of these says "and this status changes what you
		// do". A status that combines them is DATA, exactly as blocks_move + blocks_cast is Paralyze.
		//
		// FALSE / 0 IS THE SAFE DEFAULT ON ALL OF THEM, and it is what an unmigrated world.db reads: no line
		// is jumbled, nobody is hidden and nobody's controls are reversed. Every one of them fails toward "the
		// world behaves as it did before this migration", which is the direction a missing column must always
		// fail in (the 0018 rule).
		//
		// THE FOURTH OF THEM, `cast_success_modifier_pct`, IS NO LONGER LOADED. 0101 added it for Confusion
		// (#62 / #71), which we had seeded as a cast penalty we invented; the 1999 original's own notify
		// string says the spell is "impossible to determine player allegience" (Client/Game.cpp:39302) - a
		// faction lie and nothing else - so world.db 0106 moves Confusion onto `disguises_factions` and the
		// penalty lost its only author. The COLUMN stays in world.db as a recorded future capability (the
		// user, 2026-09-08: "It's a good thing to have for the future, so we can leave it but remove it from
		// all consumers"); every C++ consumer, this field included, is gone. Restoring it means re-adding a
		// field here, a read below, an addend in fold_action_gates and a term in the cast-success roll - and
		// see the note on fold_action_gates for the composition rule that has to come back with it.
		// DOES THIS STATUS SCRAMBLE CHAT (Confuse Language #42). Read PER RECIPIENT at delivery, and it fires
		// when EITHER end carries it: the speaker's line reaches everyone jumbled, and a confused listener
		// reads everyone jumbled. The user's spec is both directions and total - "it makes it impossible to
		// see what other players are saying anywhere" - and delivery is the only place both halves can be
		// answered at once. NOT the 1999 placement, which corrupted the buffer at the SENDER and so could only
		// ever express the outgoing half (HGServer/Game.cpp:9730).
		bool jumbles_chat = false;
		// DOES THIS STATUS HIDE ITS CARRIER FROM ENEMIES (Invisibility #32). Read by the entity streamer, which
		// treats a concealed subject as out of range for any observer it is an ENEMY of - so an enemy is never
		// told the entity exists rather than being told and asked not to draw it. That placement is the whole
		// security of the spell: a modified client cannot render what it was never sent.
		//
		// ALLIES AND NEUTRALS STILL SEE THEM, and see the client's shimmer treatment. The relationship is the
		// shared compute_relationship, so the server's concealment and the client's nameplate colour can never
		// disagree about who counts as an enemy.
		bool hides_from_enemies = false;
		// DOES THIS STATUS REVERSE ITS CARRIER'S MOVEMENT CONTROLS (Illusion Movement #77, Mass #95).
		//
		// READ IT AND WEEP: THE SERVER CANNOT ENFORCE THIS ONE, and saying so here is the point of the comment.
		// A move_request carries the tile the client has already chosen; the server never sees the INPUT that
		// chose it, so there is no way to tell an inverted client from an honest one. The inversion is
		// therefore a client input transform, and this column is how the client is told to apply it (the
		// status already rides entity_status_effects, so no wire field is needed - only the flag reaching the
		// status cache resource, which is a client contract and is NOT landed here).
		//
		// IT IS LOADED, EXPOSED AND UNREAD ON PURPOSE - a declared forward slot, exactly like
		// damage_modifier_factor was before Berserk. Seeding it today applies the status, shows its body
		// visual and does nothing else, which is honest; wiring the client is a separate, agreed change.
		bool inverts_movement = false;
		// A FACTOR ON THE ENTITY'S SPEED (world.db 0078): 1.0 normal, 0.5 half speed, 1.5 half again as fast.
		// It replaced `speed_scale_pct`, an ACTION-TIME percentage where 150 meant "an action takes 150% as
		// long" - so BOTH the units and the direction inverted, and 150 became 0.667 rather than 1.5 or 0.5.
		// world_runtime's status_gates turns it back into an action-time multiplier once, for the cadences.
		double speed_modifier_factor = hb::shared::game::speed_modifier_factor_normal;
		int damage_floor_hp = 0;    // 1 = its own ticks never kill (poison's rule)
		// THE FIRST TWO COLUMNS A STATUS MOVES A NUMBER WITH (.claude/design/plans/spells.md 4.39). Everything above
		// this line gates an ACTION; these change a COMPUTED VALUE, which is a different kind of column and
		// the reason the milestone that added them was "build the first read".
		//
		// They compose differently on purpose, and the difference is the design: defense_bonus SUMS across
		// every live status (two shields stack, in the same unit as items.defense) while two PROTECTIONS
		// compose by multiplying what each one LETS THROUGH (two 30s leave 0.7 * 0.7 = 49% of the hit, so they
		// read as 51% protected and never as 60%) - so neither can be pushed past its own limit by piling
		// statuses on, and neither needs a cap of its own to be safe. world_runtime's status_protection_scale()
		// is where that composition lives, and world_runtime.h states why addition was rejected.
		int defense_bonus = 0;      // flat, same unit as items.defense; SUMS across live statuses
		std::string display_id;     // the AURA art key; VISUAL ONLY, never validated here (like spells.display_id)

		// WHAT THIS STATUS DOES TO A DAMAGE PASS, keyed by the ASPECT it acts on (world.db 0078's
		// status_effect_damage_modifiers). This replaced four columns - two protections and two damage factors
		// - because the user wants fire, poison, electric, water, air, earth, blood, shadow and light to cost
		// an enum value and a row rather than a column each.
		//
		// SPARSE, AND THE SPARSENESS IS PART OF THE CONTRACT: a status carries an entry only for an aspect it
		// actually moves, so "no entry" and "an entry holding the defaults" mean the same thing and neither
		// this loader nor any reader may expect one entry per aspect. Today the whole catalogue holds ONE
		// entry (magic_protection, on `magic`).
		//
		// A VECTOR RATHER THAN A MAP because it is read on the damage path with typically zero or one element
		// - scanning two pairs beats hashing an enum, and the vector is empty for every status that moves no
		// damage at all, which is all but one of them.
		struct damage_modifier
		{
			hb::shared::game::damage_type aspect = hb::shared::game::damage_type::none;
			// percent of a matching pass STOPPED: 0 takes it in full (the default), 100 is total immunity.
			int protection_pct = hb::shared::game::magic_protection_pct_none;
			// THE ONE THAT POINTS THE OTHER WAY: protection blunts a pass coming IN, this scales a pass the
			// carrier DEALS. 1.0 normal, above is harder, 0 deals nothing.
			//
			// IT IS READ (world_runtime's status_damage_output_scale - Berserk, spells.md 4.50 item 18). It was
			// a declared forward slot until that landed, and the two states are worth telling apart: NO ROW
			// SEEDS a value other than 1.0 today, so every live number is unmoved - but the reader exists, and
			// the day a row is seeded it works rather than needing to be discovered as unwired.
			double damage_modifier_factor = hb::shared::game::damage_modifier_factor_normal;
		};
		std::vector<damage_modifier> damage_modifiers;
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
		// By internal NAME. There is no name index behind it - the catalog is a few dozen rows and this is
		// called at boot, never on a hot path - so it is a linear scan rather than a second map to keep in step
		// with the first.
		//
		// IT EXISTS SO A SELF-TEST CAN READ THE SHIPPED ROW instead of restating its number as a literal. A
		// fixture that names a value ("what a Berserk row would author") is a second copy of authored data with
		// no mechanism keeping it honest: world.db 0099 moved Berserk from 1.5 to 2.0 and the copy in
		// world_runtime.cpp went on asserting 1.5 without failing, because it read no row. Naming the STATUS is
		// stable in a way that naming its number is not.
		[[nodiscard]] const status_effect_definition* status_of_name(std::string_view internal_name) const;
		// ONE OUTCOME SET BY ID, in (ordinal, id) order - the same list a spell naming that set holds.
		// nullptr when the set has no surviving rows.
		//
		// IT EXISTS FOR PERSISTENT GROUND FIELDS AND NOTHING ELSE (ground_fields.md 7). A place_field row
		// names `field_outcome_set_id`, a set that no spell need own, and the field applies that whole set at
		// each cell on each tick. Every other consumer reaches its outcomes through spell_definition::outcomes
		// and has no reason to look a set up by number.
		//
		// THE CALLER COPIES WHAT IT NEEDS. A live field holds a SNAPSHOT of this vector taken at placement,
		// for the reason pending_cast copies its spell: the catalog can be force-pushed out from under a
		// 30-second hazard by a content edit, and a field must go on applying what it was placed with.
		[[nodiscard]] const std::vector<spell_outcome_def>* outcome_set(int set_id) const;

		[[nodiscard]] std::size_t definition_count() const { return m_spells.size(); }
		[[nodiscard]] std::size_t status_count() const { return m_statuses.size(); }
		// HOW MANY NODES THE DAMAGE-TYPE FOREST HOLDS - nine on a seeded world.db. Exposed for the boot line and
		// the self-test rather than for a branch.
		[[nodiscard]] std::size_t aspect_count() const { return m_aspects.size(); }
		// DID THE LOADER FIND THE 4.73b MODEL SEEDED - does `aspects` hold the hidden `elemental` group? FALSE on
		// any world.db below 0112, and then every spell carries magic_pass_aspects() and displays its legacy
		// `spells.element`, and the boot said so as an ERROR (spell_service.cpp has the reasoning).
		[[nodiscard]] bool damage_model_seeded() const { return m_damage_model_seeded; }
		// EVERY SPELL IN THE CATALOG, read-only. It exists for the damage-model self-tests, which must assert the
		// acceptance identity over ALL of them rather than a hand-picked few: "Magic Protection still reduces
		// every damaging spell" is a claim about every spell, and a sample cannot make it.
		[[nodiscard]] const std::unordered_map<int, spell_definition>& definitions() const { return m_spells; }

		// THE CLOSURE OF A DECLARED TYPE SET THROUGH THE FOREST (world.db 0112; spells.md 4.73b):
		//
		//     closure(declared) = { declared } U { every ancestor of each declared }
		//
		// NO `magic` FLOOR ANY MORE. 4.63 added `magic` to every cast; 4.73b retired that, because a Fireball is
		// Fire and Magic Protection reaches it through `elemental`. An empty declared set therefore returns an
		// EMPTY set, and it is the LOADER that decides an elementless spell is Magic - a pure closure that
		// invented a type would be deciding a design question.
		//
		// ONE WALK FOR THE WHOLE SERVER: each declared code goes through hb::shared::game::aspect_closure_of,
		// which cache_service also uses to project the same spell's displayed element into the client cache, so
		// the catalog and the cache cannot compute different answers.
		//
		// PURE AND STATIC so self_test_aspect_closure can drive it with a HOSTILE forest and no database. The walk
		// is DEPTH-BOUNDED at hb::shared::game::max_aspect_parent_depth: `aspects.parent_id` is nullable and
		// self-parenting is refused by a CHECK, but SQLite cannot express "no cycles", so a walk without a bound
		// can be hung by one bad row.
		//
		// A DANGLING PARENT STOPS THE WALK rather than failing it. SQLite's foreign key already forbids one; if a
		// database somehow holds it, the ancestors that ARE reachable are still the truth about the hit.
		[[nodiscard]] static hb::shared::game::aspect_set aspect_closure(
			const std::unordered_map<int, aspect_node>& forest, const std::vector<int>& declared);

		// THE BOOT VALIDATOR FOR ONE OUTCOME ROW: does its kind carry the reference and the numbers it needs?
		// Returns the reason the row is invalid, or an empty view when it is sound; load() DROPS a faulted row
		// and logs the reason. This is the gate the schema cannot express - SQLite carries no upper-bound CHECK
		// on the enum columns (migration 0055's header says why), so a kind that is out of range, or one whose
		// typed reference is missing, is caught here rather than resolving something wrong at cast time.
		//
		// PURE AND PUBLIC so self_test_outcome_validator can drive the whole table without a database. It was
		// a file-static in an anonymous namespace, which meant the one rule in it that is CONDITIONAL - a
		// cosmetic `none` row (below) - could not be pinned by anything, and a re-tightening would have looked
		// like a tidy-up.
		[[nodiscard]] static std::string_view outcome_fault(const spell_outcome_def& outcome);

		// WOULD AN outcome_kind::none ROW STILL DRAW? PURE, and it is the whole of the conditional above.
		//
		// `none` USED TO BE UNCONDITIONALLY ILLEGAL ("kind 'none' does nothing"), and that made Celebrating
		// Light unshippable (spells.md 4.50 item 4 - the user's firework: "no damage just visual and sound").
		// A spell with an empty outcome set loads clean and still broadcasts spell_cast_resolved, but with
		// ZERO BEATS - and the client's whole visual AND its one-shot sound flag live inside the beat loop
		// (in_game_screen.cpp, `for (const spell_beat& beat : resolved.beats)`), so no beats is no sprite and
		// no sound: exactly the two things that spell exists for. Beats are emitted PER OUTCOME, so a purely
		// cosmetic spell needs an outcome that draws and applies nothing, and `none` is the only kind that
		// applies nothing.
		//
		// SO THE RULE IS CONDITIONAL RATHER THAN RELAXED: a `none` row that emits a beat is a legitimate
		// cosmetic outcome, and a `none` row that emits NO beat genuinely does nothing at all and is still
		// dropped. Do not re-tighten this to the unconditional form - the row it would delete is a firework.
		[[nodiscard]] static bool cosmetic_outcome_draws(int beat_mode) { return beat_mode != beat_mode_none; }

#ifdef DEF_CLAUDE_TESTING
		// THE VALIDATOR'S TABLE, driven with synthetic rows and no database. Its whole job is to turn an
		// authoring mistake into a boot warning instead of a silent nothing at cast time, so a rule that
		// quietly stopped firing would restore precisely the class of bug it exists to catch - and nothing in
		// a running game distinguishes "the row was dropped and logged" from "the row was never authored".
		//
		// The conditional `none` rule is the reason this exists now: it is the only rule here that answers
		// differently for two rows of the same kind, it was written to unblock ONE spell, and an unconditional
		// re-tightening would compile, pass every other check, and silently delete a firework.
		[[nodiscard]] static bool self_test_outcome_validator();

		// THE CLOSURE WALK AND THE MODEL'S PURE RULES, DRIVEN WITH SYNTHETIC FORESTS AND NO DATABASE. Every one
		// of these fails in the direction of a pass in a running game, which is why each is pinned by name:
		//
		//   - THAT AN ELEMENT CLOSES OVER `elemental` EXACTLY ONCE and carries no `magic` it did not declare. The
		//     first is the double-dip guard (a two-element spell must match a group row once); the second is
		//     4.73b's retirement of the cast floor, and a floor quietly reinstated would pass every damage number
		//     in the game while making every spell match a future Magic-only rule.
		//   - THAT `melee` CLOSES TO melee_pass_aspects() AND `magic` TO magic_pass_aspects(). The three melee
		//     sites and the status tick use those CONSTANTS, so a forest that disagreed would split "what the
		//     data says" from "what the swing carries" with no symptom until a rule keyed the gap.
		//   - THAT THE DISPLAY PROJECTION NAMES THE RIGHT CODE, Magic -> 0 included.
		//   - THAT AN 0111 FOREST IS DETECTED AS UNSEEDED, and that the fallback set is caught by a ward on EITHER
		//     keying - the property that keeps Magic Protection working on a database behind 0112.
		//   - THAT A HOSTILE PARENT CHAIN TERMINATES. A cycle in `aspects.parent_id` is a boot that never
		//     returns, and no seeded row can produce one, so nothing but this can tell whether the bound is there.
		[[nodiscard]] static bool self_test_aspect_closure();

		// THE SHIPPED ROWS, READ FROM THE CATALOG RATHER THAN RESTATED - the same shape, and for the same reason,
		// as self_test_damage_output_composition's Berserk half: a fixture that copies authored data is a second
		// copy of it with nothing keeping the two in step.
		//
		// It asks the forest for each contracted code BY NAME (the one check that catches damage.h and world.db
		// 0112 disagreeing), asserts the thirteen spells 4.73 reclassified to Magic by name, and asserts no spell
		// carries `physical`, `melee` or `arrow`. On a world.db below 0112 it asserts the FALLBACK instead - every
		// spell carrying exactly magic_pass_aspects() - and logs the skip of the seeded half, so a run that
		// proved only the fallback says so rather than passing quietly.
		[[nodiscard]] static bool self_test_seeded_aspect_sets(const spell_service& spells);
#endif

	private:
		std::unordered_map<int, spell_definition> m_spells;             // by spells.id
		std::unordered_map<std::string, int> m_by_name;                 // spell_name -> spells.id
		std::unordered_map<int, status_effect_definition> m_statuses;   // by status_effects.id
		// THE DAMAGE-TYPE FOREST (world.db `aspects`), by code. KEPT PAST LOAD only because the boot line and the
		// self-test read it back; nothing on the damage path touches it, because every spell's closure was
		// already computed into spell_definition::aspects before load() returned. Below 0112 it holds whatever
		// that database's forest held, and none of it was used (m_damage_model_seeded).
		std::unordered_map<int, aspect_node> m_aspects;                 // by aspects.id (= damage_type)
		// THE GATE THE LOADER TOOK (hb::shared::game::damage_model_seeded): true when `aspects` holds the hidden
		// `elemental` group. False means every spell carries magic_pass_aspects() and displays its legacy
		// `spells.element`, and the boot logged that as an error.
		bool m_damage_model_seeded = false;
		// EVERY outcome set, kept past load rather than discarded with the loader's local. A spell copies the
		// set it names into its own `outcomes`; this is the only way to reach a set that no spell owns, which
		// is exactly what a field's payload set is.
		std::unordered_map<int, std::vector<spell_outcome_def>> m_outcome_sets; // by spell_outcome_sets.id
	};

} // namespace hb::server
