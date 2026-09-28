#include "world_runtime.h"

#include "shared/game/dialogue.h"
#include "shared/game/spell.h"
#include "shared/game/spell_magnitude.h"
#include "shared/net/protocol.h"
#include "shared/util/log.h"
#include "shared/util/self_test.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// THE WORLD RUNTIME'S SELF-TESTS, and nothing else. Every function here is a static member of
// world_runtime declared in world_runtime.h's DEF_CLAUDE_TESTING block, every one is called only from
// app.cpp's run_self_test, and none is called from world_runtime.cpp - which is what made this the one
// seam in a 16,000-line file that could be cut with no header change at all (.claude/design/plans/
// cleanup_backlog.md section 3a).
//
// FOUR SELF-TESTS DELIBERATELY DID NOT COME, and they are still in world_runtime.cpp beside the code
// they drive: self_test_aim_tolerance, self_test_line_splash_footprint, self_test_ground_field_rules and
// self_test_move_rate_budget. Each one reaches a symbol in one of that file's anonymous namespaces
// (spell_target_tolerance_tiles; pack_tile_key; same_field_slot + pack_field_hit_key;
// min_move_interval_seconds + move_burst_steps), and moving them would mean promoting six file-private
// symbols into a shared header - which is precisely the cost the other seams were rejected for. A split
// that pays it buys nothing the four tests do not already have where they stand.
//
// WHAT THIS FILE COVERS, by area rather than by a running total (a total goes stale the moment a check
// is added, and nothing here counts them - see the next paragraph): loot-table rolls and stat-weighted
// regen; multi-strike/splash footprints and outcome magnitude scaling; the status-effect stack end to
// end (composition, gating, ticking, immunity, reapply-strongest, what a death sheds) and its wire
// encoding; movement (step occupancy, speed composition, landing and summon-placement search) and
// summon behaviour (follow, target inheritance, chase-drop reasons); action gating (self-harm,
// damage-break and other action-break rules, stat-gate notices, the death action lock and resurrect
// eligibility); damage composition (output and damage-type models) and the no-damage-zone and
// status-immunity gates; the magic shop's learn gate and the order it refuses in, and the shop's wire
// messages (sizes, round trips, the row cap); chat jumble; and the pre-entry connection timeout.
//
// A SPLIT IS COMPILE-CHECKED, NOT BEHAVIOUR-CHECKED. That used to be guarded by an exact check count
// this comment quoted and world_self_test_verify.ps1 was meant to reproduce - it never did (the script
// only asserts that nothing logged "self-test FAIL" and that the run reported PASSED; see
// src/tools/scripts/world_self_test_verify.ps1), so the count drifted out of truth the first time a
// check was added after it was written and nothing noticed. A test that stops being registered still
// fails silently and in the direction of a pass; catching that means reading this file and
// app.cpp's run_self_test, not trusting a number in a comment.

namespace hb::server
{

#ifdef DEF_CLAUDE_TESTING
	bool world_runtime::self_test_roll_group_pick()
	{
		hb::shared::util::self_test_checks check;

		// CREATE FOOD'S SHAPE: two create_item outcomes sharing one group at equal weight, plus an ungrouped
		// outcome that must be invisible to the pick.
		constexpr int food_group = 1;
		constexpr int meat_id = 10;
		constexpr int bread_id = 11;
		constexpr int ungrouped_id = 12;
		std::vector<spell_outcome_def> outcomes(3);
		outcomes[0].id = meat_id;
		outcomes[0].roll_group = food_group;
		outcomes[0].roll_weight = 1;
		outcomes[1].id = bread_id;
		outcomes[1].roll_group = food_group;
		outcomes[1].roll_weight = 1;
		outcomes[2].id = ungrouped_id;
		outcomes[2].roll_group = 0;
		outcomes[2].roll_weight = 1;

		// 50/50 EXACTLY, checked as boundaries rather than as a sample: the whole ticket range is two values
		// and each names a different member. A drifted walk (an off-by-one on the subtraction) shows up here
		// as both tickets naming the same item, which a run of casts could easily be mistaken for.
		check(pick_roll_group_winner(outcomes, food_group, 1) == meat_id,
		      "roll_group: ticket 1 of 2 picks the first member");
		check(pick_roll_group_winner(outcomes, food_group, 2) == bread_id,
		      "roll_group: ticket 2 of 2 picks the second member");

		// AN UNGROUPED OUTCOME IS NEVER A CANDIDATE, whatever the ticket - it always applies, so it must not
		// be able to win (or lose) somebody else's pick.
		check(pick_roll_group_winner(outcomes, food_group, 1) != ungrouped_id &&
		          pick_roll_group_winner(outcomes, food_group, 2) != ungrouped_id,
		      "roll_group: an ungrouped outcome never wins a group");
		check(pick_roll_group_winner(outcomes, 99, 1) == 0, "roll_group: a group with no members picks nothing");

		// UNEQUAL WEIGHTS take a proportional slice of the range, and the boundary between them is exact.
		outcomes[0].roll_weight = 3;
		outcomes[1].roll_weight = 1;
		check(pick_roll_group_winner(outcomes, food_group, 1) == meat_id &&
		          pick_roll_group_winner(outcomes, food_group, 3) == meat_id,
		      "roll_group: weight 3 of 4 owns tickets 1-3");
		check(pick_roll_group_winner(outcomes, food_group, 4) == bread_id,
		      "roll_group: weight 1 of 4 owns ticket 4 alone");

		// WEIGHT 0 CAN NEVER WIN. Legal in the schema (the CHECK allows it) and it means "authored but
		// disabled", so it must occupy no part of the range at all rather than winning on ticket 1.
		outcomes[0].roll_weight = 0;
		outcomes[1].roll_weight = 2;
		check(pick_roll_group_winner(outcomes, food_group, 1) == bread_id &&
		          pick_roll_group_winner(outcomes, food_group, 2) == bread_id,
		      "roll_group: a weight-0 member never wins");

		// A GROUP WITH NO POSITIVE WEIGHT picks nothing rather than defaulting to its first member. The caller
		// skips the whole group in that case, and spell_service names the fault at boot.
		outcomes[1].roll_weight = 0;
		check(pick_roll_group_winner(outcomes, food_group, 1) == 0,
		      "roll_group: an all-zero-weight group picks nothing");

		return check.ok();
	}

	bool world_runtime::self_test_regen_stat_weighting()
	{
		hb::shared::util::self_test_checks check;

		// THE SEEDED CAPS, taken from a default-constructed config rather than retyped, so this test describes
		// whatever parse_combat_config actually seeds instead of a copy of it that can drift.
		const combat_config seeded = parse_combat_config(nlohmann::json::object());
		constexpr int stat_floor = hb::shared::net::character_stat_base;
		const int stat_cap = seeded.stat_cap_per;
		const leveling_config levels;
		const int max_level = levels.max_level;
		// a comparison that survives the arithmetic being reassociated - these are shares of a cap, not money
		constexpr double tolerance = 1e-9;
		const auto near_equal = [](double a, double b) { return std::abs(a - b) <= tolerance; };
		const auto build = [&](int mag, int spi, int vit, int level)
		{
			stat_block s;
			s.strength = stat_floor;
			s.vitality = vit;
			s.dexterity = stat_floor;
			s.intelligence = stat_floor;
			s.magic = mag;
			s.spirit = spi;
			s.agility = stat_floor;
			s.level = level;
			return s;
		};
		const auto amount_frac = [&](const regen_config& cfg, const stat_block& s)
		{ return regen_weight_fraction(cfg.amount, s, stat_cap, max_level); };
		const auto interval_frac = [&](const regen_config& cfg, const stat_block& s)
		{ return regen_weight_fraction(cfg.interval, s, stat_cap, max_level); };

		// THE RAMP'S THREE POINTS, pinned first: every share below is a percentage OF A RAMP, so a ramp that
		// stopped hitting 0 at the floor and 1 at the cap would leave every later case testing a different claim
		// than the one it reads as making.
		check(near_equal(ramp_fraction(stat_floor, stat_floor, stat_cap), 0.0), "regen ramp: the floor is 0");
		check(near_equal(ramp_fraction(stat_cap, stat_floor, stat_cap), 1.0), "regen ramp: the cap is 1");
		check(near_equal(ramp_fraction(stat_floor - 5, stat_floor, stat_cap), 0.0) &&
		          near_equal(ramp_fraction(stat_cap + 5, stat_floor, stat_cap), 1.0),
		      "regen ramp: clamped at both ends");
		// LEVEL RAMPS BETWEEN ITS OWN ENDS. Run through the stat ramp instead, a level 1 character would sit at
		// exactly 0 too - which is why this needs the level 10 case to tell the two apart: on the LEVEL ramp that
		// is 9/159, on the stat ramp it would be 0, and level's authored share would silently do nothing for the
		// first ten levels of every character's life.
		check(near_equal(ramp_fraction(1, 1, max_level), 0.0), "regen ramp: level 1 is the bottom of the level ramp");
		check(near_equal(ramp_fraction(max_level, 1, max_level), 1.0), "regen ramp: max level is the top");
		check(ramp_fraction(stat_floor, 1, max_level) > 0.0,
		      "regen ramp: level uses its own floor, not the stat floor");

		// THE MP SHARES ARE THE USER'S RULING - MAG 65%, Spirit 25%, the rest INT and level - so they are pinned
		// as numbers. A change to any of them is a design decision and should have to edit this line to land.
		check(near_equal(seeded.regen_mp.amount.terms.at("mag"), 0.65) &&
		          near_equal(seeded.regen_mp.amount.terms.at("spi"), 0.25),
		      "regen mp: the amount is MAG 0.65 / Spirit 0.25");
		check(near_equal(seeded.regen_mp.interval.terms.at("spi"), 0.65) &&
		          near_equal(seeded.regen_mp.interval.terms.at("mag"), 0.25),
		      "regen mp: the interval mirrors it - Spirit 0.65 / MAG 0.25");
		const auto sums_to_one = [&](const regen_weights& w)
		{
			double sum = 0.0;
			for (const auto& [term, share] : w.terms)
			{
				sum += share;
			}
			return near_equal(sum, 1.0);
		};
		check(sums_to_one(seeded.regen_mp.amount) && sums_to_one(seeded.regen_mp.interval) &&
		          sums_to_one(seeded.regen_hp.amount) && sums_to_one(seeded.regen_hp.interval) &&
		          sums_to_one(seeded.regen_sp.amount) && sums_to_one(seeded.regen_sp.interval),
		      "regen weights: every seeded map sums to 1.0 (the shares are percentages of a cap)");

		// A MAXED CHARACTER GETS THE WHOLE CAP AND A FLOOR CHARACTER NONE OF IT. This is the property the
		// sum-to-1.0 rule exists to produce, and it is what makes amount_bonus_max readable as "the most a tick
		// can be scaled" rather than "the most one stat can contribute, times however many stats there are".
		const stat_block maxed = build(stat_cap, stat_cap, stat_cap, max_level);
		stat_block maxed_all = maxed;
		maxed_all.intelligence = stat_cap;
		check(near_equal(amount_frac(seeded.regen_mp, maxed_all), 1.0) &&
		          near_equal(interval_frac(seeded.regen_mp, maxed_all), 1.0),
		      "regen mp: a character capped in every named stat reaches the whole cap");
		const stat_block floored = build(stat_floor, stat_floor, stat_floor, 1);
		check(near_equal(amount_frac(seeded.regen_mp, floored), 0.0) &&
		          near_equal(interval_frac(seeded.regen_mp, floored), 0.0),
		      "regen mp: a character at the floor everywhere gets none of it");

		// THE ACCEPTANCE TEST FOR THE WHOLE CHANGE: a MAG-dumping mage must get LESS amount than the old rule
		// gave, because the old rule handed the entire amount cap to MAG alone. 0.65 rather than 1.00 is exactly
		// the "reduce MAG's MP regen" half of the user's sentence, and it is the one number that would still look
		// perfectly healthy in play if it had quietly stayed at 1.00.
		const stat_block mag_dumper = build(stat_cap, stat_floor, stat_floor, 1);
		check(near_equal(amount_frac(seeded.regen_mp, mag_dumper), 0.65),
		      "regen mp: a capped-MAG / floor-Spirit mage gets 0.65 of the amount cap, not all of it");
		check(near_equal(interval_frac(seeded.regen_mp, mag_dumper), 0.25),
		      "regen mp: that same mage gets only 0.25 of the interval cut - Spirit is the frequency stat");
		// AND THE OTHER HALF: Spirit alone now buys more frequency than MAG alone does, which is the whole of
		// "spirit should control both, but more on the frequency". Comparing the two DIRECTLY rather than
		// checking each against a constant is what pins the ORDERING even if both numbers are retuned later.
		const stat_block spirit_caster = build(stat_floor, stat_cap, stat_floor, 1);
		check(interval_frac(seeded.regen_mp, spirit_caster) > interval_frac(seeded.regen_mp, mag_dumper),
		      "regen mp: Spirit buys more frequency than MAG does");
		check(amount_frac(seeded.regen_mp, mag_dumper) > amount_frac(seeded.regen_mp, spirit_caster),
		      "regen mp: MAG still buys more amount than Spirit does");
		check(amount_frac(seeded.regen_mp, spirit_caster) > 0.0,
		      "regen mp: Spirit contributes to the amount too, rather than only to the frequency");

		// HP AND SP WERE NOT ASKED TO CHANGE, so they are checked against the OLD arithmetic explicitly: the
		// pre-map rule was amount = amount_bonus_max * primary_ramp and cut = interval_cut_max_old * (primary_ramp
		// + secondary_ramp), with the old cut cap being half of what the maps are seeded with. Reproducing that
		// for a lopsided stat spread - not just at the floor and the cap, where almost any weighting agrees - is
		// what says the new vocabulary re-expressed these two pools rather than quietly retuning them.
		constexpr double old_hp_interval_cut_max = 0.20; // what regen_hp.interval_cut_max was before the maps
		const stat_block tank = build(stat_floor, 60, stat_cap, 40); // capped VIT, middling Spirit
		const double vit_ramp = ramp_fraction(tank.vitality, stat_floor, stat_cap);
		const double spi_ramp = ramp_fraction(tank.spirit, stat_floor, stat_cap);
		check(near_equal(seeded.regen_hp.amount_bonus_max * amount_frac(seeded.regen_hp, tank),
		                 seeded.regen_hp.amount_bonus_max * vit_ramp),
		      "regen hp: the amount is VIT alone, exactly as before the weight maps");
		check(near_equal(seeded.regen_hp.interval_cut_max * interval_frac(seeded.regen_hp, tank),
		                 old_hp_interval_cut_max * (vit_ramp + spi_ramp)),
		      "regen hp: the interval cut is the old VIT + Spirit sum, exactly as before");
		// SP IS THE SINGLE-STAT POOL, and the one most likely to be broken by a change like this: Spirit is its
		// PRIMARY with no partner at all, so a scheme that reserved a share for a second stat, or that split a
		// cap in half by default, would silently halve stamina recovery for every character in the game while
		// looking like a tidy generalisation. It is a one-entry map against an UNdoubled cap for that reason.
		const stat_block runner = build(stat_floor, 60, stat_floor, 40);
		check(near_equal(amount_frac(seeded.regen_sp, runner), spi_ramp) &&
		          near_equal(interval_frac(seeded.regen_sp, runner), spi_ramp),
		      "regen sp: Spirit alone carries both axes, undiluted by an absent partner");
		check(near_equal(seeded.regen_sp.interval_cut_max, old_hp_interval_cut_max),
		      "regen sp: its interval cap is NOT doubled - it has no second stat to share with");

		// MIS-AUTHORED SHARES CANNOT BREAK A CAP. Parse warns about a bad sum; evaluation still has to hold the
		// line, because a cap that an authoring slip can exceed is not a cap - and this is the failure that would
		// reach a live server as "regen is fine, but that one build regenerates absurdly fast".
		regen_weights overweight;
		overweight.terms = {{"mag", 3.0}};
		check(near_equal(regen_weight_fraction(overweight, maxed, stat_cap, max_level), 1.0),
		      "regen weights: shares summing past 1.0 are clamped to the cap");
		regen_weights empty;
		check(near_equal(regen_weight_fraction(empty, maxed, stat_cap, max_level), 0.0),
		      "regen weights: an empty map contributes nothing rather than defaulting to everything");
		regen_weights unknown;
		unknown.terms = {{"luck", 1.0}};
		check(near_equal(regen_weight_fraction(unknown, maxed, stat_cap, max_level), 0.0),
		      "regen weights: an unrecognized term contributes nothing");

		return check.ok();
	}

	bool world_runtime::self_test_multi_strike_footprint()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;

		// --- THE PREDICATE, which IS the acceptance test for the whole feature ---
		//
		// "strike_count 1 with scatter_radius 0 is exactly today's behaviour, so every existing row is
		// unchanged by construction" is true only while is_multi_strike says no to that pair - the resolver
		// hangs the entire new path off this one answer.
		spell_outcome_def single;
		check(!is_multi_strike(single), "multi-strike: the default 1 strike / 0 scatter is NOT multi-strike");
		spell_outcome_def volley;
		volley.strike_count = 3;
		check(is_multi_strike(volley), "multi-strike: a strike_count above 1 is multi-strike");
		spell_outcome_def scattered;
		scattered.scatter_radius = 2;
		check(is_multi_strike(scattered), "multi-strike: a scatter_radius above 0 is multi-strike on its own");

		// --- THE CLIP: THE DAMAGED AREA IS max(scatter, splash) (PM, 2026-09-07, amended the same day) ---
		//
		// Energy Strike's shape exactly: "a 3x3 damage area with splash damage per strike" is scatter 1 with
		// splash 1, and without the clip that is a 5x5 and the sentence contradicts itself. Driven from the
		// CORNER of the square, which is where an unclipped splash escapes furthest. The box here is
		// max(1, 1) = 1, so this case is byte-identical under both spellings of the rule - which is the point:
		// it is the regression guard for the seven seeded outcomes the amendment must not move.
		constexpr int anchor_x = 50;
		constexpr int anchor_y = 40;
		constexpr int scatter = 1;
		constexpr int splash = 1;
		const game::tile_coord anchor{anchor_x, anchor_y};
		std::vector<strike_point> strikes{{{anchor_x - scatter, anchor_y - scatter}, 0}};
		std::vector<game::tile_coord> tiles;
		std::vector<tile_source> tile_sources;
		collect_strike_footprint(strikes, splash, anchor, scatter, tiles, tile_sources);
		check(tiles.size() == 4, "multi-strike: a corner strike's 3x3 splash clips to 4 tiles inside a 3x3 box");
		// THE PARALLEL VECTOR IS A CONTRACT, not a convenience: the sweep indexes both with one subscript, so
		// a length that drifts is an out-of-range read on the very next tile rather than a wrong number.
		check(tile_sources.size() == tiles.size(),
		      "multi-strike: every footprint tile carries exactly one roll index");
		// THE BOX IS PASSED IN rather than closed over, because the whole amendment is that it is no longer
		// always the scatter: a helper that assumed the scatter would agree with every case below by
		// construction and prove nothing about the one case the change exists for.
		const auto inside_box = [&](const std::vector<game::tile_coord>& list, int box_radius)
		{
			for (const game::tile_coord& tile : list)
			{
				if (tile.x < anchor_x - box_radius || tile.x > anchor_x + box_radius ||
				    tile.y < anchor_y - box_radius || tile.y > anchor_y + box_radius)
				{
					return false;
				}
			}
			return true;
		};
		check(inside_box(tiles, strike_box_radius(scatter, splash)),
		      "multi-strike: no clipped tile escapes the damage box");

		// EVERY strike of a full volley, checked together - the property is about the OUTCOME's area, so one
		// strike staying inside is not the claim. Three corners plus the centre still damage nine tiles and
		// not one more, which is the size the player was promised.
		tiles.clear();
		tile_sources.clear();
		strikes = {{{anchor_x - scatter, anchor_y - scatter}, 0},
		           {{anchor_x + scatter, anchor_y + scatter}, 1},
		           {{anchor_x + scatter, anchor_y - scatter}, 2},
		           {{anchor_x, anchor_y}, 3}};
		collect_strike_footprint(strikes, splash, anchor, scatter, tiles, tile_sources);
		check(inside_box(tiles, strike_box_radius(scatter, splash)),
		      "multi-strike: a whole volley's splash stays inside the damage box");
		// EVERY STRIKE IS REPRESENTED IN THE ROLL INDICES, which is what makes the per-strike stagger and the
		// per-strike hit cap addressable at all: a footprint that lost track of whose tile is whose would hand
		// the whole volley one offset and one budget again.
		const auto threw_strike = [&tile_sources](int roll_index)
		{
			return std::any_of(tile_sources.begin(), tile_sources.end(),
			                   [roll_index](const tile_source& source)
			                   { return source.strike_index == roll_index; });
		};
		check(threw_strike(0) && threw_strike(3),
		      "multi-strike: the footprint names the first and last strike that produced it");
		// --- EACH STRIKE'S OWN TILE IS ITS IMPACT, AND EXACTLY ONE TILE PER STRIKE IS (user, 2026-09-07) ---
		//
		// *"Each 'strike' i.e. each beat, should have a single tile of base damage ... with splash damage if
		// specified"*. Four strikes therefore mark four direct entries out of the volley's whole footprint -
		// no more (which would spread full damage) and no fewer (which would leave a strike with no impact at
		// all). Asserted as a COUNT because both failure modes read as an ordinary spell hitting slightly
		// wrong, which is the sort of thing a play session rationalises.
		const auto direct_count = [&tile_sources]
		{
			return std::count_if(tile_sources.begin(), tile_sources.end(),
			                     [](const tile_source& source) { return source.direct; });
		};
		check(direct_count() == static_cast<std::ptrdiff_t>(strikes.size()),
		      "multi-strike: every strike marks exactly one impact tile and the rest of its square is splash");

		// --- OVERLAPS ARE NOT DEDUPLICATED, which is the point of "splash per strike" ---
		//
		// Two strikes on one tile must produce TWO applications there, so whoever stands on it takes the
		// volley twice (subject to the caps on the pending cast). A set here would look tidier and would
		// quietly make a tight volley worth less than a loose one.
		tiles.clear();
		tile_sources.clear();
		strikes = {{{anchor_x, anchor_y}, 0}, {{anchor_x, anchor_y}, 1}};
		collect_strike_footprint(strikes, 0, anchor, scatter, tiles, tile_sources);
		check(tiles.size() == 2, "multi-strike: two strikes on one tile stay two applications, not one");
		// AND THEY ARE TOLD APART, which since 2026-09-07 is the difference between two sprites and one: the
		// beat path draws per strike precisely because these two entries are no longer interchangeable.
		check(tile_sources.size() == 2 && tile_sources[0].strike_index != tile_sources[1].strike_index,
		      "multi-strike: two strikes on one tile keep their separate roll indices");
		// AND BOTH ARE DIRECT. One tile, two strikes, two impacts - a target standing there takes the volley
		// twice at FULL strength, because the splash rule is about distance from a strike and this tile is
		// distance 0 from both. De-duplicating, or marking the second as splash "because the tile was already
		// taken", would quietly make a tight volley worth less than a loose one all over again.
		check(tile_sources.size() == 2 && tile_sources[0].direct && tile_sources[1].direct,
		      "multi-strike: two strikes on one tile are two IMPACTS, not one impact and one splash");

		// --- THE AMENDMENT ITSELF: A CONCENTRATED VOLLEY THAT STILL SPREADS (PM, 2026-09-07) ---
		//
		// Mass Lightning Arrow's shape, and the ONLY case the two spellings of the rule disagree on: "Mass
		// Lightning Arrow should be multiple hits on a single tile but spread damage as well" (user). scatter 0
		// puts every strike on the anchor and radius 1 spreads each one over the 3x3 around it. Under the
		// scatter-only box the damaged area was a single tile and the spread was clipped away entirely, so the
		// request was unsatisfiable - which is the whole reason the box became max(scatter, splash).
		constexpr int scatter_none = 0;
		constexpr int splash_none = 0;
		constexpr int stacked_count = 3;
		constexpr int tiles_in_3x3 = 9;
		tiles.clear();
		tile_sources.clear();
		strikes = {{{anchor_x, anchor_y}, 0}, {{anchor_x, anchor_y}, 1}, {{anchor_x, anchor_y}, 2}};
		collect_strike_footprint(strikes, splash, anchor, scatter_none, tiles, tile_sources);
		check(tiles.size() == stacked_count * tiles_in_3x3,
		      "multi-strike: scatter 0 with splash 1 spreads every strike over the full 3x3");
		check(inside_box(tiles, strike_box_radius(scatter_none, splash)),
		      "multi-strike: a scatter-0 volley's damage box is its splash, not the one anchor tile");
		// AND THE STACK IS STILL A STACK. The spread is the half that was missing; it must be ADDED to
		// "multiple hits on a single tile", never traded for it, so the anchor still takes all N.
		check(std::count(tiles.begin(), tiles.end(), anchor) == stacked_count,
		      "multi-strike: scatter 0 still lands every strike on the anchor tile");

		// A SPLASH OF 0 IS THE GENUINELY DEGENERATE END: the box is max(0, 0) and collapses to the anchor, so
		// N strikes damage exactly that tile N times and nothing else. This is what the scatter-0 case used to
		// assert for a splash of ANY size, and it stays true for the one splash that should produce it.
		tiles.clear();
		tile_sources.clear();
		collect_strike_footprint(strikes, splash_none, anchor, scatter_none, tiles, tile_sources);
		check(tiles.size() == stacked_count,
		      "multi-strike: scatter 0 with no splash damages the anchor tile alone");

		// THE CLIP STILL BITES AT THE WIDENED BOX, which is the half of this amendment that is easiest to
		// lose: max() makes the box bigger, it does not remove the clip. A strike in the corner of the SCATTER
		// splashing 2 would reach 3 tiles from the anchor unclipped, and the box is 2, so it reaches 2.
		constexpr int wide_splash = 2;
		// x and y each run [anchor - scatter, anchor + wide_splash] - the far side is what the box clips.
		constexpr int clipped_span = 4;
		tiles.clear();
		tile_sources.clear();
		strikes = {{{anchor_x + scatter, anchor_y + scatter}, 0}};
		collect_strike_footprint(strikes, wide_splash, anchor, scatter, tiles, tile_sources);
		check(inside_box(tiles, strike_box_radius(scatter, wide_splash)),
		      "multi-strike: a splash wider than the scatter is still clipped, to the wider box");
		check(tiles.size() == clipped_span * clipped_span,
		      "multi-strike: a corner strike splashing 2 inside a 5x5 box covers 16 tiles, not 25");

		// No strikes (every one of them rolled off the map) damages nothing at all rather than falling back to
		// the anchor - the volley missed, and a footprint invented here would be damage nobody aimed.
		tiles.clear();
		tile_sources.clear();
		strikes.clear();
		collect_strike_footprint(strikes, splash, anchor, scatter, tiles, tile_sources);
		check(tiles.empty(), "multi-strike: a volley with no surviving strike damages nothing");

		// --- THE AUTHORED STAGGER (spell_outcomes.strike_step_ms; reversed 2026-09-07) ---
		//
		// The derived stagger this replaces was not wrong arithmetic, it was too SMALL to see, so the property
		// worth pinning is that the authored step is what separates the strikes and the ramp still rides under
		// it. Driven through the one expression both the wire beat and the damage deadline read.
		constexpr int ramp_ms = 200;
		constexpr int step_ms = 120;
		bool clamped = false;
		check(strike_beat_offset_ms(ramp_ms, 0, step_ms, clamped) == ramp_ms,
		      "stagger: the first strike is due at its tile's ramp and nothing more");
		check(strike_beat_offset_ms(ramp_ms, 3, step_ms, clamped) == ramp_ms + 3 * step_ms,
		      "stagger: strike i adds i x strike_step_ms on top of the ramp");
		check(!clamped, "stagger: an ordinary volley does not touch the wire ceiling");
		// A STEP OF 0 IS THE OLD BEHAVIOUR EXACTLY, which is the acceptance test for the reversal: every row
		// that does not author the column resolves byte-identically to what it did before.
		check(strike_beat_offset_ms(ramp_ms, 7, strike_step_none_ms, clamped) == ramp_ms,
		      "stagger: strike_step_ms 0 reproduces the derived-era offset for every strike");
		// THE CEILING, which is the half that cannot be seen in play: past it two strikes collapse onto one
		// offset, so the flag has to be raised rather than the schedule quietly flattening.
		clamped = false;
		check(strike_beat_offset_ms(ramp_ms, max_strike_count - 1, max_beat_offset_ms, clamped) ==
		          max_beat_offset_ms,
		      "stagger: a volley past the u16 ceiling clamps to it rather than wrapping");
		check(clamped, "stagger: hitting the ceiling is reported, not silent");

		return check.ok();
	}

	bool world_runtime::self_test_splash_damage_share()
	{
		hb::shared::util::self_test_checks check;

		// --- 100 IS THE IDENTITY, which is the acceptance test for the whole feature ---
		//
		// "Seeded at 100, not one number moves" has to be a property of this function rather than a claim
		// about its rounding, because every row in the catalogue resolves through it the moment the column
		// exists. Driven over a range rather than at one value: a rounding change that broke the identity
		// would break it in the middle of the band, not at 0.
		bool identity = true;
		constexpr int identity_span = 200;
		for (int rolled = 0; rolled <= identity_span; ++rolled)
		{
			identity = identity && splash_scaled_magnitude(rolled, splash_damage_pct_full) == rolled;
		}
		check(identity, "splash: 100% returns every roll untouched");

		// --- THE OTHER END: 0 MEANS NO SPLASH DAMAGE, and the floor must not lift it ---
		//
		// The floor below exists so a small splash never rounds away to nothing, and the one value it must
		// NOT rescue is the percentage that says "damage the impact tile alone". These two assertions are the
		// pair - either one alone would pass a wrong implementation.
		check(splash_scaled_magnitude(100, splash_damage_pct_none) == 0,
		      "splash: 0% pays nothing at all, whatever the roll");
		check(splash_scaled_magnitude(1, splash_damage_pct_none) == 0,
		      "splash: 0% is not lifted to the floor by a roll of 1");
		// A RESISTED HIT ROLLED 0 AND STAYS 0. It reaches this function like any other application, and the
		// floor would otherwise invent a point of damage out of a hit that was resisted outright.
		check(splash_scaled_magnitude(0, 50) == 0, "splash: a roll of 0 stays 0 and is never floored up");

		// --- THE FLOOR ITSELF, which is the rule that keeps this from re-creating the bug it fixes ---
		//
		// A splash that silently deals nothing reads to a player exactly like "there is no splash damage",
		// which is the report this column answers. So a non-zero percentage of a non-zero roll always pays at
		// least one point - including the case that motivated it, a 1-damage roll halved.
		check(splash_scaled_magnitude(1, 50) == splash_damage_floor,
		      "splash: a 1-damage roll at 50% pays 1, never 0");
		check(splash_scaled_magnitude(3, 1) == splash_damage_floor,
		      "splash: the smallest non-zero percentage still pays the floor");

		// --- THE ROUNDING, pinned at the boundary where it is decided ---
		//
		// Half away from zero, matching the std::lround the occupancy graze and the magic mitigation use, so
		// the three reductions on one damage path do not each round a different way. 5 at 50% is 2.5 and pays
		// 3; 7 at 50% is 3.5 and pays 4.
		check(splash_scaled_magnitude(5, 50) == 3, "splash: an exact half rounds away from zero (2.5 -> 3)");
		check(splash_scaled_magnitude(7, 50) == 4, "splash: an exact half rounds away from zero (3.5 -> 4)");
		check(splash_scaled_magnitude(8, 50) == 4, "splash: 50% of 8 is 4");
		check(splash_scaled_magnitude(10, 25) == 3, "splash: 25% of 10 rounds 2.5 up to 3");
		// A PERCENTAGE ABOVE 100 CANNOT REACH HERE - the loader clamps it - but if one ever did it must not
		// turn a splash into a harder hit than the impact it splashed from, which would invert the rule.
		check(splash_scaled_magnitude(10, 150) == 10, "splash: a percentage above 100 cannot exceed the roll");

		// --- WHAT PAYS EXPERIENCE (grants_experience; sql agent, 2026-09-07) ---
		//
		// The gate is the PAYLOAD and not the geometry, and both halves matter. An impact tile always pays.
		// A splashed tile pays only where the outcome authors no falloff at all - which is every row in the
		// catalogue today, so the collapse migration cannot quietly start paying experience for splash and
		// the chill winds cannot quietly stop paying it for their storm.
		check(takes_full_payload(50, true), "payload: an impact tile always took the full payload");
		check(!takes_full_payload(50, false), "payload: a splashed tile of a reduced outcome did not");
		check(takes_full_payload(splash_damage_pct_full, false),
		      "payload: with no falloff authored, every tile took the full payload");
		check(!takes_full_payload(splash_damage_pct_none, false),
		      "payload: a 0% splash tile took nothing and is paid for nothing");

		return check.ok();
	}

	bool world_runtime::self_test_status_tick_readout()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t victim_id = 8801;
		constexpr std::uint32_t source_id = 8802;
		constexpr int applied = 11;
		const hb::shared::net::spell_hit tick = make_status_tick_hit(victim_id, source_id, applied, false);

		check(tick.target_id == victim_id && tick.caster_id == source_id && tick.amount == applied &&
		          tick.killed == 0,
		      "status tick: the readout names the victim, the applier and the health ACTUALLY taken");
		// THE THREE DELIBERATE ZEROES. Each is an honest "no answer" and each would read as an oversight to a
		// later reader; a test is the only place that distinction survives.
		check(tick.cast_id == 0, "status tick: cast_id is 0 - a tick belongs to NO cast, and 0 already means "
		                         "that (m_next_cast_id starts at 1 for this reason)");
		check(tick.spell_id == 0, "status tick: spell_id is 0 - a status is not a spell, and the status "
		                          "catalogue is shared with items and potions");
		check(tick.element == static_cast<std::uint8_t>(game::damage_element::magic),
		      "status tick: element is 0, now named Magic - the status catalogue carries no element column, the "
		      "wards judge a tick as the Magic element, and the field is unread because spell_id is 0");
		// LANDED, NEVER RESISTED OR IMMUNE: the resist roll happened once, when the status was applied. A
		// `resisted` here would print the word instead of the number and lose the damage entirely.
		check(tick.result == static_cast<std::uint8_t>(game::spell_hit_result::landed) && tick.splash == 0,
		      "status tick: a tick always LANDED and is never splash - it has no footprint to be the edge of");
		check(make_status_tick_hit(victim_id, source_id, applied, true).killed == 1,
		      "status tick: a killing tick carries the killed flag, so the corpse retires the same way a "
		      "killing blow's does");
		const std::optional<hb::shared::net::spell_hit> trip =
			hb::shared::net::spell_hit::deserialize(tick.serialize());
		check(trip.has_value() && trip->target_id == victim_id && trip->caster_id == source_id &&
		          trip->amount == applied && trip->cast_id == 0,
		      "status tick: the message round-trips - the readout is a real spell_hit, not a shape that only "
		      "compiles");

		return check.ok();
	}

	bool world_runtime::self_test_step_occupancy()
	{
		hb::shared::util::self_test_checks check;
		// the occupancies are exact halves and quarters of a step window, so they compare exactly under a
		// tolerance far tighter than any rounding the caller then applies
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		// The step under test: (4,4) -> (5,4), running from t = 10 to t = 11.
		constexpr int from_x = 4, from_y = 4, dest_x = 5, dest_y = 4;
		constexpr double started = 10.0, ends = 11.0;
		const auto at = [&](int x, int y, double now)
		{ return step_occupancy(dest_x, dest_y, from_x, from_y, started, ends, x, y, now); };

		// SETTLED: a zero-length window is the never-moved / warped / spawned case, and it must read as wholly
		// on the destination. This is the stationary regression in one line - every occupied tile in a cast
		// that finds no movers pays out at exactly 1.
		check(near(step_occupancy(dest_x, dest_y, from_x, from_y, 0.0, 0.0, dest_x, dest_y, 500.0), 1.0),
		      "occupancy: a settled entity is wholly on its tile");
		check(near(step_occupancy(dest_x, dest_y, from_x, from_y, 0.0, 0.0, from_x, from_y, 500.0), 0.0),
		      "occupancy: a settled entity has left its origin entirely");

		// THE FOUR CASES OF 4.4b, as one rule.
		check(near(at(from_x, from_y, 10.0), 1.0), "occupancy: just leaving - the origin still holds all of it");
		check(near(at(dest_x, dest_y, 10.0), 0.0), "occupancy: just leaving - none of it has arrived yet");
		check(near(at(from_x, from_y, 10.25), 0.75) && near(at(dest_x, dest_y, 10.25), 0.25),
		      "occupancy: a quarter through - 0.75 behind, 0.25 ahead");
		check(near(at(from_x, from_y, 10.75), 0.25) && near(at(dest_x, dest_y, 10.75), 0.75),
		      "occupancy: three quarters through - 0.25 behind, 0.75 ahead");
		check(near(at(from_x, from_y, 11.0), 0.0) && near(at(dest_x, dest_y, 11.0), 1.0),
		      "occupancy: arrived - the origin pays nothing and the destination pays in full");
		check(near(at(from_x, from_y, 99.0), 0.0) && near(at(dest_x, dest_y, 99.0), 1.0),
		      "occupancy: long past the step, still wholly on the destination");

		// THE PROPERTY THAT MAKES IT SAFE: whatever the instant, an entity is worth exactly one full hit
		// spread over its two tiles. Nobody dodges a corridor by standing on a boundary and nobody pays twice.
		bool sums_to_one = true;
		for (int step = 0; step <= 100; ++step)
		{
			const double now = started + (ends - started) * (static_cast<double>(step) / 100.0);
			sums_to_one = sums_to_one && near(at(from_x, from_y, now) + at(dest_x, dest_y, now), 1.0);
		}
		check(sums_to_one, "occupancy: origin + destination == 1 at every point of the step");

		// A TILE THAT IS NEITHER END pays nothing, however far through the step the entity is.
		check(near(at(9, 9, 10.5), 0.0), "occupancy: an unrelated tile pays nothing");

		// THE STALE-ORIGIN GUARD. A snap that moved the entity without clearing its recorded origin - a warp,
		// a rejected-step snap-back - leaves an origin that is no longer one tile away, and it must contribute
		// nothing rather than resurrect a tile the entity is nowhere near.
		check(near(step_occupancy(dest_x, dest_y, 40, 40, started, ends, 40, 40, 10.5), 0.0),
		      "occupancy: a stale origin two tiles away is refused");

		return check.ok();
	}

	bool world_runtime::self_test_speed_composition()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;
		// the factors under test are halves, thirds and their products, so they compare far inside a tolerance
		// this loose - which is deliberately wider than the arithmetic needs, because this test is pinning a
		// RULE and must not start failing over a last-bit difference in how a product is rounded
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		// Compose a list exactly as gates_of does: start at normal, fold each status in, invert once.
		const auto scale_of = [](std::initializer_list<double> factors)
		{
			double composed = game::speed_modifier_factor_normal;
			for (const double factor : factors)
			{
				composed = fold_speed_factor(composed, factor);
			}
			return speed_scale_of(composed);
		};

		// The two numbers the live catalogue actually authors, and the ones a chilled player feels.
		constexpr double chill = 0.667;   // status_effects.speed_modifier_factor on Chill - the 1999 Frozen
		constexpr double haste = 1.5;     // what Haste (spells.md 4.50 item 17) would author, when it exists

		// NOTHING ON THE ENTITY is the case every un-statused entity in the world takes, and the one that must
		// cost nothing: an empty fold is exactly normal, so no cadence anywhere is multiplied by 1.0000001.
		check(near(scale_of({}), 1.0), "speed: no statuses composes to exactly normal");
		// A status that does not touch the column carries the 1.0 default and must be invisible here - a
		// poison tick has no opinion about speed and folding it in must not create one.
		check(near(scale_of({game::speed_modifier_factor_normal, game::speed_modifier_factor_normal}), 1.0),
		      "speed: statuses at the 1.0 default leave the pace alone");

		// ONE REDUCTION - the only case reachable in a running game today. 0.667 speed is 1.5x action time.
		check(near(scale_of({chill}), 1.0 / chill), "speed: one chill stretches actions to 1.5x");

		// ONE INCREASE ALONE, unreachable until Haste exists: it must actually take effect rather than being
		// clipped back to normal, which is what the pre-0078 integer column would have done to it.
		check(near(scale_of({haste}), 1.0 / haste), "speed: one haste alone shortens actions to two thirds");

		// AN INCREASE AND A REDUCTION - the user's ruling, and the case the whole change exists for. 1.5 *
		// 0.667 is 1.0005, so a hasted chill is a hair off normal rather than the slow winning outright.
		check(near(scale_of({haste, chill}), 1.0 / (haste * chill)),
		      "speed: a haste against a chill composes to ~normal");
		// AND IN THE OTHER ORDER, which is what makes "increase first, then reduction" a non-statement: a
		// product is commutative, so the rule needs no ordering pass and cannot acquire an order bug.
		check(near(scale_of({haste, chill}), scale_of({chill, haste})),
		      "speed: composition does not depend on the order statuses were applied");

		// TWO REDUCTIONS COMPOUND. This is the case the user ruled on directly and the one an earlier shape
		// deliberately prevented, so it is pinned with their own numbers rather than the catalogue's: two 50%
		// reductions are 0.25 speed, not 0.5 - a quarter of the pace, four times the action time.
		check(near(scale_of({0.5, 0.5}), 1.0 / 0.25), "speed: two 50% reductions compound to 0.25");
		check(near(scale_of({chill, chill}), 1.0 / (chill * chill)), "speed: two chills compound, and do not tie");

		// TWO INCREASES COMPOUND SYMMETRICALLY. Stated because an earlier rule made them select instead, so
		// this is the half of the reversal that is easy to forget to change. Nothing caps this direction.
		check(near(scale_of({haste, haste}), 1.0 / (haste * haste)), "speed: two hastes compound, and do not tie");

		// THE FLOOR, and it is the GAME RULE: two 50% slows land exactly on it, and a third must change
		// nothing at all rather than pushing on toward a standstill.
		check(near(scale_of({0.5, 0.5, 0.5}), 1.0 / game::speed_modifier_factor_composed_minimum),
		      "speed: a third 50% reduction cannot slow past the 0.25 floor");
		check(near(scale_of({0.5, 0.5, 0.5}), scale_of({0.5, 0.5})),
		      "speed: piling on more slows past the floor changes nothing");
		check(near(scale_of({0.5, 0.5, 0.5, 0.5, 0.5, 0.5}), 1.0 / game::speed_modifier_factor_composed_minimum),
		      "speed: six reductions still bottom out at the floor and no further");
		// THE FLOOR IS THE WHOLE SAFETY STORY, so the worst action time this can ever hand a cadence is a
		// finite 4x - there is no separate divisor guard to check because there is no divisor left to protect.
		check(near(scale_of({0.5, 0.5, 0.5}), 4.0), "speed: the slowest possible pace is 4x action time");
		// AND IT DOES NOT BITE ABOVE ITSELF: two chills compose to ~0.445, comfortably clear of 0.25, so the
		// floor must not be quietly rounding ordinary stacking up to it.
		check(scale_of({chill, chill}) < 1.0 / game::speed_modifier_factor_composed_minimum,
		      "speed: ordinary stacking above the floor is left alone");

		// A DEGENERATE ROW cannot invert or stop the pace. Nothing clamps an individual factor any more - the
		// world.db CHECK (> 0) is what keeps rows sane - so the composed floor is the only thing standing
		// between a bad row on an older database and a divide that means nothing.
		const double zeroed = speed_scale_of(0.0);
		check(std::isfinite(zeroed) && near(zeroed, 4.0), "speed: a zero product floors rather than dividing by zero");
		const double negated = speed_scale_of(-1.0);
		check(std::isfinite(negated) && near(negated, 4.0), "speed: a negative product cannot invert the pace");

		return check.ok();
	}

	bool world_runtime::self_test_status_gate_composition()
	{
		hb::shared::util::self_test_checks check;

		// THE THREE ROWS 4.50 ITEMS 15, 16 AND 19 ARE, written as data because that is exactly what they are.
		// None of these needs a line of spell-specific code: Hold Person and Paralyze both set blocks_move and
		// nothing else, Inhibition Casting sets blocks_cast, and the engine has honoured all four gates since
		// the status wave. What is worth pinning is that the COMPOSITION never loses one - and that the hold
		// pair really is gate-identical, since what separates them is a duration and one boolean that is not a
		// gate at all.
		//
		// THE NAMES ARE THE SHIPPED ONES (world.db 0097: immobile 9, paralyzed 10, berserk 11, inhibited 12),
		// so a reader can put a failing line next to a real row. Nothing here READS them - the fixtures are
		// hand-built and no database is opened - so a rename cannot break this test, only date it.
		status_effect_definition hold_person;
		hold_person.internal_name = "immobile";
		hold_person.blocks_move = true;
		hold_person.breaks_on_damage = true;

		status_effect_definition paralyze;
		paralyze.internal_name = "paralyzed";
		paralyze.blocks_move = true;
		// blocks_attack IS DELIBERATELY 0, and this fixture said otherwise until the SQL agent challenged it
		// while seeding the rows (2026-09-08). The reading it had - "Paralyze is the absolute one, so it takes
		// the swing too" - is not what "absolute" means here: 4.50 item 16 glosses it as "the one that does not
		// release on damage", the user's spec separates the pair ONLY on the break rule and the duration, and
		// world.db 0096's applied header states outright that the two "share blocks_move and differ in exactly
		// one behaviour". So the pair is GATE-IDENTICAL and this fixture now mirrors the shipped row.
		//
		// (spell_service.h's older aside that "blocks_move + blocks_cast IS Paralyze" is an ILLUSTRATION of how
		// a status is built out of columns, written long before the user specified the spell. It is not a third
		// reading of the design, and it should not be mistaken for one.)

		status_effect_definition inhibition;
		inhibition.internal_name = "inhibited";
		inhibition.blocks_cast = true;

		status_effect_definition berserk; // a boon: it gates nothing at all
		berserk.internal_name = "berserk";
		berserk.positive = true;

		const auto fold = [](std::initializer_list<const status_effect_definition*> statuses)
		{
			status_gates gates;
			for (const status_effect_definition* status : statuses)
			{
				gates = fold_action_gates(gates, *status);
			}
			return gates;
		};

		// NOTHING ON THE ENTITY gates nothing. The case every un-statused entity in the world takes.
		const status_gates none = fold({});
		check(!none.blocks_move && !none.blocks_attack && !none.blocks_cast && !none.blocks_pickup,
		      "gates: no statuses gates no action");

		// A BOON GATES NOTHING. Berserk is the first non-elemental positive status the catalogue will carry,
		// and a fold that let a status with every column at its default impose a gate would be catastrophic
		// and invisible - it would read as "sometimes you just cannot move".
		const status_gates boon = fold({&berserk});
		check(!boon.blocks_move && !boon.blocks_attack && !boon.blocks_cast && !boon.blocks_pickup,
		      "gates: a status authoring no gate imposes none");

		// HOLD PERSON IS A MOVEMENT GATE AND ONLY A MOVEMENT GATE. The spec says "it immobilizes", not "it
		// disables" - a held player may still swing at whatever is next to them and may still cast. Pinned
		// because widening it is the easy mistake and would silently turn the breakable hold into the
		// absolute one, erasing the whole point of the pair.
		const status_gates held = fold({&hold_person});
		check(held.blocks_move && !held.blocks_attack && !held.blocks_cast && !held.blocks_pickup,
		      "gates: hold person stops movement and nothing else");

		// THE PAIR IS GATE-IDENTICAL, and that is the assertion worth making rather than a lazy one. Hold
		// Person and Paralyze impose exactly the same gate; everything that separates them - 30 s against 15 s,
		// breakable against absolute - lives in the duration and in breaks_on_damage, which
		// self_test_damage_break_rule pins. Written as an equality so that giving either row a gate the other
		// does not have fails HERE, at boot, instead of showing up in play as "paralyze feels different in a
		// way I cannot name".
		const status_gates paralyzed = fold({&paralyze});
		check(paralyzed.blocks_move && !paralyzed.blocks_attack && !paralyzed.blocks_cast &&
		          !paralyzed.blocks_pickup,
		      "gates: paralyze stops movement and nothing else");
		check(paralyzed.blocks_move == held.blocks_move && paralyzed.blocks_attack == held.blocks_attack &&
		          paralyzed.blocks_cast == held.blocks_cast && paralyzed.blocks_pickup == held.blocks_pickup,
		      "gates: hold person and paralyze impose the SAME gates - they differ on breaks_on_damage");

		// INHIBITION CASTING TOUCHES ONLY THE CAST. A silence that also rooted its victim would be a hold
		// nobody authored, and the two spells are priced 26 INT apart precisely because they are not the same.
		const status_gates silenced = fold({&inhibition});
		check(!silenced.blocks_move && !silenced.blocks_attack && silenced.blocks_cast && !silenced.blocks_pickup,
		      "gates: inhibition casting stops casting and nothing else");

		// OR, NOT LAST-WINS. Two statuses each gating one thing must gate BOTH - a fold that assigned rather
		// than ORed would let the second status hand back what the first took, and the failure would only
		// appear when two statuses happened to overlap, which nothing seeded can currently produce.
		const status_gates both = fold({&hold_person, &inhibition});
		check(both.blocks_move && both.blocks_cast, "gates: two statuses compose by OR, not by last-wins");
		// AND A BOON CANNOT UNSET AN AFFLICTION'S GATE, in either order. A held, berserk player is still held.
		check(fold({&hold_person, &berserk}).blocks_move && fold({&berserk, &hold_person}).blocks_move,
		      "gates: a boon folded over a hold cannot release it, in either order");

		// --- THE COLUMNS world.db 0101 ADDED TO THIS STRUCT ---
		//
		// THEY DID NOT ALL COMPOSE THE SAME WAY, AND THE THIRD ONE IS GONE. 0101 added a quantity here as
		// well as these two permissions - `cast_success_modifier_pct`, folded with `+=` and pinned by a
		// two-confusions-are-worse-than-one case that lived right below. world.db 0106 moved Confusion onto
		// `disguises_factions` (the 1999 spell is a faction lie and nothing else), the shift lost its last
		// author, and the field, the addend and that case went with it. What CANNOT go with it is the
		// knowledge: the fold is now uniformly OR, which makes "fold every field the same way" look like the
		// rule when it is not. The argument is kept in full on fold_action_gates itself, because a comment
		// there is read by the person about to add a field and a comment here is not.
		status_effect_definition invisibility;
		invisibility.internal_name = "invisibility";
		invisibility.positive = true;
		invisibility.hides_from_enemies = true;

		status_effect_definition illusion_movement;
		illusion_movement.internal_name = "illusion_movement";
		illusion_movement.inverts_movement = true;

		// NOTHING ON THE ENTITY LEAVES BOTH AT NEUTRAL.
		check(!none.concealed && !none.inverts_movement,
		      "gates: no statuses conceals nobody and reverses nothing");

		// EACH COLUMN REACHES ITS OWN FIELD AND NO OTHER. Two single-status folds, each asserting the fields
		// it must NOT have touched - which is what catches a copy-paste in fold_action_gates, the one failure
		// mode a "does it work" test cannot see.
		const status_gates hidden = fold({&invisibility});
		check(hidden.concealed && !hidden.inverts_movement && !hidden.blocks_move,
		      "gates: invisibility conceals and does nothing else");
		const status_gates reversed = fold({&illusion_movement});
		check(reversed.inverts_movement && !reversed.blocks_move && !reversed.concealed,
		      "gates: illusion movement reverses controls and does NOT immobilise");

		// AND A CONCEALING BOON CARRIES NOTHING ELSE WITH IT, in a mixed fold. The realistic live case - an
		// invisible, held player with reversed controls - must read as exactly one of each, not as any column
		// bleeding into another.
		const status_gates mixed = fold({&invisibility, &illusion_movement, &hold_person});
		check(mixed.concealed && mixed.inverts_movement && mixed.blocks_move && !mixed.blocks_cast,
		      "gates: a mixed set composes each column independently");

		return check.ok();
	}

	bool world_runtime::self_test_chat_jumble()
	{
		hb::shared::util::self_test_checks check;

		// CONFUSE LANGUAGE (#42) SCRAMBLES A LINE, and every property worth pinning here is a property of the
		// TRANSPORT rather than of the gibberish. The line has already passed the byte cap, the printable-ASCII
		// check and the emptiness check by the time it is jumbled, and a jumble that broke any of those would
		// send a message the receiving client's own validation could reject - which is a disconnect, not a
		// spell. Nothing here asserts what the letters ARE; that is deliberately unspecified.
		const std::string spoken = "meet me at the north gate";

		const std::string jumbled = jumble_chat_text(spoken, 12345);
		check(jumbled.size() == spoken.size(), "chat jumble: the scrambled line is the same LENGTH");

		// WORD BOUNDARIES SURVIVE AND NOTHING ELSE DOES. Keeping the spaces is what makes the result read as
		// somebody talking rather than as a transmission fault - the 1999 handler kept them for the same
		// reason - and it is the only structure the user's "impossible to see what other players are saying"
		// allows to remain.
		bool spaces_match = true;
		bool nothing_else_survived = true;
		for (std::size_t i = 0; i < spoken.size(); ++i)
		{
			if ((spoken[i] == ' ') != (jumbled[i] == ' '))
			{
				spaces_match = false;
			}
			else if (spoken[i] != ' ' && (jumbled[i] < 'a' || jumbled[i] > 'z'))
			{
				nothing_else_survived = false;
			}
		}
		check(spaces_match, "chat jumble: spaces are preserved exactly, in place");
		check(nothing_else_survived, "chat jumble: every non-space byte becomes a lowercase ASCII letter");

		// THE LINE IS ACTUALLY UNREADABLE. A jumble that returned its input would pass every property above
		// and do nothing at all - the exact silent-nothing shape this project keeps finding - so the one
		// assertion that says the spell WORKS is that the output differs from the input.
		check(jumbled != spoken, "chat jumble: the scrambled line is not the line that was spoken");

		// SEEDED, AND THE SEED IS WHAT MAKES IT VARY. Same seed, same output (which is what lets the
		// broadcast scramble ONCE and reuse the bytes for every confused listener); different seed, different
		// output (which is what stops the same sentence producing the same gibberish every time it is said).
		check(jumble_chat_text(spoken, 12345) == jumbled, "chat jumble: the same seed gives the same result");
		check(jumble_chat_text(spoken, 999) != jumbled, "chat jumble: a different seed gives a different result");

		// THE DEGENERATE INPUTS. An empty line cannot reach the broadcast (the emptiness check refuses it
		// first), and a line that is all spaces cannot either - both are pinned because the loop's shape, not
		// any guard, is what makes them safe, and a rewrite could easily lose that.
		check(jumble_chat_text("", 1).empty(), "chat jumble: an empty line stays empty");
		check(jumble_chat_text("   ", 1) == "   ", "chat jumble: a line of only spaces is unchanged");

		return check.ok();
	}

	bool world_runtime::self_test_self_harm_rule()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;

		constexpr bool affliction = true;
		constexpr bool boon = false;
		const auto harms = [](game::outcome_kind kind, bool status_is_affliction)
		{
			return outcome_harms_subject(static_cast<int>(kind), status_is_affliction);
		};

		// THE ROW THE USER REPORTED, and it is the reason this function exists: "Cancellation still does not
		// allow me to remove my own statuses." Cancellation is nine remove_status outcomes on a category-1
		// (offensive) spell, safe attack mode defaults ON, and the old self-skip tested CATEGORY - so every
		// self-cast was dropped silently, forever, for every player. This assertion is that fix, stated as a
		// rule rather than as a special case for one spell.
		check(!harms(game::outcome_kind::remove_status, affliction),
		      "self-harm: remove_status is NEVER harm - this is the Cancellation self-cast fix");

		// THE TWO THAT ARE HARM BY CONSTRUCTION. Safe attack mode exists to stop these two landing on you and
		// your allies, and losing either would mean standing in your own Blizzard with safe mode on.
		check(harms(game::outcome_kind::damage, boon) && harms(game::outcome_kind::drain_pool, boon),
		      "self-harm: damage and drain_pool are harm whatever else is true");

		// THE ONE KIND WHOSE ANSWER IS IN THE ROW IT NAMES, and both halves matter. A ward on yourself must
		// land with safe mode on (that is 4.58's sharpest edge and the reason the old test scoped itself to
		// `offensive` at all); your own Blizzard's chill must not.
		check(!harms(game::outcome_kind::apply_status, boon),
		      "self-harm: applying a POSITIVE status to yourself is not harm - self-wards still work");
		check(harms(game::outcome_kind::apply_status, affliction),
		      "self-harm: applying an AFFLICTION to yourself is harm - safe mode still protects you");

		// THE RESTORATIVES AND THE GRANTS, pinned as a group because the failure would be silent in exactly
		// the same way the Cancellation one was: a self-heal that never lands looks like a heal that healed
		// for zero.
		check(!harms(game::outcome_kind::heal, affliction) &&
		          !harms(game::outcome_kind::restore_pool, affliction) &&
		          !harms(game::outcome_kind::create_item, affliction) &&
		          !harms(game::outcome_kind::teleport, affliction) &&
		          !harms(game::outcome_kind::resurrect, affliction) &&
		          !harms(game::outcome_kind::scan_vitals, affliction) &&
		          !harms(game::outcome_kind::summon, affliction) && !harms(game::outcome_kind::none, affliction),
		      "self-harm: no restorative, grant, teleport, raise, scan, summon or cosmetic outcome is harm");

		// THE STATUS ARGUMENT IS READ FOR apply_status AND FOR NOTHING ELSE. Pinned as an equality across both
		// values so that a rewrite which started consulting it for, say, damage fails here rather than in a
		// fight - a damage row names no status, so the caller passes whatever its nullptr fallback said.
		check(harms(game::outcome_kind::damage, affliction) == harms(game::outcome_kind::damage, boon) &&
		          harms(game::outcome_kind::heal, affliction) == harms(game::outcome_kind::heal, boon),
		      "self-harm: the status polarity is consulted ONLY for apply_status");

		// ARMOR BREAK'S DURABILITY HALF IS NOT HARM ON ITS OWN, and this is a decision rather than an
		// oversight: the damage row it always travels beside is what safe mode protects the caster from, and
		// classifying both would put one decision in two places. Pinned so that flipping it is a deliberate
		// act with a failing test to acknowledge.
		check(!harms(game::outcome_kind::damage_durability, affliction),
		      "self-harm: damage_durability leans on its companion damage row and is not classified as harm");

		// AND A KIND NOBODY HAS CLASSIFIED IS NOT HARM, which is the direction that FAILS LOUDLY. A new
		// outcome defaulting to "harm" would be silently skipped on every self-cast - which is precisely the
		// bug this whole function was written to end - while defaulting to "not harm" makes a mistake visible
		// the first time somebody casts it on themselves.
		constexpr int not_a_kind = 999;
		check(!outcome_harms_subject(not_a_kind, affliction),
		      "self-harm: an unclassified kind is not harm, so a new outcome fails VISIBLY and not silently");

		return check.ok();
	}

	bool world_runtime::self_test_damage_break_rule()
	{
		hb::shared::util::self_test_checks check;

		// THE PAIR, AND THE PAIR IS THE DESIGN (spells.md 4.50 items 15-16). Hold Person is LONGER (30 s) and
		// breakable; Paralyze is SHORTER (15 s) and absolute. One column separates them, so one wrong read
		// collapses two spells into one - and the collapse is invisible in play, because a hold that ended
		// early and a hold that was always short look identical from inside the game.
		constexpr bool hold_person = true;   // status_effects.breaks_on_damage = 1
		constexpr bool paralyze = false;     // status_effects.breaks_on_damage = 0

		// A HARMFUL BLOW RELEASES THE BREAKABLE HOLD. The user's words: "Hold person released by damage".
		check(damage_breaks_status(-1, hold_person), "breaks_on_damage: a 1 hp blow releases hold person");
		check(damage_breaks_status(-999, hold_person), "breaks_on_damage: a lethal blow releases hold person");

		// AND NEVER THE ABSOLUTE ONE. "This is the one that does not release on damage" - the same blow, the
		// other row, the opposite answer.
		check(!damage_breaks_status(-1, paralyze), "breaks_on_damage: a blow does not release paralyze");
		check(!damage_breaks_status(-999, paralyze), "breaks_on_damage: a lethal blow does not release paralyze");

		// A HEAL IS NOT DAMAGE. Reachable in ordinary play the moment a healer stands next to a held ally, and
		// a positive delta that broke a hold would make Heal an accidental Cancellation.
		check(!damage_breaks_status(1, hold_person), "breaks_on_damage: a heal leaves hold person standing");
		check(!damage_breaks_status(999, hold_person), "breaks_on_damage: a large heal leaves hold person standing");

		// A ZERO DELTA IS NOT DAMAGE EITHER, and this is the case nothing else would catch. A peace-stance
		// swing and a swing inside a no-damage zone both call apply_health_delta with 0 - they announce a
		// motion and land nothing - so a `!= 0` reading here would let a player break a hold by miming a
		// punch, which is precisely the counterplay Paralyze is priced against.
		check(!damage_breaks_status(0, hold_person),
		      "breaks_on_damage: a zero blow (peace stance / no-damage zone) does not release a hold");
		check(!damage_breaks_status(0, paralyze), "breaks_on_damage: a zero blow does not release paralyze");

		// THE SAME THREE-WAY READING THE CAST CANCEL MAKES. Both rules live in apply_health_delta's harmful
		// branch and both must agree on what "harmful" is; if they ever disagree, a blow would break a hold
		// without breaking a cast or the reverse, and the two would have to be diagnosed separately.
		for (const int delta : {-5, 0, 5})
		{
			check(damage_breaks_status(delta, true) == (delta < 0),
			      "breaks_on_damage: the break agrees with the cast-cancel reading of the delta");
		}

		return check.ok();
	}

	bool world_runtime::self_test_action_break_rules()
	{
		hb::shared::util::self_test_checks check;

		// --- THREE CAUSES AGAINST THREE COLUMNS, THE WHOLE GRID (world.db 0104) ---
		//
		// THE FAILURE THIS PINS IS A COPY-PASTE, and it is the only one this rule has: three near-identical
		// booleans read by three near-identical call sites, where wiring `cast` to breaks_on_attack compiles,
		// runs, and produces a concealment that ends on the wrong action. In play that reads as "invisibility
		// is flaky" rather than as a bug, because the player has usually done several things by the time they
		// notice they are visible - which is exactly the class of fault a session rationalises instead of
		// reporting.
		//
		// WHAT THIS GRID DOES NOT PIN, STATED BECAUSE IT LOOKS LIKE IT DOES. status_breaks_on is a pure
		// column-to-cause map: it answers WHICH column a cause reads and says nothing whatever about WHEN the
		// cause is raised. So when the cast break moved from handle_spell_release to handle_spell_arm (user,
		// 2026-09-08) every assertion below passed untouched - correctly, because not one of them was ever
		// about the moment. The moment lives at the call site and in its comment, and there is no automated
		// pin on it, because a self-test here is pure and cannot drive a session through an arm. A reader who
		// takes a green grid as proof that the break fires at the right instant is reading more into it than
		// it says; the assertion strings below now name the moment so at least the CLAIM is on the page and
		// goes stale loudly if it moves again.
		//
		// A ROW PER COLUMN, each carrying ONLY its own flag, so a cause reading a neighbour's column fails
		// here rather than passing by coincidence.
		status_effect_definition on_damage;
		on_damage.breaks_on_damage = true;
		status_effect_definition on_cast;
		on_cast.breaks_on_cast = true;
		status_effect_definition on_attack;
		on_attack.breaks_on_attack = true;

		check(status_breaks_on(on_damage, status_break_cause::damage) &&
		          !status_breaks_on(on_damage, status_break_cause::cast) &&
		          !status_breaks_on(on_damage, status_break_cause::attack),
		      "action breaks: breaks_on_damage answers the damage cause (a harmful blow landed) and ONLY it");
		check(!status_breaks_on(on_cast, status_break_cause::damage) &&
		          status_breaks_on(on_cast, status_break_cause::cast) &&
		          !status_breaks_on(on_cast, status_break_cause::attack),
		      "action breaks: breaks_on_cast answers the cast cause (the wind-up STARTED, not the cast spent) "
		      "and ONLY it");
		check(!status_breaks_on(on_attack, status_break_cause::damage) &&
		          !status_breaks_on(on_attack, status_break_cause::cast) &&
		          status_breaks_on(on_attack, status_break_cause::attack),
		      "action breaks: breaks_on_attack answers the attack cause (the swing committed) and ONLY it");

		// THE DEFAULT ROW BREAKS ON NOTHING, which is what an unmigrated world.db reads on all three columns
		// and what every status seeded before 0104 keeps doing. A default that broke on anything would end
		// every ward in the catalogue the first time its carrier swung.
		const status_effect_definition unbreakable;
		check(!status_breaks_on(unbreakable, status_break_cause::damage) &&
		          !status_breaks_on(unbreakable, status_break_cause::cast) &&
		          !status_breaks_on(unbreakable, status_break_cause::attack),
		      "action breaks: a row authoring none of the three columns is ended by no action at all");

		// INVISIBILITY'S OWN SHAPE, all three at once (user, 2026-09-08: it "does go away on spell cast,
		// attacking, taking damage or detect invisibility"). The fourth condition is Detect Invisibility,
		// which is a remove_status outcome and needs no column - it is named here so the absence of a fourth
		// cause is recorded as a decision rather than looking like something left out.
		//
		// AND THE CAST HALF MEANS THE WIND-UP (user, same day: "invis should be removed on windup not cast").
		// Invisibility is the only row this ships on, so the moment that column names is, today, entirely a
		// statement about this spell: an invisible player who arms ANY spell is visible from that instant,
		// including one they cancel a moment later without ever casting it.
		status_effect_definition invisible;
		invisible.breaks_on_damage = true;
		invisible.breaks_on_cast = true;
		invisible.breaks_on_attack = true;
		check(status_breaks_on(invisible, status_break_cause::damage) &&
		          status_breaks_on(invisible, status_break_cause::cast) &&
		          status_breaks_on(invisible, status_break_cause::attack),
		      "action breaks: a row authoring all three columns is ended by every one of the three causes");

		// AND THE COLUMNS ARE INDEPENDENT. A status that survives its carrier's own spells but not their
		// blade is a spell nobody has authored yet, and it must be authorable without touching code - that is
		// the whole reason these are two columns and not one `breaks_on_action`. The independence matters
		// MORE now that the two fire at different points in an action's life: `attack` at the swing commit,
		// `cast` a whole wind-up before anything is spent. A row wanting one of those moments and not the
		// other has no way to say so if they are ever collapsed.
		status_effect_definition blade_only;
		blade_only.breaks_on_attack = true;
		check(!status_breaks_on(blade_only, status_break_cause::cast) &&
		          status_breaks_on(blade_only, status_break_cause::attack),
		      "action breaks: cast and attack are independently authorable, not one collapsed flag");

		// AN OUT-OF-RANGE CAUSE BREAKS NOTHING. Unreachable through the enum, and pinned because the direction
		// of the fallthrough is the safety property: a fourth cause added carelessly must leave statuses
		// standing rather than silently ending every one it is asked about.
		constexpr int not_a_cause = 99;
		check(!status_breaks_on(invisible, static_cast<status_break_cause>(not_a_cause)),
		      "action breaks: an unrecognised cause ends nothing, even on a row that breaks on all three");

		return check.ok();
	}

	bool world_runtime::self_test_indefinite_status_lifetime()
	{
		hb::shared::util::self_test_checks check;

		// --- A STATUS THAT HOLDS UNTIL SOMETHING ENDS IT (user, 2026-09-08) ---
		//
		// THE BUG THIS EXISTS TO MAKE UNWRITEABLE. The expiry sweep compared `expires_at <= now` inline, and
		// an indefinite status carries the sentinel 0.0 - so it was applied, broadcast, and swept away inside
		// one 2 ms poll. From a client that is not "the buff expired early", it is "the spell does nothing",
		// and the icon never appears long enough to see. Every assertion below is invisible in play for the
		// same reason: a status that never lands and a status that was never applied look identical.
		constexpr double now = 1234.5;
		constexpr double indefinite = status_indefinite_expiry;

		check(!status_expired(indefinite, now), "indefinite status: the sentinel has NOT expired at any time");
		check(!status_expired(indefinite, 0.0), "indefinite status: nor at time zero, before the loop moves");
		check(!status_expired(indefinite, 1.0e9),
		      "indefinite status: nor after a world has been up for thirty years");

		// AND A TIMED STATUS IS UNCHANGED, both sides of its deadline. The sentinel test must not have made
		// every status immortal, which is the way this change fails silently in the other direction: nothing
		// in a running game distinguishes "durations stopped working" from "everybody is well buffed".
		check(!status_expired(now + 1.0, now), "timed status: one still running has not expired");
		check(status_expired(now - 0.001, now), "timed status: one a millisecond past its deadline has");
		check(status_expired(now, now), "timed status: expiry is inclusive at the deadline, as it always was");

		// A NEGATIVE expires_at IS TREATED AS THE SENTINEL rather than as a deadline long past. Nothing writes
		// one - apply_status refuses a negative duration outright - so this pins the DIRECTION of the guard:
		// `<= 0` rather than `== 0`, so no float that arrived at a small negative can delete a status.
		check(!status_expired(-1.0, now), "indefinite status: a negative expiry reads as the sentinel, not as long past");

		// --- expiry_outlasts: THE COMPARISON THE REAPPLY POLICIES USE ---
		//
		// The sentinel sorts BELOW every real deadline while MEANING later than all of them, so a bare `>` is
		// wrong in both directions and both are pinned. The one that actually bites: a 60-second reapply
		// landing on an indefinite Invisibility and quietly putting a clock on it - the spell would look
		// correct for a minute and then end for no reason the player could name.
		check(!expiry_outlasts(now + 60.0, indefinite),
		      "indefinite status: a TIMED reapply never shortens an indefinite one to its own deadline");
		check(!expiry_outlasts(indefinite, indefinite),
		      "indefinite status: an indefinite reapply over an indefinite status changes nothing");
		check(expiry_outlasts(indefinite, now + 60.0),
		      "indefinite status: an INDEFINITE reapply lifts the clock off a timed status");

		// AND THE ORDINARY TIMED CASE IS UNTOUCHED - the never-shorten rule refresh and stack have always had.
		check(expiry_outlasts(now + 60.0, now + 30.0), "timed status: a longer reapply extends a shorter one");
		check(!expiry_outlasts(now + 30.0, now + 60.0), "timed status: a shorter reapply never cuts a longer one");
		check(!expiry_outlasts(now + 30.0, now + 30.0), "timed status: an identical reapply is not a change");

		return check.ok();
	}

	bool world_runtime::self_test_summon_placement_search()
	{
		hb::shared::util::self_test_checks check;

		// --- WHERE A CONJURED BODY GOES (user, 2026-09-08) ---
		//
		// DRIVEN WITH SYNTHETIC PREDICATES because the case that matters cannot be built in play: walling a
		// player into a single tile needs terrain nobody has authored, and the race that reaches the same
		// answer at resolution needs a second player to step into the last free tile during a wind-up.
		constexpr int origin_x = 50;
		constexpr int origin_y = 50;
		constexpr int radius = 3;
		int x = 0;
		int y = 0;

		// OPEN GROUND: something adjacent, never the origin. THE ORIGIN IS THE WHOLE BUG - the summoner is
		// standing on it - so "not the origin" is the single assertion this function was written for.
		const auto anything = [](int, int) { return true; };
		check(find_free_tile_near(origin_x, origin_y, radius, anything, x, y),
		      "summon placement: open ground finds a tile");
		check(!(x == origin_x && y == origin_y),
		      "summon placement: the summoner's OWN tile is never chosen - the bug this search exists to fix");
		check(std::max(std::abs(x - origin_x), std::abs(y - origin_y)) == 1,
		      "summon placement: on open ground the tile is ADJACENT - nearest ring first, not merely inside "
		      "the radius");

		// NEAREST FIRST, PROVEN AGAINST A REAL OBSTACLE rather than against an empty map. The whole ring at
		// distance 1 is refused, so the answer must come from ring 2 and must not skip past it to ring 3.
		const auto ring_one_blocked = [](int tile_x, int tile_y)
		{
			return std::max(std::abs(tile_x - origin_x), std::abs(tile_y - origin_y)) > 1;
		};
		check(find_free_tile_near(origin_x, origin_y, radius, ring_one_blocked, x, y),
		      "summon placement: a blocked adjacent ring does not refuse the summon");
		check(std::max(std::abs(x - origin_x), std::abs(y - origin_y)) == 2,
		      "summon placement: it steps out exactly one ring, not to the edge of the radius");

		// BOXED IN. A caster in a doorway with nowhere to put a wolf: every tile refused, so the search says
		// no rather than placing a creature inside a wall or on top of its summoner. This is the answer
		// summon_placement_blocked turns into a refusal BEFORE the mana is spent.
		const auto nothing = [](int, int) { return false; };
		check(!find_free_tile_near(origin_x, origin_y, radius, nothing, x, y),
		      "summon placement: a boxed-in summoner is refused rather than placed anywhere");

		// THE ANSWER IS ALWAYS INSIDE THE RADIUS. Pinned against a predicate that would happily accept a tile
		// far outside it, because a ring walk that ran one past its bound would conjure creatures through
		// walls in a way no play session would attribute to the radius.
		const auto far_away_only = [](int tile_x, int tile_y)
		{
			return std::max(std::abs(tile_x - origin_x), std::abs(tile_y - origin_y)) == radius;
		};
		check(find_free_tile_near(origin_x, origin_y, radius, far_away_only, x, y) &&
		          std::max(std::abs(x - origin_x), std::abs(y - origin_y)) == radius,
		      "summon placement: the search reaches the last ring and stops there");
		check(!find_free_tile_near(origin_x, origin_y, radius - 1, far_away_only, x, y),
		      "summon placement: a smaller radius never reaches a tile outside it");

		// A NON-POSITIVE RADIUS SEARCHES NOTHING. The configuration refuses such a value and keeps the
		// default, so this is unreachable through worldserver.json - it is pinned because the alternative
		// implementation (starting the ring walk at 0) would place the creature on the summoner at radius 0,
		// which is precisely the reported bug arriving through a dial.
		check(!find_free_tile_near(origin_x, origin_y, 0, anything, x, y),
		      "summon placement: radius 0 searches nothing at all and never falls back to the origin tile");
		check(!find_free_tile_near(origin_x, origin_y, -1, anything, x, y),
		      "summon placement: a negative radius searches nothing either");

		// DETERMINISTIC. The same map answers the same tile every time - which is what makes the boxed-in
		// case reproducible and this whole function pinnable. A random pick would buy nothing: one body per
		// tile already stops a second summon taking the first one's place.
		int repeat_x = 0;
		int repeat_y = 0;
		check(find_free_tile_near(origin_x, origin_y, radius, ring_one_blocked, x, y) &&
		          find_free_tile_near(origin_x, origin_y, radius, ring_one_blocked, repeat_x, repeat_y) &&
		          x == repeat_x && y == repeat_y,
		      "summon placement: the search is deterministic - the same ground answers the same tile");

		return check.ok();
	}

	bool world_runtime::self_test_landing_tile_search()
	{
		hb::shared::util::self_test_checks check;

		// --- TWO PLAYERS MUST NEVER OCCUPY THE SAME TILE (the user, 2026-09-15) ---
		//
		// Driven with synthetic predicates for the same reason self_test_summon_placement_search is: the case
		// that matters - a fresh character's spawn tile already held by dozens of other players - needs no
		// real map, database or session, just a predicate that says so. resolve_landing_tile is what world
		// entry, warp/teleport/revive/recall arrival and standing up in place all now share, so pinning it
		// here pins the rule everywhere it is used.
		constexpr int spawn_x = 130;
		constexpr int spawn_y = 37;
		constexpr int radius = 30; // tile_recovery_radius_tiles - pinned to the real ceiling, not a stand-in
		int x = 0;
		int y = 0;

		// THE COMMON CASE PAYS NO SEARCH AT ALL: an unoccupied tile is handed back exactly as given, not the
		// first ring around it - resolve_landing_tile must not go looking when there is nothing to find.
		const auto always_free = [](int, int) { return true; };
		check(resolve_landing_tile(spawn_x, spawn_y, radius, always_free, x, y) && x == spawn_x && y == spawn_y,
		      "landing tile: an unoccupied tile is used as-is, no search needed");

		// OCCUPIED: only the spawn tile itself is taken. The search must step off it onto the nearest ring
		// rather than refuse or, worse, hand the tile out anyway.
		const auto only_spawn_taken = [](int cx, int cy) { return !(cx == spawn_x && cy == spawn_y); };
		check(resolve_landing_tile(spawn_x, spawn_y, radius, only_spawn_taken, x, y) &&
		          !(x == spawn_x && y == spawn_y),
		      "landing tile: a taken tile is never handed out - the search steps off it");
		check(std::max(std::abs(x - spawn_x), std::abs(y - spawn_y)) == 1,
		      "landing tile: the nearest free ring is used, not a further one");

		// BOXED IN: nothing anywhere is free - refuse, the same way an unresolvable spawn already does, rather
		// than placing a second body on the one tile that IS free (there is none here).
		const auto nothing_free = [](int, int) { return false; };
		check(!resolve_landing_tile(spawn_x, spawn_y, radius, nothing_free, x, y),
		      "landing tile: a fully boxed-in tile is refused rather than handed out anyway");

		// REFUSAL IS BOUNDED AT EXACTLY THE CONFIGURED RADIUS, not "eventually" (the user, 2026-09-15: refusal
		// happens only when nothing within 30 tiles is free). Free ground exists just past the radius, one
		// ring out, and a search capped at 30 must still refuse rather than reaching past its own limit for
		// it. This is what "refuse only after 30" actually pins - the boundary, not merely that a boxed-in
		// tile is eventually refused.
		const auto free_just_past_radius = [](int cx, int cy)
		{ return std::max(std::abs(cx - spawn_x), std::abs(cy - spawn_y)) > radius; };
		check(!resolve_landing_tile(spawn_x, spawn_y, radius, free_just_past_radius, x, y),
		      "landing tile: free ground one ring past the radius is never found - the search does not reach "
		      "past its own limit");

		// THE OTHER HALF OF THE SAME BOUNDARY: free ground exists ONLY at the last ring (30), so finding it
		// proves the search is not quietly capped SHORT of the configured radius either.
		const auto free_only_at_last_ring = [](int cx, int cy)
		{ return std::max(std::abs(cx - spawn_x), std::abs(cy - spawn_y)) == radius; };
		check(resolve_landing_tile(spawn_x, spawn_y, radius, free_only_at_last_ring, x, y) &&
		          std::max(std::abs(x - spawn_x), std::abs(y - spawn_y)) == radius,
		      "landing tile: the search reaches the full 30-tile radius rather than giving up short of it");

		// THE MEASURED SHAPE OF THE BUG, not a hypothetical one (2026-09-15: 1000 fresh characters landed on
		// 26 tiles of a single row, ~38 to a tile). A several-row-thick packed band around the spawn tile - not
		// just the one tile - must be stepped clear of; a fix that only checked the single destination tile
		// would pass every case above and still stack players one row over.
		constexpr int band_half_height = 3; // rows spawn_y-3..spawn_y+3 are all taken, mirroring the cluster
		constexpr int band_x_min = 119;
		constexpr int band_x_max = 144; // the reported column span (26 tiles)
		const auto packed_band = [](int cx, int cy)
		{
			const bool in_row_band = cy >= spawn_y - band_half_height && cy <= spawn_y + band_half_height;
			const bool in_column_span = cx >= band_x_min && cx <= band_x_max;
			return !(in_row_band && in_column_span);
		};
		check(resolve_landing_tile(spawn_x, spawn_y, radius, packed_band, x, y) &&
		          std::max(std::abs(x - spawn_x), std::abs(y - spawn_y)) == band_half_height + 1,
		      "landing tile: a several-row packed cluster (2026-09-15's measured shape) is stepped clear of "
		      "entirely, not just off by one tile");

		// A CLUSTER WIDER THAN THE OLD RADIUS STILL LANDS EVERYONE, now that the ceiling is 30 (the user,
		// 2026-09-15: 12 covers at most ~625 tiles before terrain and NPCs thin it out - a crowded town, or
		// the very 1000-bot burst that found this bug, would still have had hundreds of players refused
		// outright). Every tile within 20 rings of the spawn tile is blocked - wider than the OLD radius
		// could ever escape, narrower than the NEW one - so this is the direct, checkable proof the widening
		// was necessary and not merely cosmetic.
		constexpr int wide_block_radius = 20;
		constexpr int old_radius = 12; // tile_recovery_radius_tiles before the user widened it
		const auto wide_block = [](int cx, int cy)
		{ return std::max(std::abs(cx - spawn_x), std::abs(cy - spawn_y)) > wide_block_radius; };
		check(!resolve_landing_tile(spawn_x, spawn_y, old_radius, wide_block, x, y),
		      "landing tile: the OLD 12-tile radius could not have escaped a 20-ring-wide cluster - the "
		      "incident this widening exists for");
		check(resolve_landing_tile(spawn_x, spawn_y, radius, wide_block, x, y) &&
		          std::max(std::abs(x - spawn_x), std::abs(y - spawn_y)) == wide_block_radius + 1,
		      "landing tile: the NEW 30-tile radius clears a cluster wider than the old one could ever escape");

		return check.ok();
	}

	bool world_runtime::self_test_pre_entry_timeout()
	{
		hb::shared::util::self_test_checks check;

		// --- A SOCKET THAT NEVER ENTERS HAS NO TIMEOUT, UNTIL NOW (2026-09-15; reworked the same day from an
		//     idle-reset design to a FIXED deadline - the user's call: an idle reset let a trickle of traffic,
		//     valid or malformed, hold a socket open forever, which is exactly the gap this exists to close) ---
		//
		// Driven entirely with doubles - no socket, no client_session - because pre_entry_timed_out is a pure
		// predicate over (enter_request_received, accepted_at_seconds, now, timeout) by design, so this can pin
		// the boundary exactly without standing up a connection.
		constexpr double accepted = 100.0;
		constexpr double timeout = 20.0;

		check(!pre_entry_timed_out(false, accepted, accepted, timeout),
		      "pre-entry timeout: the instant of accept is never timed out");
		check(!pre_entry_timed_out(false, accepted, accepted + timeout, timeout),
		      "pre-entry timeout: exactly at the deadline is not yet past it (strictly greater, not equal)");
		check(pre_entry_timed_out(false, accepted, accepted + timeout + 0.001, timeout),
		      "pre-entry timeout: one moment past the deadline is timed out");

		// A SESSION WHOSE world_enter_request HAS LANDED HAS NO DEADLINE OF THIS KIND, however stale
		// accepted_at_seconds is left - nothing reads that field again once enter_request_received is true, so
		// the predicate must ignore it outright rather than reading a long-stale accept stamp as if it still
		// meant something.
		check(!pre_entry_timed_out(true, accepted, accepted + 10'000.0, timeout),
		      "pre-entry timeout: a session whose enter request has landed is never timed out, no matter how "
		      "stale the accept stamp is left");

		// TRAFFIC BEFORE THE ENTER REQUEST DOES NOT EXTEND THE DEADLINE - the opposite of this predicate's
		// previous idle-reset behavior, and the same numbers the old test used to prove that behavior, now
		// proving its opposite. Under the old design, activity at accepted+50 pushed the deadline out to
		// accepted+50+timeout, so `now` one second under THAT pushed-out deadline was not yet timed out. Under
		// this fixed design accepted_at_seconds never moves off the original accept stamp regardless of any
		// traffic in between, so that exact same `now` is 69s past a deadline that is still only 20s wide.
		constexpr double late_activity = accepted + 50.0;
		check(pre_entry_timed_out(false, accepted, late_activity + timeout - 1.0, timeout),
		      "pre-entry timeout: traffic before the enter request does not push the deadline out - fixed from "
		      "accept, not idle time");

		return check.ok();
	}

	bool world_runtime::self_test_damage_output_composition(const spell_service& spells)
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		const auto factor_of = [](std::initializer_list<double> factors)
		{
			double composed = game::damage_modifier_factor_normal;
			for (const double factor : factors)
			{
				composed = fold_damage_output_factor(composed, factor);
			}
			return composed;
		};

		// A SYNTHETIC FIXTURE THAT NAMES NOTHING, and the naming is the fix. It used to be `berserk = 1.5`,
		// commented as "what a Berserk row on `physical` would author" - and world.db 0099 then moved that row
		// to 2.0 (1999's `iAP_SM *= 2`, Game.cpp:53947) while this line went on saying 1.5 and went on PASSING,
		// because it is arithmetic over a literal and reads no row. A fixture that claims to name authored data
		// is a second copy of it with nothing keeping the two in step. This one is just "some boon above 1.0",
		// which is all the composition rules below actually need; the SHIPPED row is asserted separately, and
		// is read from the catalog.
		constexpr double boost = 1.5;

		// THE IDENTITY, AND IT IS THE ACCEPTANCE TEST FOR THE WHOLE CHANGE. Every status seeded today leaves
		// damage_modifier_factor at its 1.0 default, so status_damage_output_scale returns exactly normal on
		// every swing and every spell in the running game. If this ever stops being exact, EVERY damage number
		// in the game moved on the day the read was added - which is the one outcome a play session would
		// misread as tuning.
		check(near(factor_of({}), game::damage_modifier_factor_normal),
		      "damage output: no statuses composes to exactly normal");
		check(near(factor_of({game::damage_modifier_factor_normal, game::damage_modifier_factor_normal}),
		           game::damage_modifier_factor_normal),
		      "damage output: statuses at the 1.0 default leave the number alone");
		for (const int raw : {0, 1, 7, 40, 999})
		{
			check(scale_damage_output(raw, game::damage_modifier_factor_normal) == raw,
			      "damage output: a factor of exactly 1.0 returns the roll untouched");
		}

		// A PRODUCT, NOT A SELECTION - the same shape as the speed factor and the OPPOSITE of defense_bonus's
		// sum. Two boons compound; nothing wins outright. Nothing can reach this today (Berserk cannot stack
		// with itself), which is exactly why it is pinned here rather than left to be rediscovered.
		check(near(factor_of({boost, boost}), boost * boost),
		      "damage output: two boons compound rather than one winning");
		check(near(factor_of({boost, 0.5}), boost * 0.5),
		      "damage output: a boon and a penalty compose by multiplication");
		check(near(factor_of({boost, 0.5}), factor_of({0.5, boost})),
		      "damage output: composition does not depend on the order statuses were applied");

		// NO FLOOR AT 1, AND THAT IS THE POINT. A row authoring 0.0 means "deals nothing"; a well-meant
		// max(1, ...) here would make that value unreachable and would look like a rounding choice rather than
		// like the deletion of a design option. The DEFENDER's floor still exists and still lives in
		// mitigated_damage, which every melee site calls after this one.
		check(scale_damage_output(40, game::damage_modifier_factor_floor) == 0,
		      "damage output: a factor of 0.0 deals nothing, and is not floored at 1");
		// A non-positive roll stays nothing whatever the factor says - a resisted outcome rolls 0 and must not
		// be turned into damage by a boon.
		check(scale_damage_output(0, boost) == 0, "damage output: a zero roll stays zero under a boon");

		// NO CEILING EITHER: nobody asked for one, and unlike speed there is no division downstream that a
		// large factor could make meaningless.
		check(near(factor_of({boost, boost, boost, boost}), boost * boost * boost * boost),
		      "damage output: the increase direction is deliberately unbounded");

		// --- THE SHIPPED BERSERK ROW, READ FROM THE CATALOG RATHER THAN RESTATED ---
		//
		// This is the half that could not drift: it names the STATUS and asks world.db what that status
		// authors, so a migration retuning the factor retunes the test with it and a migration DELETING the
		// effect is caught. The number is logged so a run says what shipped, which the old literal only
		// pretended to do.
		//
		// A MISSING ROW IS NOT A FAILURE, and the distinction is deliberate. The status_effect_damage_modifiers
		// seed is the SQL side's deliverable and arrives with its migration; a database that has not had it
		// applied is behind, not broken, and failing here would make a code self-test report a deployment step.
		// A row that EXISTS and authors 1.0 IS a failure, because that is the trap the sql agent named on
		// 2026-09-08: Magic.cfg's Value4 for Berserk is 1 and is an ON FLAG rather than a magnitude, so seeding
		// 1.0 from it authors a Berserk that does nothing, with no visible symptom in play at all.
		constexpr std::string_view berserk_status_name = "berserk";
		const status_effect_definition* berserk = spells.status_of_name(berserk_status_name);
		const status_effect_definition::damage_modifier* physical = nullptr;
		if (berserk != nullptr)
		{
			for (const status_effect_definition::damage_modifier& modifier : berserk->damage_modifiers)
			{
				if (modifier.aspect == game::damage_type::physical)
				{
					physical = &modifier;
					break;
				}
			}
		}
		if (physical == nullptr)
		{
			log::warning("self-test skipped: status '{}' authors no physical damage modifier in this world.db - "
			             "the shipped-row assertions need that seed",
			             berserk_status_name);
		}
		else
		{
			const double authored = physical->damage_modifier_factor;
			log::info("self-test: status '{}' authors damage_modifier_factor {} on physical", berserk_status_name,
			          authored);
			check(authored > game::damage_modifier_factor_normal,
			      "damage output: the shipped Berserk row authors a BOOST, not the 1.0 that would do nothing");
			// The arithmetic, over the shipped number rather than over a copy of it. lround, not floor - the
			// rounding rule is scale_damage_output's own and is what a fixture must not quietly disagree with.
			for (const int raw : {1, 7, 40, 999})
			{
				check(scale_damage_output(raw, authored) ==
				          static_cast<int>(std::lround(static_cast<double>(raw) * authored)),
				      "damage output: the shipped Berserk factor scales a roll by rounding to nearest");
			}
			check(near(factor_of({authored}), authored),
			      "damage output: one shipped Berserk composes to exactly what it authors");
		}

		return check.ok();
	}

	bool world_runtime::self_test_damage_type_model(const spell_service& spells)
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		// THE FOUR SHIPPED STATUSES THE IDENTITY IS ABOUT, BY NAME - never by id or by a restated number, for the
		// reason self_test_damage_output_composition gives: a fixture that copies authored data is a second copy
		// of it with nothing keeping the two in step.
		const status_effect_definition* magic_protection = spells.status_of_name("magic_protection");
		const status_effect_definition* absolute = spells.status_of_name("absolute_magic_protection");
		const status_effect_definition* berserk = spells.status_of_name("berserk");
		const status_effect_definition* arrow_protection = spells.status_of_name("arrow_protection");
		if (magic_protection == nullptr || absolute == nullptr || berserk == nullptr || arrow_protection == nullptr)
		{
			log::warning("self-test skipped: world.db does not ship all four of magic_protection, "
			             "absolute_magic_protection, berserk and arrow_protection - the damage-type identity is "
			             "asserted over the shipped rows or not at all");
			return check.ok();
		}
		if (spells.definitions().empty())
		{
			log::warning("self-test skipped: the spell catalog is empty, so 'every spell' would be vacuously true");
			return check.ok();
		}

		const auto wearing = [](const status_effect_definition& status)
		{
			active_status live;
			live.status_effect_id = status.id;
			return std::vector<active_status>{live};
		};
		// THE ONE ROW A STATUS AUTHORS on the named column - nullptr unless there is EXACTLY one. For a ward that is
		// itself the double-dip guard: Magic Protection as five element rows is precisely the seed 4.73 warned
		// would let a two-element hit keep 25%.
		const auto only_row = [&near](const status_effect_definition& status, bool protection)
			-> const status_effect_definition::damage_modifier*
		{
			const status_effect_definition::damage_modifier* found = nullptr;
			std::size_t rows = 0;
			for (const status_effect_definition::damage_modifier& modifier : status.damage_modifiers)
			{
				const bool authored =
					protection ? modifier.protection_pct != game::magic_protection_pct_none
					           : !near(modifier.damage_modifier_factor, game::damage_modifier_factor_normal);
				if (authored)
				{
					found = &modifier;
					++rows;
				}
			}
			return rows == 1 ? found : nullptr;
		};
		// EVERY SPELL, NOT A SAMPLE - and the first spell that breaks a claim is named, so a failure says where.
		const auto every_spell = [&spells](const auto& holds)
		{
			for (const auto& [spell_id, spell] : spells.definitions())
			{
				if (!holds(spell))
				{
					log::warning("self-test: spell '{}' breaks the damage-type identity asserted next", spell.spell_name);
					return false;
				}
			}
			return true;
		};

		const std::vector<active_status> warded = wearing(*magic_protection);
		const std::vector<active_status> nullifying = wearing(*absolute);
		const std::vector<active_status> enraged = wearing(*berserk);
		const std::vector<active_status> arrow_warded = wearing(*arrow_protection);
		const game::aspect_set swing = game::melee_pass_aspects();
		const game::aspect_set tick = game::magic_pass_aspects();

		// --- MAGIC PROTECTION: EVERY SPELL, BY EXACTLY ITS AUTHORED SHARE, ONCE ---
		const status_effect_definition::damage_modifier* ward_row = only_row(*magic_protection, true);
		check(ward_row != nullptr,
		      "damage-type identity: Magic Protection authors exactly ONE protection row - a group, not five elements");
		if (ward_row != nullptr)
		{
			// THE REMAINDER ONE FOLD OF THE AUTHORED ROW LEAVES. Every spell must land on exactly this: a spell the
			// row missed would read 1.0, unprotected, and one it matched twice would read the square.
			const double share = fold_protection_scale(1.0, ward_row->protection_pct);
			check(share < 1.0, "damage-type identity: Magic Protection's shipped row actually protects");
			if (spells.damage_model_seeded())
			{
				check(ward_row->aspect == game::damage_type::elemental,
				      "damage-type identity: Magic Protection is keyed on `elemental` (19), not `magic` (6)");
			}
			else
			{
				log::info("self-test skip: world.db is below schema {}, so Magic Protection is still keyed on type {} - "
				          "the re-key needs the migration; the reductions below are asserted on the fallback anyway",
				          game::damage_model_world_schema, static_cast<int>(ward_row->aspect));
			}
			const auto reduced_once = [&](const spell_definition& spell)
			{
				return near(catalog_protection_scale(spells, warded, spell.aspects), share);
			};
			check(every_spell(reduced_once),
			      "damage-type identity: Magic Protection reduces EVERY spell by exactly its authored share, once - no "
			      "spell unprotected, none double-dipped");
			check(near(catalog_protection_scale(spells, warded, tick), share),
			      "damage-type identity: Magic Protection still reduces a periodic status tick by exactly its share");
			check(near(catalog_protection_scale(spells, warded, swing), 1.0),
			      "damage-type identity: Magic Protection does not touch a melee swing - it stops elements, never "
			      "Physical");
		}

		// --- ABSOLUTE MAGIC PROTECTION: NOTHING OF ANY SPELL, AND NOTHING OF A TICK ---
		const status_effect_definition::damage_modifier* absolute_row = only_row(*absolute, true);
		check(absolute_row != nullptr && absolute_row->protection_pct == game::magic_protection_pct_immune,
		      "damage-type identity: Absolute Magic Protection authors exactly one row, at total immunity");
		const auto nullified = [&](const spell_definition& spell)
		{
			return near(catalog_protection_scale(spells, nullifying, spell.aspects), 0.0);
		};
		check(every_spell(nullified), "damage-type identity: Absolute Magic Protection leaves NOTHING of any spell");
		check(near(catalog_protection_scale(spells, nullifying, tick), 0.0),
		      "damage-type identity: Absolute Magic Protection still nullifies a periodic status tick (4.68)");
		check(near(catalog_protection_scale(spells, nullifying, swing), 1.0),
		      "damage-type identity: Absolute Magic Protection does not touch a melee swing");

		// --- BERSERK: EVERY SWING, THROUGH melee -> physical, AND NO SPELL ---
		const status_effect_definition::damage_modifier* boon_row = only_row(*berserk, false);
		check(boon_row != nullptr && boon_row->aspect == game::damage_type::physical &&
		          boon_row->damage_modifier_factor > game::damage_modifier_factor_normal,
		      "damage-type identity: Berserk authors exactly one boost, on `physical`");
		if (boon_row != nullptr)
		{
			check(near(catalog_damage_output_scale(spells, enraged, swing), boon_row->damage_modifier_factor),
			      "damage-type identity: Berserk multiplies a melee swing by exactly its authored factor, reached "
			      "through `melee` -> `physical`");
		}
		// THE CALL THE REMOVED ONE-TYPE FORM WOULD HAVE ALLOWED, and the reason it is gone: a bare `melee` has no
		// closure, matches no Berserk row, and a swing handed it would silently stop doubling.
		game::aspect_set bare_melee;
		bare_melee.add(game::damage_type::melee);
		check(near(catalog_damage_output_scale(spells, enraged, bare_melee), game::damage_modifier_factor_normal),
		      "damage-type identity: a BARE `melee` reaches no Berserk row - a swing must carry its closure");
		const auto unboosted = [&](const spell_definition& spell)
		{
			return near(catalog_damage_output_scale(spells, enraged, spell.aspects),
			            game::damage_modifier_factor_normal);
		};
		check(every_spell(unboosted), "damage-type identity: Berserk reaches NO spell");

		// --- ARROW PROTECTION: NOTHING AT ALL, BECAUSE NOTHING CARRIES `arrow` ---
		const status_effect_definition::damage_modifier* arrow_row = only_row(*arrow_protection, true);
		check(arrow_row != nullptr && arrow_row->aspect == game::damage_type::arrow,
		      "damage-type identity: Arrow Protection authors its one row on `arrow`, so the negatives below mean "
		      "something");
		const auto untouched_by_arrow_ward = [&](const spell_definition& spell)
		{
			return near(catalog_protection_scale(spells, arrow_warded, spell.aspects), 1.0);
		};
		check(every_spell(untouched_by_arrow_ward), "damage-type identity: Arrow Protection reaches NO spell");
		check(near(catalog_protection_scale(spells, arrow_warded, swing), 1.0) &&
		          near(catalog_protection_scale(spells, arrow_warded, tick), 1.0),
		      "damage-type identity: Arrow Protection reaches neither a swing nor a tick - no hit in the game carries "
		      "`arrow`, because no bows exist");

		return check.ok();
	}

	bool world_runtime::self_test_no_damage_zone_gate()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;

		const int offensive = static_cast<int>(game::spell_category::offensive);
		const int support = static_cast<int>(game::spell_category::support);

		// OUTSIDE A NO-DAMAGE ZONE NOTHING IS EVER REFUSED, whatever the category or the flag says. This is
		// the state of every tile in the game today - all 79 maps allow damage and no compiled map carries a
		// nodamage tile - so it is also the case that must stay a no-op.
		check(!zone_refuses_spell(offensive, false, false), "zone: an offensive spell outside a zone is allowed");
		check(!zone_refuses_spell(offensive, false, true), "zone: the exemption changes nothing outside a zone");
		check(!zone_refuses_spell(support, false, false), "zone: a support spell outside a zone is allowed");

		// INSIDE ONE, THE ORIGINAL RULE STILL HOLDS: an offensive spell with no exemption is refused, and a
		// support spell was never the zone's business in the first place.
		check(zone_refuses_spell(offensive, true, false), "zone: an unexempt offensive spell is refused inside");
		check(!zone_refuses_spell(support, true, false), "zone: a support spell is allowed inside a zone");
		check(!zone_refuses_spell(support, true, true), "zone: an exempt support spell is allowed inside");

		// THE ROW THAT DID NOT WORK. `castable_in_no_damage_zone` was migrated in world.db 0081 and seeded 1
		// on eleven rows, and the server read the column NOWHERE - so this case answered `refused`, exactly as
		// if the migration had never run, and Cancellation (the spell the whole column exists for) could not
		// be cast in a town. Nothing in play can distinguish the two answers today, because no map is a
		// no-damage zone: this self-test is the only thing that reaches the rule at all.
		check(!zone_refuses_spell(offensive, true, true),
		      "zone: an EXEMPT offensive spell is allowed inside a no-damage zone");

		// THE EXEMPTION IS THE ONLY TERM THAT MOVES THIS ANSWER, stated as an implication so a future fourth
		// term cannot be added without this failing: for an offensive spell in a zone, refusal is exactly the
		// negation of the flag.
		check(zone_refuses_spell(offensive, true, false) != zone_refuses_spell(offensive, true, true),
		      "zone: the authored flag is what decides an offensive spell inside a zone");

		return check.ok();
	}

	bool world_runtime::self_test_status_immunity_gate()
	{
		namespace game = hb::shared::game;

		hb::shared::util::self_test_checks check;
		constexpr double tolerance = 1e-9;
		const auto near = [](double value, double expected) { return std::abs(value - expected) < tolerance; };

		// THE REAL FOLD, NOT A FIXTURE'S COPY OF IT. status_protection_scale needs a world (it maps status ids
		// through the catalog), but the arithmetic it performs per row does not - so the fold is a pure static
		// and this drives it directly. A fixture restating `(100 - pct) / 100` would be a second copy of the
		// inversion with nothing keeping the two in step, which is exactly the trap world.db 0078 created and
		// self_test_damage_output_composition already names on the other column of the same table.
		const auto scale_of = [](std::initializer_list<int> protections)
		{
			double composed = 1.0;
			for (const int protection : protections)
			{
				composed = fold_protection_scale(composed, protection);
			}
			return composed;
		};

		// NO PROTECTION LEAVES THE PASS WHOLE. The state of every entity in the game that is not warded, and
		// the value an ABSENT row must read as - the safe default and the failure default are the same number
		// since the inversion, and this is the check that says so.
		check(near(scale_of({}), 1.0), "immunity: no protection leaves the whole pass through");
		check(near(scale_of({game::magic_protection_pct_none}), 1.0),
		      "immunity: a row authoring 0 protects against nothing");
		check(near(scale_of({game::magic_protection_pct_immune}), 0.0),
		      "immunity: a row authoring 100 leaves exactly nothing through");

		// A ROW OUT OF RANGE CANNOT FLIP THE SIGN OF A HIT, in either direction. Nothing seeded can reach this
		// (world.db CHECKs the column), which is precisely why the clamp needs something to hold it: a negative
		// remainder would turn a spell into a heal, and a remainder above 1 would turn a ward into an
		// amplifier.
		check(near(scale_of({game::magic_protection_pct_immune + 40}), 0.0),
		      "immunity: a protection over 100 clamps to immune rather than inverting the hit");
		check(near(scale_of({game::magic_protection_pct_none - 40}), 1.0),
		      "immunity: a negative protection clamps to none rather than amplifying the hit");

		// --- IMMUNITY IS A DECISION, NEVER AN ARITHMETIC ACCIDENT ---
		//
		// Protections compose by MULTIPLYING what each leaves through, so no pile of partial wards can reach
		// zero. Two 60s leave 16% rather than the 120% an addition would have made "immune", and that is the
		// property the status gate below now depends on: if stacking could reach zero, two ordinary wards would
		// silently start deleting status riders as well.
		constexpr int strong = 60;
		check(near(scale_of({strong, strong}), 0.16),
		      "immunity: two protections compose by multiplied remainders, not by addition");
		check(near(scale_of({strong, 30}), scale_of({30, strong})),
		      "immunity: composition does not depend on the order the wards were applied");
		check(scale_of({strong, strong, strong, strong, strong}) > 0.0,
		      "immunity: no stack of partial wards reaches total immunity");

		// --- THE GATE ITSELF, AND IT IS ONE POINT ON THAT RANGE (the poison-cloud bug) ---
		//
		// TRUE AT ZERO ONLY. This is the whole fix: a rider is refused where the pass was reduced to nothing
		// and NOWHERE ELSE. The half that must not move is the partial half - a 99% ward still takes the full
		// rider, because a status is a state and there is no such thing as being 1% poisoned, so scaling a
		// chance or a duration by a ward would be inventing a mechanic. The failure this pins fails toward a
		// PASS: a rider landing on an immune target looks exactly like a rider working, which is how 102 hp of
		// poison ticked off a player whose every damage line read IMMUNE.
		check(protection_blocks_status(scale_of({game::magic_protection_pct_immune})),
		      "immunity: a rider is STOPPED where the ward leaves nothing through");
		check(!protection_blocks_status(scale_of({})),
		      "immunity: an unwarded target takes the rider in full");
		for (const int partial : {1, 25, 50, 75, 99})
		{
			check(!protection_blocks_status(scale_of({partial})),
			      "immunity: a PARTIAL ward does not touch whether a rider lands");
		}
		check(!protection_blocks_status(scale_of({strong, strong})),
		      "immunity: two stacked partial wards still do not stop a rider");

		// AND A REMAINDER BELOW ZERO IS STOPPED TOO. Unreachable through the fold above (the per-row clamp
		// guarantees it), so this asserts the DIRECTION the predicate fails in if something upstream ever hands
		// it a broken number: refuse the rider, rather than let it through on a technicality.
		check(protection_blocks_status(-0.5),
		      "immunity: a negative remainder stops a rider rather than passing it");

		// --- THE SECOND TERM: A WARD STOPS AFFLICTIONS AND ONLY AFFLICTIONS ---
		//
		// The composed rule as the resolvers write it, over both real statics rather than a restatement of
		// either. A protection reduces HARM, so a boon it also refused would be this same bug pointing the
		// other way - and that one is not hypothetical: `absolute_magic_protection` is itself a POSITIVE
		// apply_status rider and is the only seeded row authoring 100 on `magic`, so a gate that read the
		// remainder alone would stop the ward from ever being re-cast, and would eat every friendly Defense
		// Shield, Berserk and Invisibility aimed at a warded player. Both of those failures are silent in
		// exactly the way the poison bug was.
		const auto rider_stopped = [](double protection_scale, bool status_positive)
		{
			const int kind = static_cast<int>(game::outcome_kind::apply_status);
			return outcome_harms_subject(kind, !status_positive) && protection_blocks_status(protection_scale);
		};
		constexpr bool boon = true;
		constexpr bool affliction = false;
		const double immune = scale_of({game::magic_protection_pct_immune});
		const double unwarded = scale_of({});
		const double partial = scale_of({50});

		check(rider_stopped(immune, affliction), "immunity: a total ward stops an AFFLICTION rider");
		check(!rider_stopped(immune, boon),
		      "immunity: a total ward does NOT stop a boon - it would refuse its own renewal");
		check(!rider_stopped(partial, affliction), "immunity: a partial ward stops no rider of either kind");
		check(!rider_stopped(partial, boon), "immunity: a partial ward leaves a boon alone");
		check(!rider_stopped(unwarded, affliction) && !rider_stopped(unwarded, boon),
		      "immunity: an unwarded target takes both kinds of rider");
		// THE TRUTH TABLE HAS EXACTLY ONE TRUE CELL, stated as such so a future third term cannot be added
		// without this failing: of the four (ward, rider-kind) combinations, only total-ward-plus-affliction
		// refuses anything.
		check(rider_stopped(immune, affliction) && !rider_stopped(immune, boon) &&
		          !rider_stopped(partial, affliction) && !rider_stopped(partial, boon),
		      "immunity: exactly one of the four ward/rider combinations refuses a rider");

		// --- AND THE OTHER SHAPE: A QUANTITY IS SCALED, NOT GATED (spells.md 4.68, user 2026-09-08) ---
		//
		// *"Absolute magic protection means absolute. It allows the player to ignore magic all together."* The
		// ruling settled damage ALREADY INSIDE the victim - a poison ticking while the ward went up - and it is
		// deliberately NOT a second `<= 0` gate: a periodic tick is multiplied by the very same remainder every
		// other damage number is, so absoluteness FALLS OUT of the general rule at 0.0 instead of being bolted
		// on beside it, and Magic Protection's 50% stops having an arbitrary exception for poison.
		//
		// THESE CHECKS SIT BESIDE THE GATE'S ON PURPOSE. The two answers to "what does a ward do" are one
		// boundary test and one multiplication, and the contrast is the design (a status is a state and cannot
		// be 50% applied; a tick is a quantity and scales like every quantity). Written apart, the next reader
		// finds two rules that look inconsistent; written together they are visibly one rule per kind of thing.
		check(protection_scaled_damage(9, unwarded) == 9,
		      "tick scale: an unwarded victim takes a periodic tick in full");
		check(protection_scaled_damage(9, immune) == 0,
		      "tick scale: an ABSOLUTE ward scales a periodic tick to nothing - absoluteness falls out of the "
		      "same multiplication, with no immunity special case");
		// NO FLOOR, AND IT IS THE WHOLE POINT. A floor of 1 - the rule melee's mitigated_damage uses so a swing
		// always lands - would leak 1 hp a second through a ward that promises total immunity, and the promise
		// is what magic_protection_pct_immune exists to express. The smallest tick there is must still reach 0.
		check(protection_scaled_damage(1, immune) == 0,
		      "tick scale: the smallest possible tick still reaches zero - no floor leaks through an absolute "
		      "ward");
		check(protection_scaled_damage(8, partial) == 4,
		      "tick scale: Magic Protection's 50% HALVES a poison tick, which is what it already does to every "
		      "other magic number");
		// THE SAME ROUNDING AS THE SPLASH AND THE GRAZE, because it is now literally the same function: round
		// to nearest, halves away from zero. A tick that rounded differently from a spell's damage would be the
		// drift 4.68's "exactly as a spell's damage outcome is scaled" forbids.
		check(protection_scaled_damage(7, partial) == 4,
		      "tick scale: an exact half rounds away from zero (3.5 -> 4), the same rule the splash and the "
		      "graze use");
		check(protection_scaled_damage(9, scale_of({strong, strong})) == 1,
		      "tick scale: stacked partial wards compose on a tick exactly as they do on a spell (0.16 of 9)");
		// THE CONTRAST, STATED AS ONE ASSERTION so neither half can be "tidied" toward the other later: at the
		// same partial ward the rider is untouched and the quantity moves. That is not an inconsistency, it is
		// the difference between a state and a number.
		check(!protection_blocks_status(partial) && protection_scaled_damage(10, partial) < 10,
		      "tick scale: at one partial ward the rider is untouched and the tick is reduced - a state is "
		      "gated, a quantity is scaled");

		return check.ok();
	}

	bool world_runtime::self_test_resurrect_eligibility()
	{
		hb::shared::util::self_test_checks check;

		constexpr std::uint32_t healer = 41;
		constexpr std::uint32_t body = 42;
		// A SECOND CASTER THAT IS NOT THE BODY. Deliberately not `healer + 1`, which is 42 and IS the body -
		// the last assertion would then be comparing an eligible caster against a self-raise and failing on the
		// not-self term while claiming to say something about factions.
		constexpr std::uint32_t other_healer = 77;
		const std::string here = "aresden";
		const std::string elsewhere = "elvine";

		// THE ONE ROW THAT MUST BE TRUE. Everything else here is a refusal, and a rule that refuses everything
		// passes a one-sided test while making the spell do nothing at all - which is indistinguishable, from
		// the caster's side, from a prompt the corpse ignored.
		check(may_resurrect(healer, here, body, here, true, true),
		      "resurrect: a dead player on the caster's own map may be offered a raise");

		// A LIVING TARGET IS NOT A TARGET - *"which can revive players when they are dead"*, and the one term
		// the 1999 handler also checks by name (Game.cpp:19977). Without it Resurrection becomes a spell that
		// pops a consent dialog on any player standing near you, which is a harassment tool rather than a heal.
		check(!may_resurrect(healer, here, body, here, false, true),
		      "resurrect: a LIVING player is never offered a raise");

		// NOT YOURSELF. Unreachable through the cast path today (a corpse cannot cast), and refused anyway:
		// unreachable-today is not impossible, and the failure would be a player raising themselves for free
		// from whatever path reaches here next.
		check(!may_resurrect(healer, here, healer, here, true, true),
		      "resurrect: a caster can never raise themselves");

		// NOT ACROSS MAPS. The beat resolves on the cast's own map so a body found by it is on that map by
		// construction - this term is what makes that a RULE rather than a coincidence of the current caller,
		// and it is the difference between a spell and a way to raise a stranger on another continent.
		check(!may_resurrect(healer, here, body, elsewhere, true, true),
		      "resurrect: a body on another map is never raised");

		// A SESSION THAT HAS NOT ENTERED has no position and no client to put the question to. It is a
		// half-connected socket, not a corpse.
		check(!may_resurrect(healer, here, body, here, true, false),
		      "resurrect: a session that has not entered the world is never raised");

		// THE TWO ZERO IDS. 0 is "no entity" everywhere on this wire, so an id that failed to resolve must not
		// coincidentally satisfy the not-self term by matching another zero.
		check(!may_resurrect(0, here, body, here, true, true) && !may_resurrect(healer, here, 0, here, true, true),
		      "resurrect: an unresolved (0) caster or target is never accepted");

		// AND THERE IS DELIBERATELY NO FACTION TERM, pinned as an EQUALITY so nobody adds one quietly: the
		// answer belongs to the person being asked - that is what makes this a request rather than an
		// application - and a faction gate would make the spell useless in a mixed party or on a traveler.
		// Two casters, same body, same answer.
		check(may_resurrect(healer, here, body, here, true, true) ==
		          may_resurrect(other_healer, here, body, here, true, true),
		      "resurrect: eligibility does not depend on WHO is asking, only on the body and the map");

		return check.ok();
	}

	bool world_runtime::self_test_death_action_lock()
	{
		hb::shared::util::self_test_checks check;
		namespace game = hb::shared::game;

		// THE PURE RULE, DRIVEN WITH NO WORLD. Everything below is a `player` on a table: the death lock is a
		// property of the shared state machine, so the whole bug reproduces (and the fix is pinned) without a
		// session, a socket or a map. What made this worth a self-test is that NOTHING in the server can see
		// the failure - can_start refusing an action change is exactly what the rule is for, so a permanently
		// shut gate looks identical to a correctly shut one from every log line in the process. The only
		// visible symptom was one byte on the wire, on somebody else's screen.
		constexpr double dying_seconds = game::action_duration_seconds(game::entity_action::dying);
		constexpr double tick = 0.05;         // the world's sim step
		constexpr double part_way = 0.2;      // comfortably inside the 640 ms fall
		constexpr int steps_taken = 3;        // enough steps that "it recovers on its own" would have shown

		// --- BASELINE: THE RULE IS NOT "REFUSE EVERYTHING" ---
		// Asserted first because every other check here is a refusal, and a gate that refused unconditionally
		// would pass all of them while making the state machine inert.
		game::player alive;
		check(alive.start_action(game::entity_action::run), "death lock: a living player may change action");
		alive.slide_to(1, 0, game::direction::east, true);
		check(alive.is_running(), "death lock: a living player's run step reads as running on the wire");

		// --- THE LOCK CLOSES ON DEATH, AND IT IS SUPPOSED TO ---
		game::player corpse;
		check(corpse.start_action(game::entity_action::dying), "death lock: dying is startable");
		check(!corpse.action_finished(), "death lock: dying does not begin finished");
		check(!corpse.start_rest(), "death lock: a body mid-fall refuses to stand up");

		// --- WITHOUT A CLOCK IT NEVER OPENS, WHICH WAS THE WHOLE BUG (server-side, before 2026-09-09) ---
		// The steps still LAND - slide_to moves the tile before it touches the action - so movement looked
		// perfect while every one of these steps went out with running = 0 and observers played a walk.
		for (int i = 0; i < steps_taken; ++i)
		{
			corpse.slide_to(static_cast<std::int16_t>(i + 1), 0, game::direction::east, true);
		}
		check(corpse.tile_x() == steps_taken, "death lock: an un-ticked body still MOVES (the tile is not gated)");
		check(corpse.action() == static_cast<std::uint8_t>(game::entity_action::dying) && !corpse.is_running(),
		      "death lock: an un-ticked body's run steps report running = 0 - the reported bug, exactly");

		// --- A PARTIAL TICK DOES NOT OPEN IT EITHER: the release is the FULL duration, not any advance() at all
		corpse.advance(part_way);
		check(!corpse.action_finished() && !corpse.start_rest(),
		      "death lock: part way through the fall the body still refuses to stand");

		// --- AND THE CLOCK IS WHAT OPENS IT. Ticked in the world's own 50 ms steps rather than one big jump,
		// so this fails if advance() only ever finishes an action when handed the whole duration at once.
		for (double elapsed = part_way; elapsed < dying_seconds + tick; elapsed += tick)
		{
			corpse.advance(tick);
		}
		check(corpse.action_finished(), "death lock: the dying animation finishes once its duration is ticked");
		// the two states advance_entities() keys its revive repair on, pinned as a pair
		check(corpse.action() == static_cast<std::uint8_t>(game::entity_action::dying) && corpse.action_finished(),
		      "death lock: a finished fall still READS as dying - which is what the revive repair looks for");
		check(corpse.start_rest(), "death lock: a finished fall stands up");
		corpse.slide_to(static_cast<std::int16_t>(steps_taken + 1), 0, game::direction::east, true);
		check(corpse.is_running(), "death lock: a revived player's run step reports running = 1");

		// --- THE RELEASE IS SPECIFIC TO ONE-SHOTS. A looping gait must never self-finish, or the same clock
		// that fixes the corpse would start reporting a walking player as "done" and hand can_start a release
		// it was never meant to have.
		game::player runner;
		check(runner.start_action(game::entity_action::run), "death lock: run is startable");
		for (int i = 0; i < 200; ++i)
		{
			runner.advance(tick); // ten seconds, many run cycles
		}
		check(!runner.action_finished(), "death lock: a LOOPING gait never reports finished, however long it runs");
		check(runner.is_running(), "death lock: ten seconds of clock leaves a runner running");

		return check.ok();
	}

	bool world_runtime::self_test_stat_gate_notice()
	{
		hb::shared::util::self_test_checks check;

		using hb::shared::net::notice_code;

		// RESURRECTION'S REAL NUMBERS (world.db 0102) and Botfighter's real stats, because this pair IS the
		// bug: three requirements were answered with one code, so a caster with 200 INT was told their
		// intelligence was insufficient when what they were short of was SPIRIT.
		constexpr int resurrection_int = 100;
		constexpr int resurrection_level = 0;
		constexpr int resurrection_spirit = 200;
		constexpr int caster_int = 200;
		constexpr int caster_level = 30;
		constexpr int caster_spirit = 10;

		check(stat_gate_notice(caster_int, caster_level, caster_spirit, resurrection_int, resurrection_level,
		                       resurrection_spirit) == notice_code::spirit_too_low,
		      "stat gate: INT 200 / SPI 10 against Resurrection (INT 100 / SPI 200) says spirit_too_low");

		// NOTHING UNMET IS NOT A NOTICE AT ALL. An empty verdict has to be distinguishable from int_too_low,
		// which is the failure an optional exists to prevent and the one that would refuse every cast in the
		// game while every log line still read "ok".
		check(!stat_gate_notice(caster_int, caster_level, 200, resurrection_int, resurrection_level,
		                        resurrection_spirit)
		           .has_value(),
		      "stat gate: every requirement met returns no notice");
		check(!stat_gate_notice(0, 0, 0, 0, 0, 0).has_value(),
		      "stat gate: an unrequired spell (0/0/0) is never refused, whatever the character");

		// EACH TERM ALONE, so no requirement can be silently dropped from the chain. A dropped term fails in
		// the direction of a PASS - the cast simply goes through - which no play session reports.
		check(stat_gate_notice(9, 50, 50, 10, 0, 0) == notice_code::int_too_low,
		      "stat gate: INT alone unmet says int_too_low");
		check(stat_gate_notice(50, 9, 50, 0, 10, 0) == notice_code::level_too_low,
		      "stat gate: level alone unmet says level_too_low");
		check(stat_gate_notice(50, 50, 9, 0, 0, 10) == notice_code::spirit_too_low,
		      "stat gate: spirit alone unmet says spirit_too_low");

		// EXACTLY MEETING A REQUIREMENT PASSES IT. The gate is `<`, not `<=`: a character on precisely the
		// authored number is qualified, and an off-by-one here locks the last point of every requirement
		// behind a stat nobody can reach.
		check(!stat_gate_notice(10, 10, 10, 10, 10, 10).has_value(),
		      "stat gate: meeting a requirement exactly is meeting it");

		// --- THE ORDER, which is the half a later edit is most likely to reshuffle. One code fits on the
		//     wire, so when a character fails more than one requirement the order IS the message. ---
		check(stat_gate_notice(9, 9, 9, 10, 10, 10) == notice_code::int_too_low,
		      "stat gate order: all three unmet reports INT first");
		check(stat_gate_notice(9, 9, 50, 10, 10, 0) == notice_code::int_too_low,
		      "stat gate order: INT beats level");
		check(stat_gate_notice(9, 50, 9, 10, 0, 10) == notice_code::int_too_low,
		      "stat gate order: INT beats spirit (matches the spell book's own lock reason)");
		check(stat_gate_notice(50, 9, 9, 0, 10, 10) == notice_code::level_too_low,
		      "stat gate order: level beats spirit - a respec cannot reach level");

		// THE THREE CODES ARE DISTINCT VALUES, pinned against the frozen wire numbers. int_too_low keeping 18
		// is what makes the split additive: an older client that never heard of 22/23 still renders 18
		// truthfully, because 18's meaning only ever narrowed.
		check(static_cast<int>(notice_code::int_too_low) == 18 &&
		          static_cast<int>(notice_code::level_too_low) == 22 &&
		          static_cast<int>(notice_code::spirit_too_low) == 23,
		      "stat gate: the three notice codes hold their frozen wire values 18 / 22 / 23");

		return check.ok();
	}

	bool world_runtime::self_test_spell_learn_gate()
	{
		hb::shared::util::self_test_checks check;

		using hb::shared::game::spell_learn_result;

		// THE PLAN'S OWN NUMBERS (.claude/design/plans/completed/magic-shop.md sect. 5): a character with INT 90, SPI 40 and
		// 10,000 gold, studying circle 6. Mass Chill Wind (INT 77, 9,800) is learnable; Armor Break (INT 97,
		// 20,000) is short on INT AND gold; Resurrection (INT 100 / SPI 200) is not for sale.
		constexpr int character_int = 90;
		constexpr int character_spirit = 40;
		constexpr std::int64_t character_gold = 10'000;
		constexpr int mass_chill_wind_int = 77;
		constexpr std::int64_t mass_chill_wind_price = 9'800;
		constexpr int armor_break_int = 97;
		constexpr std::int64_t armor_break_price = 20'000;
		constexpr int resurrection_int = 100;
		constexpr int resurrection_spirit = 200;

		const auto learnable = [&]()
		{
			spell_learn_gate_input input;
			input.shop_open = true;
			input.sold_here = true;
			input.known = false;
			input.for_sale = true;
			input.intelligence = character_int;
			input.required_int = mass_chill_wind_int;
			input.spirit = character_spirit;
			input.required_spirit = 0;
			input.gold = character_gold;
			input.price = mass_chill_wind_price;
			return input;
		};

		check(spell_learn_gate(learnable()) == spell_learn_result::learned,
		      "learn gate: INT 90 / 10,000 gold learns Mass Chill Wind (INT 77, 9,800)");

		// --- EVERY REFUSAL IN ORDER. Start with every gate failing at once, then fix exactly one gate per step:
		//     each step must report the NEXT gate, so a reshuffle anywhere in the chain fails here by name. ---
		spell_learn_gate_input walk;
		walk.shop_open = false;
		walk.sold_here = false;
		walk.known = true;
		walk.for_sale = false;
		walk.intelligence = 0;
		walk.required_int = resurrection_int;
		walk.spirit = 0;
		walk.required_spirit = resurrection_spirit;
		walk.gold = 0;
		walk.price = armor_break_price;
		check(spell_learn_gate(walk) == spell_learn_result::not_available,
		      "learn gate order: every gate failing reports not_available first");
		walk.shop_open = true;
		check(spell_learn_gate(walk) == spell_learn_result::not_available,
		      "learn gate order: an open shop that does not list the spell is still not_available");
		walk.sold_here = true;
		check(spell_learn_gate(walk) == spell_learn_result::already_known,
		      "learn gate order: available but known reports already_known");
		walk.known = false;
		check(spell_learn_gate(walk) == spell_learn_result::not_for_sale,
		      "learn gate order: not for sale comes before any stat");
		walk.for_sale = true;
		check(spell_learn_gate(walk) == spell_learn_result::int_too_low,
		      "learn gate order: INT comes before spirit and gold");
		walk.intelligence = walk.required_int;
		check(spell_learn_gate(walk) == spell_learn_result::spirit_too_low,
		      "learn gate order: spirit comes before gold");
		walk.spirit = walk.required_spirit;
		check(spell_learn_gate(walk) == spell_learn_result::not_enough_gold,
		      "learn gate order: gold is the last refusal");
		walk.gold = walk.price;
		check(spell_learn_gate(walk) == spell_learn_result::learned,
		      "learn gate: meeting INT, spirit and the price EXACTLY learns - the same `<` as the cast gate");

		// --- EACH AVAILABILITY HALF ALONE, so neither can be dropped from gate 1 without a failure. ---
		spell_learn_gate_input closed = learnable();
		closed.shop_open = false;
		check(spell_learn_gate(closed) == spell_learn_result::not_available,
		      "learn gate: no shop open (or out of range) alone is not_available");
		spell_learn_gate_input unlisted = learnable();
		unlisted.sold_here = false;
		check(spell_learn_gate(unlisted) == spell_learn_result::not_available,
		      "learn gate: a spell this shop does not list alone is not_available");

		// --- STATS BEFORE GOLD, by the plan's own case: short on both INT and gold hears int_too_low. ---
		spell_learn_gate_input armor_break = learnable();
		armor_break.required_int = armor_break_int;
		armor_break.price = armor_break_price;
		check(spell_learn_gate(armor_break) == spell_learn_result::int_too_low,
		      "learn gate: Armor Break (INT 97, 20,000) for INT 90 / 10,000 gold says int_too_low, not gold");
		spell_learn_gate_input spirit_and_gold = learnable();
		spirit_and_gold.required_spirit = resurrection_spirit;
		spirit_and_gold.price = armor_break_price;
		check(spell_learn_gate(spirit_and_gold) == spell_learn_result::spirit_too_low,
		      "learn gate: short on spirit and gold says spirit_too_low, not gold");
		spell_learn_gate_input gold_only = learnable();
		gold_only.price = armor_break_price;
		check(spell_learn_gate(gold_only) == spell_learn_result::not_enough_gold,
		      "learn gate: gold alone short says not_enough_gold");

		// --- RESURRECTION AS SEEDED: not for sale beats both of its stat requirements, which is why
		//     spirit_too_low is unreachable in play today and is covered only here. ---
		spell_learn_gate_input resurrection = learnable();
		resurrection.for_sale = false;
		resurrection.required_int = resurrection_int;
		resurrection.required_spirit = resurrection_spirit;
		check(spell_learn_gate(resurrection) == spell_learn_result::not_for_sale,
		      "learn gate: Resurrection (not for sale, INT 100 / SPI 200) says not_for_sale");

		// --- A FREE SPELL (learn_cost 0) IS LEARNABLE WITH NO GOLD, and never read as "not for sale". ---
		spell_learn_gate_input free_spell = learnable();
		free_spell.price = 0;
		free_spell.gold = 0;
		check(spell_learn_gate(free_spell) == spell_learn_result::learned,
		      "learn gate: a price of 0 learns with no gold at all");

		// --- THE WIRE VALUES the client codes against: learned and refused kept theirs, the rest are additive. ---
		check(static_cast<int>(spell_learn_result::learned) == 0 && static_cast<int>(spell_learn_result::refused) == 1 &&
		          static_cast<int>(spell_learn_result::not_enough_gold) == 2 &&
		          static_cast<int>(spell_learn_result::int_too_low) == 3 &&
		          static_cast<int>(spell_learn_result::spirit_too_low) == 4 &&
		          static_cast<int>(spell_learn_result::already_known) == 5 &&
		          static_cast<int>(spell_learn_result::not_for_sale) == 6 &&
		          static_cast<int>(spell_learn_result::not_available) == 7 &&
		          static_cast<int>(spell_learn_result::level_too_low) == 8,
		      "learn gate: spell_learn_result holds its frozen wire values 0 through 8");

		return check.ok();
	}

	bool world_runtime::self_test_spell_shop_wire()
	{
		hb::shared::util::self_test_checks check;

		namespace net = hb::shared::net;

		// the field widths the contract names, so each expected size reads as the sum of its fields
		constexpr std::size_t message_id_bytes = 2;
		constexpr std::size_t u16_bytes = 2;
		constexpr std::size_t u32_bytes = 4;
		constexpr std::size_t i32_bytes = 4;
		constexpr std::size_t open_request_bytes = message_id_bytes + u32_bytes + u32_bytes;          // 10
		constexpr std::size_t open_header_bytes = message_id_bytes + u32_bytes + u32_bytes + u16_bytes; // 12
		constexpr std::size_t row_bytes = u16_bytes + i32_bytes;                                       // 6
		constexpr std::size_t learn_request_bytes = message_id_bytes + u32_bytes + u16_bytes;          // 8

		// Gandalf's seeded offering and shop (world.db 0118), a creature guid, and the catalogue's top price
		constexpr std::uint32_t npc_guid = 70'001;
		constexpr std::uint32_t offering_id = 3'980;
		constexpr std::uint32_t spell_shop_id = 1;
		constexpr std::uint16_t for_sale_spell = 44;
		constexpr std::uint16_t not_for_sale_spell = 47;
		constexpr std::uint16_t free_spell = 3;
		constexpr std::int32_t top_price = 45'000;
		constexpr std::size_t rows_past_cap = 2;

		const net::spell_shop_open_request request{.npc_guid = npc_guid, .offering_id = offering_id};
		const net::message request_message = request.serialize();
		check(request_message.payload.size() == open_request_bytes,
		      "spell shop wire: spell_shop_open_request is 10 bytes (id + u32 npc_guid + u32 offering_id)");
		const std::optional<net::spell_shop_open_request> request_back =
			net::spell_shop_open_request::deserialize(request_message);
		check(request_back.has_value() && request_back->npc_guid == npc_guid && request_back->offering_id == offering_id,
		      "spell shop wire: spell_shop_open_request round-trips");

		net::spell_shop_open open;
		open.npc_guid = npc_guid;
		open.spell_shop_id = spell_shop_id;
		open.spells = {net::spell_shop_row{.spell_id = for_sale_spell, .price = top_price},
		               net::spell_shop_row{.spell_id = not_for_sale_spell, .price = net::spell_shop_price_not_for_sale},
		               net::spell_shop_row{.spell_id = free_spell, .price = 0}};
		const net::message open_message = open.serialize();
		check(open_message.payload.size() == open_header_bytes + open.spells.size() * row_bytes,
		      "spell shop wire: spell_shop_open is 12 bytes + 6 per row (u16 spell_id + i32 price)");
		const std::optional<net::spell_shop_open> open_back = net::spell_shop_open::deserialize(open_message);
		check(open_back.has_value() && open_back->npc_guid == npc_guid && open_back->spell_shop_id == spell_shop_id &&
		          open_back->spells.size() == open.spells.size() && open_back->spells[0].spell_id == for_sale_spell &&
		          open_back->spells[0].price == top_price && open_back->spells[1].spell_id == not_for_sale_spell &&
		          open_back->spells[1].price == net::spell_shop_price_not_for_sale && open_back->spells[2].price == 0,
		      "spell shop wire: spell_shop_open round-trips in order, -1 (not for sale) and 0 (free) kept apart");

		net::spell_shop_open crowded;
		crowded.spells.resize(net::max_spell_shop_rows + rows_past_cap);
		const net::message crowded_message = crowded.serialize();
		const std::optional<net::spell_shop_open> crowded_back = net::spell_shop_open::deserialize(crowded_message);
		check(crowded_message.payload.size() == open_header_bytes + net::max_spell_shop_rows * row_bytes &&
		          crowded_back.has_value() && crowded_back->spells.size() == net::max_spell_shop_rows,
		      "spell shop wire: spell_shop_open carries at most max_spell_shop_rows (128) rows");

		const net::spell_learn_request learn{.npc_guid = npc_guid, .spell_id = for_sale_spell};
		net::message learn_message = learn.serialize();
		check(learn_message.payload.size() == learn_request_bytes,
		      "spell shop wire: spell_learn_request is 8 bytes (id + u32 npc_guid + u16 spell_id)");
		const std::optional<net::spell_learn_request> learn_back = net::spell_learn_request::deserialize(learn_message);
		check(learn_back.has_value() && learn_back->npc_guid == npc_guid && learn_back->spell_id == for_sale_spell,
		      "spell shop wire: spell_learn_request round-trips");
		learn_message.payload.pop_back();
		check(!net::spell_learn_request::deserialize(learn_message).has_value(),
		      "spell shop wire: a truncated spell_learn_request is refused, never read as a partial spell id");

		check(static_cast<int>(net::message_id::spell_shop_open_request) == 0x00F5 &&
		          static_cast<int>(net::message_id::spell_shop_open) == 0x00F6 &&
		          static_cast<int>(net::message_id::spell_learn_request) == 0x00F7 &&
		          static_cast<int>(hb::shared::game::offering_kind::spell_shop) == 5,
		      "spell shop wire: ids 0x00F5 / 0x00F6 / 0x00F7 and offering_kind::spell_shop = 5 hold their frozen values");

		return check.ok();
	}

	bool world_runtime::self_test_summon_follow_rule()
	{
		hb::shared::util::self_test_checks check;

		// The seeded heel and leash (combat.spells). Named rather than inlined so the assertions read as
		// statements about the RULE rather than about these two particular numbers - both are dials.
		constexpr int heel = 2;
		constexpr int leash = 12;

		// --- THE HEEL DISTANCE, AT ITS BOUNDARY ---
		//
		// THE BOUNDARY IS THE WHOLE TEST. *"at least 2 tiles in toe"* means a summon standing exactly 2 tiles
		// behind is where it wants to be, so `<=` and not `<`; an off-by-one here reads in play as "the pet
		// follows a bit close" rather than as a bug, which is precisely why a play session will not catch it.
		check(summon_follow_intent(true, 0, heel) == follow_intent::hold &&
		          summon_follow_intent(true, 1, heel) == follow_intent::hold &&
		          summon_follow_intent(true, heel, heel) == follow_intent::hold,
		      "summon follow: at or inside the heel distance it holds");
		check(summon_follow_intent(true, heel + 1, heel) == follow_intent::close &&
		          summon_follow_intent(true, 40, heel) == follow_intent::close,
		      "summon follow: one tile past the heel distance it closes");
		// A HEEL OF 0 IS A LEGAL SETTING and means "as close as the world allows". It must still HOLD at 0,
		// because the one-body-per-tile rule makes standing on the owner impossible and a pet that never
		// stopped closing would push against its owner's tile forever.
		check(summon_follow_intent(true, 0, 0) == follow_intent::hold &&
		          summon_follow_intent(true, 1, 0) == follow_intent::close,
		      "summon follow: a heel of 0 still holds on the owner's own tile");

		// --- THE ORPHAN ANSWER, WHICH NOTHING IN A PLAY SESSION CAN REACH ON PURPOSE ---
		//
		// It needs the summoner to log out (or warp off the map) INSIDE the summon's own lifetime window, and
		// the consequence - the summon stops being a pet and lives out the rest of its 300 seconds as an
		// ordinary creature of its owner's faction - is invisible unless somebody is watching that exact
		// creature at that exact moment. Answered FIRST, ahead of any distance: a gap measured against
		// somebody who is not there is not a small gap.
		check(summon_follow_intent(false, 0, heel) == follow_intent::orphaned &&
		          summon_follow_intent(false, 99, heel) == follow_intent::orphaned,
		      "summon follow: no owner present is 'orphaned' at every distance, near or far");

		// --- THE PATH TRIM ---
		//
		// The follow path is planned to the owner's OWN TILE, which is occupied. Walking all of it ends with
		// the summon refused by the one-body-per-tile rule and standing still - which looks exactly like a pet
		// that lost interest, and is the failure this arithmetic exists to prevent.
		check(follow_path_keep(10, heel) == 8, "summon follow: a 10-step path is trimmed to 8 at a heel of 2");
		check(follow_path_keep(3, heel) == 1, "summon follow: a 3-step path keeps its first step only");
		// SHORTER THAN THE HEEL: keep nothing. Not a negative, and not the whole path - both of those are the
		// underflow this clamp exists for, and an unsigned underflow here would ask the mover to walk four
		// billion steps.
		check(follow_path_keep(2, heel) == 0 && follow_path_keep(1, heel) == 0 && follow_path_keep(0, heel) == 0,
		      "summon follow: a path no longer than the heel distance keeps nothing (no underflow)");
		// A HEEL OF 0 KEEPS THE WHOLE PATH - it walks right up to the owner and is stopped by the tile rule,
		// which is what "as close as the world allows" means.
		check(follow_path_keep(5, 0) == 5, "summon follow: a heel of 0 keeps every planned step");
		// AND A NEGATIVE DISTANCE CANNOT EXTEND IT. The config parser refuses one; this is the second lock,
		// because "keep MORE steps than were planned" would walk the summon straight past its owner.
		check(follow_path_keep(5, -3) == 5, "summon follow: a negative heel distance never lengthens the path");

		// --- THE LEASH, AND WHERE IT IS ANCHORED ---
		//
		// THE ANCHOR IS THE ENTIRE DIFFERENCE BETWEEN A PET AND A MONSTER. A creature is leashed to its spawn
		// tile and goes home when a fight drags it away; a summon is leashed to its SUMMONER, because a pet
		// anchored to the tile it was conjured on would break off a fight standing right beside its owner
		// purely because the two of them had walked away from where the spell was cast.
		check(!summon_chase_leashed(true, 0, leash) && !summon_chase_leashed(true, leash, leash),
		      "summon leash: within the leash of its summoner the chase continues");
		check(summon_chase_leashed(true, leash + 1, leash),
		      "summon leash: one tile past the leash the chase breaks off");
		// AN ABSENT OWNER NEVER LEASHES, and this is not a nicety: the orphan rule has already turned the
		// creature back into an ordinary one by the time this is asked, so answering "leashed" as well would
		// have two rules acting on one tick with two different anchors - and the summon would abandon a fight
		// it is entitled to finish, for a reason that no longer exists.
		check(!summon_chase_leashed(false, 999, leash),
		      "summon leash: an absent owner never leashes (the orphan rule owns that case)");

		return check.ok();
	}

	bool world_runtime::self_test_summon_target_inheritance()
	{
		hb::shared::util::self_test_checks check;

		constexpr std::int64_t owner_character = 501;
		constexpr std::int64_t stranger_character = 502;
		constexpr std::uint32_t owner_object = 9001;
		constexpr std::uint32_t foe = 9002;
		constexpr std::uint32_t sibling = 9003;
		constexpr double now = 100.0;
		constexpr double open = 0.0;        // the retarget floor has elapsed
		constexpr double closed = now + 1.0; // it has not
		constexpr bool offensive = false;
		constexpr bool defensive = true;
		constexpr bool defends_on = true;
		constexpr bool defends_off = false;

		// THE ROW THAT MUST BE TRUE, first and for the reason the resurrection test states it: a rule made
		// entirely of refusals passes a one-sided test while producing a pet that never helps with anything,
		// which is indistinguishable from the feature not being built.
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_on, now, open) == inherit_verdict::accept,
		      "summon inherit: a summon takes the target its own summoner just attacked");
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, defensive,
		                             defends_on, now, open) == inherit_verdict::accept,
		      "summon inherit: a summon also takes whatever just attacked its summoner");

		// SOMEBODY ELSE'S PET DOES NOT ANSWER TO YOU. Keyed on the CHARACTER id, which is what makes it
		// survive a relog - an object-id link would have handed a stranger's summons to whoever happened to
		// be minted that id next.
		check(summon_inherit_verdict(stranger_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_on, now, open) == inherit_verdict::not_my_summoner,
		      "summon inherit: another player's summon ignores this engagement");
		// AND AN ORDINARY CREATURE INHERITS NOTHING. 0 is npc::summoner_character_id's "not a summon"
		// sentinel, so a rule that treated two zeros as a match would put every wild animal in the world on
		// the target of whichever player it happened to be compared against.
		check(summon_inherit_verdict(0, 0, foe, owner_object, 0, offensive, defends_on, now, open) ==
		          inherit_verdict::not_my_summoner,
		      "summon inherit: a creature with no summoner never inherits (0 matches nobody)");

		// NEVER TURN ON YOUR OWN SUMMONER. Reachable, and not as an edge case: a player standing in their own
		// fire field is reported by the damage funnel as BOTH the source and the victim, so the defensive half
		// would otherwise set a caster's whole pack on the caster.
		check(summon_inherit_verdict(owner_character, owner_character, owner_object, owner_object, 0, defensive,
		                             defends_on, now, open) == inherit_verdict::owner_is_target,
		      "summon inherit: a summon never turns on its own summoner");

		// NEVER TURN ON A LITTERMATE. The offensive half fires whenever the owner harms anything, and an
		// owner's splash or field catches their own other summons - which ends with a caster's three pets
		// fighting each other while the thing that hit them walks away.
		check(summon_inherit_verdict(owner_character, owner_character, sibling, owner_object, owner_character,
		                             offensive, defends_on, now, open) == inherit_verdict::sibling_is_target,
		      "summon inherit: a summon never turns on another summon of the same owner");
		// A STRANGER'S SUMMON IS A PERFECTLY GOOD TARGET, which is the assertion that stops the rule above
		// from being written as "never attack a summon".
		check(summon_inherit_verdict(owner_character, owner_character, sibling, owner_object,
		                             stranger_character, offensive, defends_on, now, open) ==
		          inherit_verdict::accept,
		      "summon inherit: another player's summon IS a valid inherited target");

		// THE RETARGET FLOOR. A summoner alternating swings between two creatures would otherwise flip their
		// pet's target on every blow and it would close on neither - a pet that looks indecisive rather than
		// broken, which is exactly what a play session rationalises as "the AI is a bit dumb".
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_on, now, closed) == inherit_verdict::too_soon,
		      "summon inherit: a second target inside the retarget floor is refused");
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_on, now, now) == inherit_verdict::accept,
		      "summon inherit: the retarget floor opens exactly when it elapses");

		// THE DIAL. combat.spells.summon_defends_summoner is the half the user never asked for and therefore
		// the one most likely to be turned off - so the rule must answer DIFFERENTLY with it off, and
		// identically for the offensive half either way.
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, defensive,
		                             defends_off, now, open) == inherit_verdict::defense_disabled,
		      "summon inherit: with defence off, an attack on the summoner is not inherited");
		check(summon_inherit_verdict(owner_character, owner_character, foe, owner_object, 0, offensive,
		                             defends_off, now, open) == inherit_verdict::accept,
		      "summon inherit: turning defence off leaves the OFFENSIVE half untouched");
		// AND THE DIAL DOES NOT OUTRANK THE SAFETY REFUSALS: with defence off, an attack on the owner by the
		// owner still reports the owner refusal rather than the dial, so the two locks stay independent.
		check(summon_inherit_verdict(owner_character, owner_character, owner_object, owner_object, 0, defensive,
		                             defends_off, now, open) == inherit_verdict::owner_is_target,
		      "summon inherit: the self-target refusal is checked ahead of the defence dial");

		return check.ok();
	}

	bool world_runtime::self_test_chase_drop_reasons()
	{
		hb::shared::util::self_test_checks check;

		constexpr bool here = true;  // the target is alive and on our map
		constexpr bool gone = false;
		constexpr bool yes = true;
		constexpr bool no = false;

		// --- THE ONE THIS EXISTS FOR: CONCEALMENT ENDS A CHASE (spells.md 4.67) ---
		//
		// The user reported twice that Invisibility did nothing, and this is why: the chase branch dropped a
		// target for four reasons and being unable to SEE it was not one of them, so two slimes tracked a
		// concealed player across three tiles with perfect live positioning. Nothing else in the drop has
		// changed, which is what the row below pins - a visible target with nothing else wrong is still chased.
		check(resolve_chase_drop(here, yes, no, no) == chase_drop_reason::concealed,
		      "chase drop: a target that conceals itself is let go");
		check(resolve_chase_drop(here, no, no, no) == chase_drop_reason::keep,
		      "chase drop: a visible target inside both leashes is still chased");

		// --- THE OTHER FOUR VERDICTS, UNCHANGED ---
		check(resolve_chase_drop(gone, no, no, no) == chase_drop_reason::target_lost,
		      "chase drop: a target that is dead, gone or on another map is lost");
		check(resolve_chase_drop(here, no, yes, no) == chase_drop_reason::leashed,
		      "chase drop: a target past the leash is dropped");
		check(resolve_chase_drop(here, no, no, yes) == chase_drop_reason::strayed,
		      "chase drop: a creature that strayed from its anchor breaks off");

		// --- PRECEDENCE, WHICH IS WHAT DECIDES WHAT THE LOG SAYS ---
		//
		// GONE OUTRANKS CONCEALED, and this is the row that keeps the evidence line honest. A player who dies
		// or logs out while concealed leaves both flags true for one tick; reporting that as "lost to
		// concealment" would print proof of the spell working for an event the spell had no part in - and the
		// concealment log line is the only evidence this change can be verified by.
		check(resolve_chase_drop(gone, yes, yes, yes) == chase_drop_reason::target_lost,
		      "chase drop: a target that is GONE is reported as lost, never as concealed");
		// CONCEALED OUTRANKS BOTH LEASHES, because it is the only one of the three the target chose. A player
		// casting Invisibility at the edge of a leash is escaping by the spell; crediting the leash would hide
		// exactly the behaviour 4.67 was written to make visible.
		check(resolve_chase_drop(here, yes, yes, no) == chase_drop_reason::concealed &&
		          resolve_chase_drop(here, yes, no, yes) == chase_drop_reason::concealed,
		      "chase drop: concealment is reported ahead of either leash");

		return check.ok();
	}

	bool world_runtime::self_test_outcome_magnitude_scaling()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// --- THE ROLL AND THE TOOLTIP ARE ONE FORMULA (spells.md 4.74) ---
		//
		// A tooltip that disagrees with the roll is invisible from inside the game: the book row is believed, and a
		// heal that lands higher than it reads as a lucky roll. So every roll of a band goes through the server's own
		// post-dice arithmetic, and the band a client would compute - from the row the cache ships, parsed back off
		// the real codec, against the seven-stat array laid out the way the wire lays it out - must be exactly the
		// lowest and the highest of them. Neither side is restated here; both are the functions the running code calls.
		const auto band_matches_every_roll = [](const spell_outcome_def& outcome, const stat_block& caster)
		{
			int lowest = std::numeric_limits<int>::max();
			int highest = std::numeric_limits<int>::min();
			for (int rolled = outcome.magnitude_min; rolled <= outcome.magnitude_max; ++rolled)
			{
				const int paid = scaled_outcome_roll(outcome, caster, rolled);
				lowest = std::min(lowest, paid);
				highest = std::max(highest, paid);
			}
			hb::shared::net::spell_cache_row row;
			row.tooltip_magnitude = magnitude_band_of(outcome);
			const std::vector<hb::shared::net::spell_cache_row> parsed =
				hb::shared::net::parse_spells_blob(hb::shared::net::serialize_spells_blob({row}));
			if (parsed.size() != 1)
			{
				return false;
			}
			const std::array<int, game::primary_stat_count> wire_stats = primary_stats_of(caster);
			const game::magnitude_band& shipped = parsed.front().tooltip_magnitude;
			const game::magnitude_range quoted =
				game::scaled_band(shipped, game::primary_stat_of(shipped.scale_stat, wire_stats));
			return quoted.min == lowest && quoted.max == highest;
		};

		constexpr double spirit_heal_rate = 4.04545; // world.db 0113, Heal and Great Heal
		constexpr double magic_rate_1999 = 0.33333;  // the 1999 MAG/3.3 every other scaled row carries
		constexpr int spirit_200 = 200;
		constexpr int great_heal_min = 12;
		constexpr int great_heal_max = 32;
		constexpr int great_heal_min_at_spirit_200 = 109;
		constexpr int great_heal_max_at_spirit_200 = 291;
		constexpr int heal_min = 4;
		constexpr int heal_max = 12;
		constexpr int heal_min_at_spirit_200 = 36;
		constexpr int heal_max_at_spirit_200 = 109;

		stat_block spirited;
		spirited.spirit = spirit_200;
		spell_outcome_def great_heal;
		great_heal.kind = static_cast<int>(game::outcome_kind::heal);
		great_heal.magnitude_min = great_heal_min;
		great_heal.magnitude_max = great_heal_max;
		great_heal.scale_stat = static_cast<int>(game::stat_code::spirit);
		great_heal.scale_percent_per = spirit_heal_rate;
		check(scaled_outcome_roll(great_heal, spirited, great_heal_min) == great_heal_min_at_spirit_200 &&
		          scaled_outcome_roll(great_heal, spirited, great_heal_max) == great_heal_max_at_spirit_200,
		      "magnitude: Great Heal at Spirit 200 pays 109 to 291, the figure world.db 0113's own table gives");
		check(band_matches_every_roll(great_heal, spirited),
		      "magnitude: Great Heal's tooltip band at Spirit 200 is exactly its lowest and highest roll");
		spell_outcome_def heal = great_heal;
		heal.magnitude_min = heal_min;
		heal.magnitude_max = heal_max;
		check(scaled_outcome_roll(heal, spirited, heal_min) == heal_min_at_spirit_200 &&
		          scaled_outcome_roll(heal, spirited, heal_max) == heal_max_at_spirit_200,
		      "magnitude: Heal at Spirit 200 pays 36 to 109, the same table's other column");
		check(band_matches_every_roll(heal, spirited),
		      "magnitude: Heal's tooltip band at Spirit 200 is exactly its lowest and highest roll");

		// --- THE ORDER IS THE FORMULA: THE BONUS IS ADDED AFTER THE SCALING, AND NEVER SCALED ---
		//
		// A rate of 100% per point at one point doubles the roll, so a roll of 5 with a bonus of 3 pays 13. A bonus
		// folded in before the scaling - the shape the tooltip used to ship - would make it 16.
		constexpr double doubling_rate = 100.0;
		constexpr int one_point = 1;
		constexpr int roll_of_five = 5;
		constexpr int doubled_roll = 10;
		constexpr int bonus_of_three = 3;
		constexpr int doubled_then_bonus = 13;
		spell_outcome_def doubling;
		doubling.magnitude_min = roll_of_five;
		doubling.magnitude_max = roll_of_five;
		doubling.magnitude_bonus = bonus_of_three;
		doubling.scale_stat = static_cast<int>(game::stat_code::magic);
		doubling.scale_percent_per = doubling_rate;
		stat_block one_magic;
		one_magic.magic = one_point;
		check(scaled_outcome_roll(doubling, one_magic, roll_of_five) == doubled_then_bonus,
		      "magnitude: the bonus is added AFTER the scaling and is never scaled itself");

		// A FLOORED, BONUSED MAG ROW, at its floor and above it. At the floor nothing scales and the bonus still lands;
		// above it every roll the band holds sits between the tooltip's two ends, and both ends are rolls.
		constexpr int strike_min = 1;
		constexpr int strike_max = 6;
		constexpr int strike_bonus = 3;
		constexpr int strike_floor = 10;
		constexpr int magic_150 = 150;
		spell_outcome_def strike;
		strike.magnitude_min = strike_min;
		strike.magnitude_max = strike_max;
		strike.magnitude_bonus = strike_bonus;
		strike.scale_stat = static_cast<int>(game::stat_code::magic);
		strike.scale_floor = strike_floor;
		strike.scale_percent_per = magic_rate_1999;
		stat_block at_floor;
		at_floor.magic = strike_floor;
		check(scaled_outcome_roll(strike, at_floor, strike_max) == strike_max + strike_bonus,
		      "magnitude: a stat AT the floor scales nothing, and the bonus still lands");
		stat_block mage;
		mage.magic = magic_150;
		check(band_matches_every_roll(strike, mage),
		      "magnitude: a floored, bonused MAG band's tooltip is exactly its lowest and highest roll");

		// THE STAT THE ROW NAMES, AND NO OTHER. Spirit 200 does nothing for a MAG row; no stat and an unknown code
		// scale nothing at all - the answer the server's roll always gave both.
		check(scaled_outcome_roll(strike, spirited, strike_max) == strike_max + strike_bonus,
		      "magnitude: a MAG row ignores every stat but MAG");
		constexpr int unknown_stat_code = 99;
		spell_outcome_def unscaled = strike;
		unscaled.scale_stat = static_cast<int>(game::stat_code::none);
		stat_block everything;
		everything.strength = magic_150;
		everything.vitality = magic_150;
		everything.dexterity = magic_150;
		everything.intelligence = magic_150;
		everything.magic = magic_150;
		everything.spirit = magic_150;
		everything.agility = magic_150;
		check(scaled_outcome_roll(unscaled, everything, strike_max) == strike_max + strike_bonus,
		      "magnitude: a row naming no stat scales nothing");
		unscaled.scale_stat = unknown_stat_code;
		check(scaled_outcome_roll(unscaled, everything, strike_max) == strike_max + strike_bonus &&
		          band_matches_every_roll(unscaled, everything),
		      "magnitude: a stat code this build does not know scales nothing, on the roll and on the tooltip alike");

		// EACH CODE READS ITS OWN STAT. Pinned for all seven because the canonical array (primary_stats_of) is now the
		// one place the order is written, and a swap there would scale a Spirit row on Magic with no other check to
		// notice - the roll and the tooltip would still agree with each other, both wrong.
		const std::array<game::stat_code, game::primary_stat_count> codes = {
			game::stat_code::strength,     game::stat_code::vitality, game::stat_code::dexterity,
			game::stat_code::intelligence, game::stat_code::magic,    game::stat_code::spirit,
			game::stat_code::agility};
		bool every_code_reads_its_own_stat = true;
		for (std::size_t lit = 0; lit < codes.size(); ++lit)
		{
			stat_block single;
			const std::array<int*, game::primary_stat_count> slots = {
				&single.strength, &single.vitality, &single.dexterity, &single.intelligence,
				&single.magic,    &single.spirit,   &single.agility};
			*slots[lit] = one_point;
			spell_outcome_def probe = doubling;
			probe.magnitude_bonus = 0;
			for (std::size_t asked = 0; asked < codes.size(); ++asked)
			{
				probe.scale_stat = static_cast<int>(codes[asked]);
				const int expected = asked == lit ? doubled_roll : roll_of_five;
				if (scaled_outcome_roll(probe, single, roll_of_five) != expected)
				{
					every_code_reads_its_own_stat = false;
				}
			}
		}
		check(every_code_reads_its_own_stat, "magnitude: each of the seven stat codes scales on its own stat and no other");

		return check.ok();
	}

	bool world_runtime::self_test_status_chain_of_command()
	{
		hb::shared::util::self_test_checks check;

		// --- FIELD SPELL -> CASTER -> WORLD -> STATUS, AND BACK (user, 2026-09-10; spells.md 4.74) ---
		//
		// Walked through the functions the field tick, apply_status and the status sweep actually call, in the order
		// they call them: the field builds the status's source, apply_status lands it on the victim, the sweep finds it
		// due and announces the tick. The assertion the user's report turns on is the one in capitals - the tick names
		// the FIELD'S CASTER - because that id is how a caster's own client draws the damage they dealt through a field
		// the world now owns. Everything else is the half that was missing: from the status end, which field, which
		// cast and which spell.
		constexpr std::uint32_t caster_id = 4401;
		constexpr std::int64_t caster_character_id = 77;
		constexpr std::uint32_t victim_id = 4402;
		constexpr int fire_wall_spell_id = 38;
		constexpr std::uint32_t placing_cast_id = 9150;
		constexpr std::uint32_t wall_field_id = 612;
		constexpr int burn_status_id = 7;
		constexpr int burn_magnitude = 10;
		constexpr int burn_paid = 7;
		constexpr double placed_at = 500.0;
		constexpr double burn_seconds = 8.0;
		constexpr double tick_seconds = 1.0;
		constexpr double half = 0.5;

		ground_field wall;
		wall.field_id = wall_field_id;
		wall.caster_id = caster_id;
		wall.caster_character_id = caster_character_id;
		wall.cast_id = placing_cast_id;
		wall.spell_id = fire_wall_spell_id;

		const status_source from_field = field_status_source(wall);
		check(from_field.caster_id == caster_id,
		      "chain of command: a status a field applies is sourced to the FIELD'S CASTER, not to the field");
		check(from_field.field_id == wall_field_id && from_field.cast_id == placing_cast_id &&
		          from_field.spell_id == fire_wall_spell_id,
		      "chain of command: it also names the field, the cast that placed it and the spell");

		active_status burning = fresh_active_status(burn_status_id, burn_magnitude, placed_at + burn_seconds,
		                                            tick_seconds, from_field, placed_at);
		check(burning.source.caster_id == caster_id && burning.source.field_id == wall_field_id &&
		          burning.source.cast_id == placing_cast_id && burning.source.spell_id == fire_wall_spell_id,
		      "chain of command: the whole provenance lands on the live status unchanged");
		check(!status_tick_comes_due(burning, placed_at + tick_seconds * half),
		      "chain of command: the burn is not due half a tick after it lands");
		check(status_tick_comes_due(burning, placed_at + tick_seconds),
		      "chain of command: the burn comes due one tick after it lands");
		const std::optional<hb::shared::net::spell_hit> tick =
			status_tick_announcement(victim_id, burning.source.caster_id, burn_paid, false);
		check(tick.has_value() && tick->caster_id == caster_id && tick->target_id == victim_id &&
		          tick->amount == burn_paid,
		      "chain of command: A FIELD-APPLIED STATUS'S TICK NAMES THE FIELD'S CASTER as caster_id - the id the "
		      "caster's client draws the damage they dealt through the field by");

		// A CAST APPLIES DIRECTLY, and its chain has no field in it.
		constexpr std::uint32_t strike_cast_id = 9151;
		constexpr int mass_fire_strike_spell_id = 16;
		pending_cast strike;
		strike.cast_id = strike_cast_id;
		strike.caster_id = caster_id;
		strike.spell.id = mass_fire_strike_spell_id;
		const status_source from_cast = cast_status_source(strike);
		check(from_cast.caster_id == caster_id && from_cast.spell_id == mass_fire_strike_spell_id &&
		          from_cast.cast_id == strike_cast_id && from_cast.field_id == 0,
		      "chain of command: a status a cast applies names the caster, the cast and the spell, and no field");

		// AND THE LOG SAYS ALL OF IT, in one fixed shape a single pattern finds on any apply or tick line.
		check(describe_status_source(from_field) == "caster 4401 spell 38 cast 9150 field 612",
		      "chain of command: the log line names every link, so one line walks the chain back");

		return check.ok();
	}

	bool world_runtime::self_test_status_tick_sweep_rules()
	{
		hb::shared::util::self_test_checks check;

		// --- A MOVING OR CHASING CREATURE KEEPS TAKING STATUS TICKS (user report, 2026-09-10) ---
		//
		// "A chasing NPC's poison stopped." The live log said otherwise: npc 536876553 ticked every second through its
		// whole pursuit and paid 0 each time, at poison's 1-hp floor. So the finding is a floor that looks like a stop,
		// and what is worth pinning is the ABSENCE of a movement gate: a creature chasing, and mid-step on every tick,
		// must take exactly as many ticks as one standing still - through the two functions the sweep asks.
		constexpr std::uint32_t caster_id = 4401;
		constexpr int poison_spell_id = 31;
		constexpr std::uint32_t poison_cast_id = 9152;
		constexpr int poison_status_id = 6;
		constexpr int venom = 12;
		constexpr double start = 100.0;
		constexpr double poison_seconds = 30.0;
		constexpr double tick_seconds = 1.0;
		constexpr int seconds_chased = 8;
		constexpr std::int16_t start_tile = 10;

		npc chaser;
		chaser.state = npc::ai_state::chase;
		chaser.target_id = caster_id;
		chaser.entity.set_tile(start_tile, start_tile);
		chaser.statuses.push_back(fresh_active_status(poison_status_id, venom, start + poison_seconds, tick_seconds,
		                                              status_source{caster_id, poison_spell_id, poison_cast_id, 0},
		                                              start));
		npc still = chaser;
		still.state = npc::ai_state::wander;
		int chaser_ticks = 0;
		int still_ticks = 0;
		for (int second = 1; second <= seconds_chased; ++second)
		{
			const double now = start + second * tick_seconds;
			// a fresh step on every tick, so the creature is mid-slide at the very moment each tick is asked about
			chaser.entity.start_move(hb::shared::game::direction::east, true);
			if (creature_takes_status_ticks(chaser))
			{
				for (active_status& live : chaser.statuses)
				{
					chaser_ticks += status_tick_comes_due(live, now) ? 1 : 0;
				}
			}
			if (creature_takes_status_ticks(still))
			{
				for (active_status& live : still.statuses)
				{
					still_ticks += status_tick_comes_due(live, now) ? 1 : 0;
				}
			}
		}
		check(chaser.state == npc::ai_state::chase && chaser.entity.is_moving(),
		      "status sweep: the creature under test really is chasing, and mid-step");
		check(creature_takes_status_ticks(chaser),
		      "status sweep: A CHASING, MID-STEP CREATURE TAKES STATUS TICKS - the sweep has no movement gate");
		check(chaser_ticks == seconds_chased && chaser_ticks == still_ticks,
		      "status sweep: a poisoned creature chasing for eight seconds ticks eight times, as often as one standing "
		      "still");
		npc returning = chaser;
		returning.state = npc::ai_state::returning;
		check(creature_takes_status_ticks(returning),
		      "status sweep: a creature walking home after a lost chase ticks too");
		npc corpse = chaser;
		corpse.dead = true;
		check(!creature_takes_status_ticks(corpse),
		      "status sweep: a corpse takes none - kill_creature shed its statuses, and a survivor takes no tick on the body");

		// --- A TICK AT THE DAMAGE FLOOR PAYS 0 AND ANNOUNCES NOTHING ---
		//
		// Which is what made that working poison look stopped: a 0 draws no number over anybody, so from a client a
		// floored tick and a missing tick are the same picture. The amount is already the WARDED amount, so a tick a
		// ward nullified is the same silent 0.
		constexpr std::uint32_t victim_id = 536876553;
		constexpr int poison_floor_hp = 1;
		constexpr int burn_floor_hp = 0;
		constexpr int rolled = 7;
		constexpr int at_floor_hp = 1;
		constexpr int near_floor_hp = 5;
		constexpr int healthy_hp = 20;
		constexpr int dying_hp = 3;
		const int floored = status_tick_payable(rolled, poison_floor_hp, at_floor_hp);
		check(floored == 0, "status sweep: a poison tick on a body already at its 1-hp floor pays 0");
		check(!status_tick_announcement(victim_id, caster_id, floored, false).has_value(),
		      "status sweep: A TICK AT THE DAMAGE FLOOR PAYS 0 AND ANNOUNCES NOTHING");
		check(status_tick_payable(rolled, poison_floor_hp, near_floor_hp) == near_floor_hp - poison_floor_hp,
		      "status sweep: poison takes a body down TO its floor and stops there");
		check(status_tick_payable(rolled, poison_floor_hp, healthy_hp) == rolled,
		      "status sweep: above its floor a poison tick pays in full");
		check(status_tick_payable(rolled, burn_floor_hp, dying_hp) == rolled,
		      "status sweep: burn has no floor - a tick bigger than what is left pays in full, which kills");
		check(status_tick_payable(0, poison_floor_hp, healthy_hp) == 0 &&
		          !status_tick_announcement(victim_id, caster_id, 0, false).has_value(),
		      "status sweep: a tick a ward nullified pays 0 and is just as silent");
		const std::optional<hb::shared::net::spell_hit> killing =
			status_tick_announcement(victim_id, caster_id, rolled, true);
		check(killing.has_value() && killing->amount == rolled && killing->killed == 1 &&
		          killing->caster_id == caster_id,
		      "status sweep: a tick that took health says how much, names its source, and says when it killed");

		return check.ok();
	}

	bool world_runtime::self_test_status_application_aggression()
	{
		namespace game = hb::shared::game;
		hb::shared::util::self_test_checks check;

		// --- A HARMFUL STATUS IS AN ATTACK (user, 2026-09-10; spells.md 4.77) ---
		//
		// Asked whether poisoning, paralyzing or confusing a same-faction player - before any damage - should open the
		// fight-back window a hit does: "Yes, a harmful status is an attack." Walked through what the resolvers call,
		// in their order: the status's source from cast_status_source / field_status_source, the affliction bit from
		// outcome_harms_subject, and the record from note_status_aggression - on real sessions - then read back through
		// is_retaliating_against, the question judge_player_kill asks before it brands. The blow it mirrors goes
		// through note_harm_aggression, which is the call apply_health_delta makes.
		constexpr std::uint32_t caster_id = 4501;
		constexpr std::uint32_t victim_id = 4502;
		constexpr std::int64_t caster_character_id = 78;
		constexpr int poison_spell_id = 31;         // world.db spells: poison
		constexpr int poison_cloud_spell_id = 37;   // world.db spells: poison_cloud
		constexpr int poison_status_id = 6;         // world.db status_effects: poison, an affliction
		constexpr int defense_shield_status_id = 2; // world.db status_effects: defense_shield, a boon
		constexpr std::uint32_t poison_cast_id = 9160;
		constexpr std::uint32_t answer_cast_id = 9161;
		constexpr std::uint32_t placing_cast_id = 9162;
		constexpr std::uint32_t cloud_field_id = 614;
		constexpr double cast_at = 700.0;
		constexpr double answered_at = 705.0;
		constexpr bool landed = true;
		constexpr bool changed_nothing = false;
		const double window = criminal_config{}.mutual_combat_window_seconds;

		// a player of one faction, built the way accept_clients builds a session, with nothing connected
		const auto aresden_player = [](std::uint32_t id)
		{
			client_session session{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
			session.entity.set_id(id);
			session.entity.set_faction(game::faction::aresden);
			return session;
		};
		// the resolvers' own classification, word for word
		const auto affliction_of = [](const status_effect_definition& status)
		{
			return outcome_harms_subject(static_cast<int>(game::outcome_kind::apply_status), !status.positive);
		};
		// one mark, naming this aggressor, until this deadline - the whole of what the record holds
		const auto holds_one_mark = [](const client_session& subject, std::uint32_t aggressor, double expires)
		{
			return subject.aggressors.size() == 1 && subject.aggressors.front().aggressor_id == aggressor &&
			       subject.aggressors.front().expires_at_seconds == expires;
		};
		status_effect_definition poison;
		poison.id = poison_status_id;
		poison.internal_name = "poison";
		poison.positive = false;
		status_effect_definition defense_shield;
		defense_shield.id = defense_shield_status_id;
		defense_shield.internal_name = "defense_shield";
		defense_shield.positive = true;

		// --- THE CAST PATH ---
		pending_cast poisoning;
		poisoning.cast_id = poison_cast_id;
		poisoning.caster_id = caster_id;
		poisoning.spell.id = poison_spell_id;
		const status_source from_cast = cast_status_source(poisoning);

		client_session caster = aresden_player(caster_id);
		client_session victim = aresden_player(victim_id);
		check(caster.entity.get_faction() == victim.entity.get_faction() && affliction_of(poison) &&
		          !affliction_of(defense_shield),
		      "status aggression: the pair under test share a faction, poison is an affliction and a shield is not");
		note_status_aggression(victim, &caster, from_cast, affliction_of(poison), landed, window, cast_at);
		check(is_retaliating_against(victim, caster_id, cast_at),
		      "status aggression: A HARMFUL STATUS APPLIED TO A SAME-FACTION PLAYER OPENS THE WINDOW - the victim may "
		      "answer the caster with no brand");
		check(!is_retaliating_against(caster, victim_id, cast_at),
		      "status aggression: the window is one-sided - the caster earns no right to answer their own victim");
		client_session struck = aresden_player(victim_id);
		note_harm_aggression(struck, health_source{&caster, caster_id}, landed, window, cast_at);
		check(holds_one_mark(victim, caster_id, cast_at + window) && holds_one_mark(struck, caster_id, cast_at + window),
		      "status aggression: the mark a harmful status leaves is exactly the mark a blow from the same caster "
		      "leaves");

		client_session shielded = aresden_player(victim_id);
		note_status_aggression(shielded, &caster, from_cast, affliction_of(defense_shield), landed, window, cast_at);
		check(shielded.aggressors.empty(),
		      "status aggression: A BENEFICIAL STATUS DOES NOT OPEN THE WINDOW - a ward on a same-faction player is no "
		      "attack");

		client_session self_poisoner = aresden_player(caster_id);
		note_status_aggression(self_poisoner, &self_poisoner, from_cast, affliction_of(poison), landed, window, cast_at);
		check(self_poisoner.aggressors.empty(),
		      "status aggression: A SELF-APPLICATION DOES NOT OPEN THE WINDOW - a player who poisons themselves is not "
		      "their own aggressor");

		client_session already_poisoned = aresden_player(victim_id);
		note_status_aggression(already_poisoned, &caster, from_cast, affliction_of(poison), changed_nothing, window,
		                       cast_at);
		check(already_poisoned.aggressors.empty(),
		      "status aggression: a harmful status that changed nothing on its victim opens nothing, as a blow paying 0 "
		      "does");

		// ANSWERED IN KIND. The victim poisons the caster back inside the window: that is retaliation, so the victim's
		// own exemption runs again from the answer and the caster, who threw the first punch, is given nothing.
		client_session first_striker = aresden_player(caster_id);
		client_session answerer = aresden_player(victim_id);
		note_status_aggression(answerer, &first_striker, from_cast, affliction_of(poison), landed, window, cast_at);
		pending_cast answering;
		answering.cast_id = answer_cast_id;
		answering.caster_id = victim_id;
		answering.spell.id = poison_spell_id;
		note_status_aggression(first_striker, &answerer, cast_status_source(answering), affliction_of(poison), landed,
		                       window, answered_at);
		check(first_striker.aggressors.empty() && holds_one_mark(answerer, caster_id, answered_at + window),
		      "status aggression: answering with a harmful status is retaliation - it refreshes the victim's window and "
		      "the first striker earns nothing");

		// --- THE FIELD PATH ---
		ground_field cloud;
		cloud.field_id = cloud_field_id;
		cloud.caster_id = caster_id;
		cloud.caster_character_id = caster_character_id;
		cloud.cast_id = placing_cast_id;
		cloud.spell_id = poison_cloud_spell_id;
		const status_source from_field = field_status_source(cloud);

		client_session in_cloud = aresden_player(victim_id);
		note_status_aggression(in_cloud, &caster, from_field, affliction_of(poison), landed, window, cast_at);
		check(holds_one_mark(in_cloud, caster_id, cast_at + window) && holds_one_mark(victim, caster_id, cast_at + window),
		      "status aggression: THE FIELD PATH BEHAVES LIKE THE CAST PATH - poison a field lays on a same-faction "
		      "player marks the field's caster exactly as the cast did");

		client_session shielded_in_cloud = aresden_player(victim_id);
		client_session caster_in_own_cloud = aresden_player(caster_id);
		note_status_aggression(shielded_in_cloud, &caster, from_field, affliction_of(defense_shield), landed, window,
		                       cast_at);
		note_status_aggression(caster_in_own_cloud, &caster_in_own_cloud, from_field, affliction_of(poison), landed,
		                       window, cast_at);
		check(shielded_in_cloud.aggressors.empty() && caster_in_own_cloud.aggressors.empty(),
		      "status aggression: on the field path too, a beneficial status and the caster standing in their own field "
		      "open nothing");

		client_session left_in_cloud = aresden_player(victim_id);
		note_status_aggression(left_in_cloud, nullptr, from_field, affliction_of(poison), landed, window, cast_at);
		check(left_in_cloud.aggressors.empty(),
		      "status aggression: an author with no live session - a field's logged-out caster, or a creature - marks "
		      "nobody");

		return check.ok();
	}

	bool world_runtime::self_test_status_effects_wire()
	{
		hb::shared::util::self_test_checks check;

		// --- A TICKING STATUS'S TOOLTIP STATES WHAT IT TICKS FOR (user, 2026-09-10; spells.md 4.78) ---
		//
		// "We should probably add it, if it is needed." Poison and Burn told their victim how long was left and never
		// how hard they bite: active_status_entry carried the id, the countdown and the stacks, and the strength belongs
		// to the INSTANCE - one poison lands at 12 and another at 18, each scaled by its own caster. Every entry below
		// comes out of build_status_effects, the builder broadcast_status_effects and stream_to both send, and goes
		// through the real serialize and parse, so a field that compiled and never moved fails here rather than as a
		// status tooltip printing its tokens raw.
		constexpr std::uint32_t object_id = 536876601;
		constexpr double now = 400.0;
		constexpr int defense_shield_status_id = 2; // world.db status_effects: defense_shield, a ward with no tick
		constexpr int poison_status_id = 6;         // world.db status_effects: poison, default_tick_ms 1000
		constexpr int burn_status_id = 7;           // world.db status_effects: burn, default_tick_ms 1000
		constexpr int wide_status_id = 9001;        // no world.db row: an entry for the field widths alone
		constexpr int poison_magnitude = 12;        // Poison's own applied roll (world.db 0115, section 1)
		constexpr int burn_magnitude = 10;          // Fire Wall's burn
		constexpr int wide_magnitude = 70000;       // wider than a u16, so a narrowed writer or reader shows
		constexpr int poison_tick_ms = 1000;
		constexpr int uneven_tick_ms = 1001;        // the first interval a truncating cast sends one millisecond short
		constexpr int wide_tick_ms = 90000;         // wider than a u16 as well
		constexpr int burn_stacks = 3;              // stacks ahead of the appended fields, so a misaligned read shows
		constexpr double seconds_left = 8.0;
		constexpr double shield_seconds_left = 60.0;
		constexpr std::uint64_t ms_left = 8000;
		constexpr std::size_t message_header_bytes = 8; // u16 message id, u32 object id, u16 count
		constexpr std::size_t entry_bytes = 19;         // u16 id, u64 remaining_ms, u8 stacks, i32 magnitude, u32 tick_ms
		constexpr int longest_swept_tick_ms = 60000;    // every authored interval up to a minute
		constexpr double negative_interval_seconds = -1.0;
		const status_source nobody{};
		const auto as_wire_ms = [](int milliseconds)
		{
			return static_cast<std::uint32_t>(milliseconds);
		};

		// --- THE INTERVAL'S TWO UNITS ARE EXACT INVERSES ON EVERY AUTHORED VALUE ---
		//
		// apply_status turns a row's integer tick_ms into world-loop seconds and build_status_effects turns those
		// seconds back into the milliseconds the wire carries. Swept rather than sampled: measured 2026-09-10, a
		// truncating cast sends 372 of the intervals from 1 ms to a minute one millisecond short, the first at 1001 ms,
		// and nobody would think to pick those.
		bool every_interval_recovers = true;
		for (int authored = 1; authored <= longest_swept_tick_ms && every_interval_recovers; ++authored)
		{
			every_interval_recovers = status_tick_wire_ms(status_tick_seconds_of(authored)) == as_wire_ms(authored);
		}
		check(every_interval_recovers,
		      "status wire: every authored tick interval from 1 ms to a minute reaches the wire as the milliseconds it "
		      "was authored in - rounded to nearest, never truncated one short");
		check(status_tick_seconds_of(0) == 0.0 && status_tick_wire_ms(0.0) == 0u &&
		          status_tick_wire_ms(negative_interval_seconds) == 0u,
		      "status wire: no interval is 0 in both units, and a negative interval reports not periodic rather than "
		      "wrapping");

		// --- BUILT FROM THE LIVE STATUS ---
		std::vector<active_status> live;
		live.push_back(fresh_active_status(poison_status_id, poison_magnitude, now + seconds_left,
		                                   status_tick_seconds_of(poison_tick_ms), nobody, now));
		live.push_back(fresh_active_status(burn_status_id, burn_magnitude, now + seconds_left,
		                                   status_tick_seconds_of(uneven_tick_ms), nobody, now));
		live.back().stacks = burn_stacks;
		live.push_back(fresh_active_status(defense_shield_status_id, 0, now + shield_seconds_left,
		                                   status_tick_seconds_of(0), nobody, now));
		live.push_back(fresh_active_status(wide_status_id, wide_magnitude, now + seconds_left,
		                                   status_tick_seconds_of(wide_tick_ms), nobody, now));
		const hb::shared::net::entity_status_effects built = build_status_effects(object_id, live, now);
		const bool complete = built.statuses.size() == live.size();
		check(complete, "status wire: every live status becomes one entry");
		check(complete && built.statuses[0].magnitude == poison_magnitude &&
		          built.statuses[0].tick_ms == as_wire_ms(poison_tick_ms),
		      "status wire: a POISON entry carries its applied magnitude and its 1000 ms tick");
		check(complete && built.statuses[1].magnitude == burn_magnitude &&
		          built.statuses[1].tick_ms == as_wire_ms(uneven_tick_ms) && built.statuses[1].stacks == burn_stacks &&
		          built.statuses[1].remaining_ms == ms_left,
		      "status wire: a 1001 ms tick reports 1001, not the 1000 a truncation would - and the countdown and stacks "
		      "ahead of the new fields are untouched");
		check(complete && built.statuses[2].magnitude == 0 && built.statuses[2].tick_ms == 0u,
		      "status wire: a NON-PERIODIC status reports 0 / 0 - no magnitude, not periodic - so no tick band binds");
		check(complete && built.statuses[3].magnitude == wide_magnitude &&
		          built.statuses[3].tick_ms == as_wire_ms(wide_tick_ms),
		      "status wire: a magnitude and a tick wider than a u16 are carried whole");

		// --- THROUGH THE REAL CODEC ---
		const hb::shared::net::message sent = built.serialize();
		check(sent.payload.size() == message_header_bytes + entry_bytes * built.statuses.size(),
		      "status wire: NINETEEN BYTES AN ENTRY - the id, the countdown, the stacks, then the magnitude and the "
		      "tick, and nothing else");
		const std::optional<hb::shared::net::entity_status_effects> parsed =
			hb::shared::net::entity_status_effects::deserialize(sent);
		bool round_trips = parsed.has_value() && parsed->object_id == object_id &&
		                   parsed->statuses.size() == built.statuses.size();
		for (std::size_t i = 0; round_trips && i < built.statuses.size(); ++i)
		{
			const hb::shared::net::active_status_entry& wrote = built.statuses[i];
			const hb::shared::net::active_status_entry& came_back = parsed->statuses[i];
			round_trips = wrote.status_effect_id == came_back.status_effect_id &&
			              wrote.remaining_ms == came_back.remaining_ms && wrote.stacks == came_back.stacks &&
			              wrote.magnitude == came_back.magnitude && wrote.tick_ms == came_back.tick_ms;
		}
		check(round_trips,
		      "status wire: ROUND TRIP - every field of every entry, the ticking ones and the 0 / 0 ward alike, parses "
		      "back exactly as it was built");
		const hb::shared::net::message nothing_on_them = build_status_effects(object_id, {}, now).serialize();
		const std::optional<hb::shared::net::entity_status_effects> parsed_empty =
			hb::shared::net::entity_status_effects::deserialize(nothing_on_them);
		check(nothing_on_them.payload.size() == message_header_bytes && parsed_empty.has_value() &&
		          parsed_empty->statuses.empty(),
		      "status wire: an empty set is still the header alone and still parses as nothing on them - how an expiry, "
		      "and a death that left nothing, are announced");

		return check.ok();
	}

	bool world_runtime::self_test_status_magnitude_floor()
	{
		hb::shared::util::self_test_checks check;

		// --- A STATUS THAT AUTHORS A MAGNITUDE NEVER LANDS BELOW 1 (the SQL agent's finding, 2026-09-10; spells.md 4.78) ---
		//
		// Found while world.db 0115 was being written. On the CAST path a status's magnitude is grazed by the share of the
		// target standing on the struck tile, with no floor - the floor the graze refuses damage on purpose - so a sliver
		// of a Burn landed at 0. A 0 never ticks, and under 4.78 its tooltip band cannot bind. Worse, poison and burn
		// OVERWRITE on reapply, so a 0 landing on a target already afflicted set the live status to 0 for the rest of its
		// duration: a glancing second cast cured the first. Driven through the functions the resolvers call - the graze,
		// the landing floor, and the overwrite step apply_status takes.
		constexpr std::uint32_t first_caster_id = 4701;
		constexpr std::uint32_t second_caster_id = 4702;
		constexpr int poison_status_id = 6;      // world.db status_effects: poison; the overwrite step is driven directly
		constexpr int burn_magnitude = 10;       // every burn source's roll (world.db 0115, section 1)
		constexpr int poison_magnitude = 12;     // Poison's roll
		constexpr int cloud_kill_magnitude = 18; // Cloud Kill's and Mass Poison's
		constexpr double sliver_share = 0.02;    // a body barely on the tile: 10 x 0.02 and 12 x 0.02 both round to 0
		constexpr double half_share = 0.5;
		constexpr int half_a_burn = 5;
		constexpr int tick_ms = 1000;
		constexpr double now = 1200.0;
		constexpr double poison_seconds = 8.0;
		const status_source first_caster{first_caster_id, 0, 0, 0};
		const status_source second_caster{second_caster_id, 0, 0, 0};

		check(graze_paid(burn_magnitude, sliver_share) == 0,
		      "status floor: the defect is real - a 2% share of a magnitude-10 roll grazes to 0, as the graze rightly does "
		      "to damage");
		check(landed_status_magnitude(burn_magnitude, graze_paid(burn_magnitude, sliver_share)) ==
		          hb::shared::game::status_tick_roll_min,
		      "status floor: A SLIVER-SHARE CAST OF A MAGNITUDE-10 BURN LANDS AT 1, NOT 0");
		check(landed_status_magnitude(burn_magnitude, graze_paid(burn_magnitude, half_share)) == half_a_burn,
		      "status floor: above the floor the graze stands - half a body on the tile lands half a Burn of 10");
		check(landed_status_magnitude(0, 0) == 0,
		      "status floor: a status whose row authors no magnitude still lands at 0 - the floor is for a row that "
		      "authors one");

		active_status poisoned = fresh_active_status(poison_status_id, cloud_kill_magnitude, now + poison_seconds,
		                                             status_tick_seconds_of(tick_ms), first_caster, now);
		overwrite_active_status(poisoned,
		                        landed_status_magnitude(poison_magnitude, graze_paid(poison_magnitude, sliver_share)),
		                        now + poison_seconds, status_tick_seconds_of(tick_ms), second_caster, now);
		check(graze_paid(poison_magnitude, sliver_share) == 0 &&
		          poisoned.magnitude == hb::shared::game::status_tick_roll_min && poisoned.tick_interval > 0.0,
		      "status floor: A SLIVER LANDING ON A LIVE MAGNITUDE-18 POISON DOES NOT ZERO IT - the overwrite leaves a "
		      "poison of 1 that still ticks, where it used to leave 0");

		return check.ok();
	}

	bool world_runtime::self_test_status_reapply_strongest()
	{
		hb::shared::util::self_test_checks check;
		namespace game = hb::shared::game;

		// --- A RE-CAST KEEPS THE STRONGEST AND THE LONGEST (user, 2026-09-10; spells.md 4.81) ---
		//
		// Poison and Burn reapplied under `overwrite`, which replaces magnitude, expiry, cadence and source outright - so a
		// weak or grazing re-cast lightened a strong poison and a short one cut a long one short: a cure cheaper than Cure.
		// world.db 0117 moves both to `strongest`. EVERY CASE GOES THROUGH reapply_active_status, the already-carried half
		// of apply_status, so each check proves the policy code ROUTES to its step as well as what the step does.
		//
		// THE ROWS ARE SYNTHETIC ON PURPOSE. The policy is what is under test, and this run's world.db may or may not carry
		// 0117 yet; a check reading the seeded row would be testing when the seed landed, not the rule.
		constexpr int poison_status_id = 6;            // world.db status_effects: poison (its policy is set below)
		constexpr int seeded_strongest_code = 4;       // the integer world.db 0117 writes into reapply_policy
		constexpr int unnamed_policy_code = 5;         // one past the last named policy
		constexpr int negative_policy_code = -1;
		constexpr int wraps_onto_refuse_code = 256;    // a u8 cast lands it on refuse (0)
		constexpr int wraps_onto_strongest_code = 260; // a u8 cast lands it on strongest (4)
		constexpr std::uint32_t first_caster_id = 4811;
		constexpr std::uint32_t second_caster_id = 4812;
		constexpr std::uint32_t first_cast_id = 1;
		constexpr std::uint32_t second_cast_id = 2;
		constexpr std::uint32_t second_field_id = 3;   // the second application came from a field's tick
		constexpr int first_spell_id = 9811;
		constexpr int second_spell_id = 9812;
		constexpr int poison_magnitude = 12;           // Poison's roll
		constexpr int cloud_kill_magnitude = 18;       // Cloud Kill's and Mass Poison's
		constexpr int quick_tick_ms = 1000;
		constexpr int slow_tick_ms = 2000;
		constexpr double now = 1500.0;
		constexpr double long_seconds = 8.0;
		constexpr double short_seconds = 4.0;
		constexpr double tick_nearly_due_seconds = 0.25;
		constexpr double slow_tick_far_seconds = 1.75; // further off than a quick arrival's first tick
		constexpr double sliver_share = 0.02;          // 12 x 0.02 grazes to 0, which the landing floor lifts to 1
		constexpr int weathered_stacks = 2;            // not a count poison reaches; it shows stacks are left alone
		const status_source first_application{first_caster_id, first_spell_id, first_cast_id, 0};
		const status_source second_application{second_caster_id, second_spell_id, second_cast_id, second_field_id};
		const double quick_tick = status_tick_seconds_of(quick_tick_ms);
		const double slow_tick = status_tick_seconds_of(slow_tick_ms);
		const int strongest_code = static_cast<int>(game::reapply_policy::strongest);
		const int overwrite_code = static_cast<int>(game::reapply_policy::overwrite);

		const auto poison_row = [&](int policy, std::string_view internal_name)
		{
			status_effect_definition row;
			row.id = poison_status_id;
			row.internal_name = internal_name;
			row.reapply_policy = policy;
			row.default_tick_ms = quick_tick_ms;
			return row;
		};
		const status_effect_definition strongest_row = poison_row(strongest_code, "poison");
		const status_effect_definition overwrite_row = poison_row(overwrite_code, "poison");
		const auto same_source = [](const status_source& left, const status_source& right)
		{
			return left.caster_id == right.caster_id && left.spell_id == right.spell_id && left.cast_id == right.cast_id &&
			       left.field_id == right.field_id;
		};
		// a poison already on the carrier: how hard it rolls, how long is left, how fast it ticks, and whose it is
		const auto carried = [&](int magnitude, double seconds_left, double tick_seconds, const status_source& source)
		{
			return fresh_active_status(poison_status_id, magnitude, now + seconds_left, tick_seconds, source, now);
		};

		// --- THE CODE ---
		check(strongest_code == seeded_strongest_code && game::is_known_reapply_policy(seeded_strongest_code),
		      "strongest reapply: the policy is code 4 and the enum names it - the integer world.db 0117 seeds on Poison "
		      "and Burn");
		check(game::is_known_reapply_policy(static_cast<int>(game::reapply_policy::refuse)) &&
		          game::is_known_reapply_policy(static_cast<int>(game::reapply_policy::refresh)) &&
		          game::is_known_reapply_policy(overwrite_code) &&
		          game::is_known_reapply_policy(static_cast<int>(game::reapply_policy::stack)),
		      "strongest reapply: the four policies before it are still named - adding a fifth disables no row already "
		      "seeded");
		check(!game::is_known_reapply_policy(unnamed_policy_code) && !game::is_known_reapply_policy(negative_policy_code) &&
		          !game::is_known_reapply_policy(wraps_onto_refuse_code) &&
		          !game::is_known_reapply_policy(wraps_onto_strongest_code),
		      "strongest reapply: 5, -1, 256 and 260 name no policy - the last two are what a u8 cast wraps onto refuse "
		      "and strongest, which is why the loader asks the integer");

		// --- A WEAKER RE-CAST LEAVES BOTH ---
		{
			active_status live = carried(cloud_kill_magnitude, long_seconds, quick_tick, first_application);
			const active_status before = live;
			const bool changed = reapply_active_status(live, strongest_row, poison_magnitude, now + short_seconds,
			                                           slow_tick, second_application, now);
			check(!changed && live.magnitude == cloud_kill_magnitude && live.expires_at == before.expires_at,
			      "strongest reapply: A WEAKER RE-CAST LEAVES BOTH MAGNITUDE AND EXPIRY - a 12 for 4 s lands on an 18 "
			      "with 8 s left and changes nothing, so nothing is broadcast");
			check(same_source(live.source, first_application) && live.tick_interval == before.tick_interval &&
			          live.next_tick_at == before.next_tick_at,
			      "strongest reapply: and it takes neither the source nor the cadence - the 18 is still the poison doing "
			      "the damage, on its own clock");
		}

		// --- A STRONGER BUT SHORTER RE-CAST ---
		{
			active_status live = carried(poison_magnitude, long_seconds, slow_tick, first_application);
			const active_status before = live;
			const bool changed = reapply_active_status(live, strongest_row, cloud_kill_magnitude, now + short_seconds,
			                                           quick_tick, second_application, now);
			check(changed && live.magnitude == cloud_kill_magnitude && live.expires_at == before.expires_at,
			      "strongest reapply: A STRONGER BUT SHORTER RE-CAST RAISES THE MAGNITUDE AND KEEPS THE LONGER EXPIRY - "
			      "an 18 for 4 s on a 12 with 8 s left leaves an 18 with 8 s left");
			check(same_source(live.source, second_application) && live.tick_interval == quick_tick,
			      "strongest reapply: THE SOURCE AND TICK INTERVAL FOLLOW THE KEPT MAGNITUDE - the stronger arrival's "
			      "caster, spell, cast and field are recorded and its 1 s cadence ticks, though the clock is the older "
			      "cast's");
		}

		// --- A WEAKER BUT LONGER RE-CAST ---
		{
			active_status live = carried(cloud_kill_magnitude, short_seconds, slow_tick, first_application);
			const active_status before = live;
			const bool changed = reapply_active_status(live, strongest_row, poison_magnitude, now + long_seconds,
			                                           quick_tick, second_application, now);
			check(changed && live.magnitude == cloud_kill_magnitude && live.expires_at == now + long_seconds,
			      "strongest reapply: A WEAKER BUT LONGER RE-CAST KEEPS THE MAGNITUDE AND TAKES THE LONGER EXPIRY - a 12 "
			      "for 8 s on an 18 with 4 s left leaves an 18 with 8 s left");
			check(same_source(live.source, first_application) && live.tick_interval == before.tick_interval &&
			          live.next_tick_at == before.next_tick_at,
			      "strongest reapply: and the source and tick interval stay with the kept magnitude's application - the "
			      "longer, weaker cast lends its clock and nothing else");
		}

		// --- A TIE GOES TO THE NEWER APPLICATION ---
		{
			active_status live = carried(poison_magnitude, long_seconds, slow_tick, first_application);
			const bool changed = reapply_active_status(live, strongest_row, poison_magnitude, now + short_seconds,
			                                           quick_tick, second_application, now);
			check(changed && live.magnitude == poison_magnitude && same_source(live.source, second_application) &&
			          live.tick_interval == quick_tick && live.expires_at == now + long_seconds,
			      "strongest reapply: ON A MAGNITUDE TIE THE NEWER APPLICATION SUPPLIES THE SOURCE AND TICK INTERVAL - "
			      "and the longer expiry is still the one kept");
		}

		// --- A RE-CAST NEVER POSTPONES A TICK ALREADY DUE (the server's reading of 4.81) ---
		//
		// The ruling fixes the magnitude, the expiry, the source and the interval; it does not say when the next tick
		// falls. Restarting the clock at the arrival, as overwrite does, lets equal or stronger re-casts landing faster
		// than the status ticks push its tick back every time - a lighter status by another road. So the arrival keeps the
		// sooner.
		{
			active_status tied = carried(poison_magnitude, long_seconds, quick_tick, first_application);
			tied.next_tick_at = now + tick_nearly_due_seconds;
			const bool tied_changed = reapply_active_status(tied, strongest_row, poison_magnitude, now + long_seconds,
			                                                quick_tick, second_application, now);
			active_status overpowered = carried(poison_magnitude, long_seconds, quick_tick, first_application);
			overpowered.next_tick_at = now + tick_nearly_due_seconds;
			const bool overpowered_changed = reapply_active_status(overpowered, strongest_row, cloud_kill_magnitude,
			                                                       now + long_seconds, slow_tick, second_application, now);
			check(tied_changed && tied.next_tick_at == now + tick_nearly_due_seconds && overpowered_changed &&
			          overpowered.next_tick_at == now + tick_nearly_due_seconds,
			      "strongest reapply: A RE-CAST NEVER POSTPONES A TICK ALREADY DUE - an equal arrival, and a stronger "
			      "one with a slower cadence, landing 0.25 s before the live poison ticks both leave that tick where it "
			      "was");
			active_status slow = carried(poison_magnitude, long_seconds, slow_tick, first_application);
			slow.next_tick_at = now + slow_tick_far_seconds;
			const bool quickened = reapply_active_status(slow, strongest_row, cloud_kill_magnitude, now + long_seconds,
			                                             quick_tick, second_application, now);
			check(quickened && slow.next_tick_at == now + quick_tick && slow.tick_interval == quick_tick,
			      "strongest reapply: and a stronger arrival with a quicker cadence ticks on its own first interval "
			      "rather than waiting out the slower poison's - the sooner of the two");
		}

		// --- THE PSEUDO-CURE 4.78's FLOOR COULD NOT CLOSE ---
		{
			const int sliver = landed_status_magnitude(poison_magnitude, graze_paid(poison_magnitude, sliver_share));
			active_status live = carried(cloud_kill_magnitude, long_seconds, quick_tick, first_application);
			const bool changed = reapply_active_status(live, strongest_row, sliver, now + long_seconds, quick_tick,
			                                           second_application, now);
			check(sliver == game::status_tick_roll_min && !changed && live.magnitude == cloud_kill_magnitude &&
			          same_source(live.source, first_application),
			      "strongest reapply: A GRAZING RE-CAST NO LONGER WEAKENS A LIVE POISON - the sliver lands at the floor "
			      "of 1 and the 18 keeps ticking as an 18, where overwrite left a poison of 1");
		}

		// --- THE LONGER EXPIRY KNOWS THE INDEFINITE SENTINEL ---
		{
			active_status forever = fresh_active_status(poison_status_id, poison_magnitude, status_indefinite_expiry,
			                                            quick_tick, first_application, now);
			const bool raised = reapply_active_status(forever, strongest_row, cloud_kill_magnitude, now + long_seconds,
			                                          quick_tick, second_application, now);
			active_status timed = carried(cloud_kill_magnitude, short_seconds, quick_tick, first_application);
			const bool lifted = reapply_active_status(timed, strongest_row, poison_magnitude, status_indefinite_expiry,
			                                          quick_tick, second_application, now);
			check(raised && forever.magnitude == cloud_kill_magnitude && forever.expires_at == status_indefinite_expiry &&
			          lifted && timed.expires_at == status_indefinite_expiry && timed.magnitude == cloud_kill_magnitude,
			      "strongest reapply: THE LONGER EXPIRY KNOWS THE INDEFINITE SENTINEL - a timed stronger arrival puts no "
			      "clock on an indefinite status, and an indefinite weaker one lifts the clock off a timed one, where a "
			      "bare max would do both backwards");
		}

		// --- STACKS ARE LEFT ALONE ---
		{
			active_status live = carried(poison_magnitude, short_seconds, quick_tick, first_application);
			live.stacks = weathered_stacks;
			const bool stronger = reapply_active_status(live, strongest_row, cloud_kill_magnitude, now + long_seconds,
			                                            quick_tick, second_application, now);
			const bool weaker = reapply_active_status(live, strongest_row, poison_magnitude, now + short_seconds,
			                                          quick_tick, first_application, now);
			check(stronger && !weaker && live.stacks == weathered_stacks,
			      "strongest reapply: STACKS ARE UNTOUCHED - neither a stronger nor a weaker arrival adds one or resets "
			      "them");
		}

		// --- overwrite IS EXACTLY WHAT IT WAS ---
		{
			active_status routed = carried(cloud_kill_magnitude, long_seconds, slow_tick, first_application);
			routed.stacks = weathered_stacks;
			routed.next_tick_at = now + tick_nearly_due_seconds;
			active_status stepped = routed;
			const bool changed = reapply_active_status(routed, overwrite_row, poison_magnitude, now + short_seconds,
			                                           quick_tick, second_application, now);
			overwrite_active_status(stepped, poison_magnitude, now + short_seconds, quick_tick, second_application, now);
			check(changed && routed.magnitude == poison_magnitude && routed.expires_at == now + short_seconds &&
			          routed.tick_interval == quick_tick && routed.next_tick_at == now + quick_tick &&
			          same_source(routed.source, second_application) && routed.stacks == weathered_stacks,
			      "overwrite reapply: UNCHANGED - a weaker, shorter arrival still replaces magnitude, expiry, cadence "
			      "and source outright and restarts the tick clock at its own interval, keeping the stacks");
			check(routed.magnitude == stepped.magnitude && routed.expires_at == stepped.expires_at &&
			          routed.tick_interval == stepped.tick_interval && routed.next_tick_at == stepped.next_tick_at &&
			          same_source(routed.source, stepped.source) && routed.stacks == stepped.stacks,
			      "overwrite reapply: code 2 still routes to overwrite_active_status - the dispatch and the step leave "
			      "the same instance");
		}

		// --- NO UNNAMED CODE RUNS AS ANY POLICY (hard rule 9) ---
		//
		// Each of the two calls logs an error naming 'self_test_unnamed_policy'. That is expected, and why the row is named
		// so.
		{
			status_effect_definition unnamed = poison_row(wraps_onto_strongest_code, "self_test_unnamed_policy");
			active_status live = carried(poison_magnitude, short_seconds, quick_tick, first_application);
			const active_status before = live;
			const bool wrapped = reapply_active_status(live, unnamed, cloud_kill_magnitude, now + long_seconds, quick_tick,
			                                           second_application, now);
			unnamed.reapply_policy = unnamed_policy_code;
			const bool past_the_end = reapply_active_status(live, unnamed, cloud_kill_magnitude, now + long_seconds,
			                                                quick_tick, second_application, now);
			check(!wrapped && !past_the_end && live.magnitude == before.magnitude && live.expires_at == before.expires_at &&
			          same_source(live.source, first_application),
			      "strongest reapply: A CODE THE ENUM DOES NOT NAME ACTS AS NO POLICY - 260, which a u8 cast wraps onto "
			      "strongest, and 5 both leave the live poison untouched and are logged, rather than running as a policy");
		}

		return check.ok();
	}

	bool world_runtime::self_test_death_sheds_statuses()
	{
		hb::shared::util::self_test_checks check;

		// --- DEATH CLEARS EVERY STATUS, EXCEPT ONE FLAGGED TO PERSIST (user, 2026-09-10; spells.md 4.79) ---
		//
		// "Yes statuses should all clear on death", and the same day: "Except for statuses that may, in the future,
		// persist through death." The exception is status_effects.persists_through_death (world.db 0116) and no row
		// sets it today, so the two flagged rows below are synthetic - the first use the column was landed ahead of.
		//
		// WHAT IS DRIVEN IS WHAT THE KILLS CALL: kill_player and kill_creature shed through shed_statuses_at_death with
		// the catalog handed in as a lookup, and this hands the same function a lookup over the rows below. WHAT IS NOT
		// DRIVEN was verified by reading, and is said here so nobody takes these checks for more than they are: the two
		// kill functions are the only code that marks anything dead; every path named below reaches one of them through
		// apply_health_delta; neither revive touches the status list; and both resolvers refuse a status to a corpse.
		constexpr std::uint32_t player_id = 4601;
		constexpr std::uint32_t creature_id = 536876700;
		constexpr std::uint32_t caster_id = 4602;
		constexpr int defense_shield_status_id = 2;  // world.db status_effects: defense_shield, a ward
		constexpr int poison_status_id = 6;          // world.db status_effects: poison, periodic
		constexpr int lasting_mark_status_id = 9101; // no world.db row: a PERIODIC status flagged to persist
		constexpr int lasting_ward_status_id = 9102; // no world.db row: a ward flagged to persist
		constexpr int vanished_status_id = 9103;     // no row at all: a status whose catalog row went away
		constexpr int poison_magnitude = 12;
		constexpr int lasting_mark_magnitude = 5;
		constexpr int tick_ms = 1000;
		constexpr double now = 900.0;
		constexpr double poison_seconds = 8.0;
		constexpr double shield_seconds = 60.0;
		constexpr double lasting_seconds = 300.0;
		constexpr int revived_hp = 40;
		constexpr std::size_t flagged_in_the_list = 2;
		constexpr std::size_t one_survivor = 1;
		const status_source from_caster{caster_id, 0, 0, 0};

		status_effect_definition shield;
		shield.id = defense_shield_status_id;
		shield.internal_name = "defense_shield";
		shield.positive = true;
		status_effect_definition poison;
		poison.id = poison_status_id;
		poison.internal_name = "poison";
		poison.default_tick_ms = tick_ms;
		status_effect_definition lasting_mark;
		lasting_mark.id = lasting_mark_status_id;
		lasting_mark.internal_name = "lasting_mark";
		lasting_mark.default_tick_ms = tick_ms;
		lasting_mark.persists_through_death = true;
		status_effect_definition lasting_ward;
		lasting_ward.id = lasting_ward_status_id;
		lasting_ward.internal_name = "lasting_ward";
		lasting_ward.positive = true;
		lasting_ward.persists_through_death = true;
		const std::array catalog{&shield, &poison, &lasting_mark, &lasting_ward};
		const std::function<const status_effect_definition*(int)> status_of =
			[&catalog](int status_effect_id) -> const status_effect_definition*
		{
			for (const status_effect_definition* row : catalog)
			{
				if (row->id == status_effect_id)
				{
					return row;
				}
			}
			return nullptr; // the catalog holds no such row - the vanished status's case
		};

		// the list a victim carries at its death: two that die with it, one whose catalog row went away, and the two
		// flagged survivors - interleaved, so the shed has to keep the survivors in order rather than find them in front
		const auto afflict = [&](std::vector<active_status>& statuses)
		{
			statuses.clear();
			statuses.push_back(fresh_active_status(poison_status_id, poison_magnitude, now + poison_seconds,
			                                       status_tick_seconds_of(tick_ms), from_caster, now));
			statuses.push_back(fresh_active_status(lasting_mark_status_id, lasting_mark_magnitude,
			                                       now + lasting_seconds, status_tick_seconds_of(tick_ms), from_caster,
			                                       now));
			statuses.push_back(fresh_active_status(defense_shield_status_id, 0, now + shield_seconds,
			                                       status_tick_seconds_of(0), from_caster, now));
			statuses.push_back(fresh_active_status(vanished_status_id, 0, now + shield_seconds,
			                                       status_tick_seconds_of(0), from_caster, now));
			statuses.push_back(fresh_active_status(lasting_ward_status_id, 0, status_indefinite_expiry,
			                                       status_tick_seconds_of(0), from_caster, now));
		};
		const auto holds_only_the_flagged = [&](const std::vector<active_status>& statuses)
		{
			return statuses.size() == flagged_in_the_list && statuses[0].status_effect_id == lasting_mark_status_id &&
			       statuses[1].status_effect_id == lasting_ward_status_id;
		};

		// --- THE RULE ---
		check(!status_survives_death(&poison) && !status_survives_death(&shield),
		      "death: a status whose row leaves persists_through_death at 0 does not survive - every row seeded today");
		check(status_survives_death(&lasting_mark) && status_survives_death(&lasting_ward),
		      "death: A STATUS FLAGGED persists_through_death SURVIVES, periodic or not");
		check(!status_survives_death(status_of(vanished_status_id)),
		      "death: a status whose catalog row went away does not survive - death clears whatever it cannot prove "
		      "exempt");

		// --- EVERY DEATH PATH, BY NAME ---
		//
		// Each hands its blow to apply_health_delta, which runs kill_player or kill_creature on the kill, and the kill
		// sheds the victim's own list through the function driven here. A player's list and a creature's are different
		// vectors on different types, so each path is driven on the kind of victim it kills. The debug kill has no
		// creature half: only a player can ask to die.
		struct death_path
		{
			bool creature = false;
			std::string_view what = "";
		};
		const std::array paths{
			death_path{false, "death: MELEE on a player (handle_attack, creature_attack -> apply_health_delta -> "
			                  "kill_player) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{true, "death: MELEE on a creature (handle_attack, creature_attack_creature -> "
			                 "apply_health_delta -> kill_creature) sheds the unflagged statuses and keeps both flagged "
			                 "ones in order"},
			death_path{false, "death: a SPELL BEAT on a player (apply_spell_beat -> apply_health_delta -> kill_player) "
			                  "sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{true, "death: a SPELL BEAT on a creature (apply_spell_beat -> apply_health_delta -> "
			                 "kill_creature) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{false, "death: a FIELD TICK on a player (apply_field_cell_tick -> apply_health_delta -> "
			                  "kill_player) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{true, "death: a FIELD TICK on a creature (apply_field_cell_tick -> apply_health_delta -> "
			                 "kill_creature) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{false, "death: a STATUS TICK on a player (tick_status_effects -> apply_health_delta -> "
			                  "kill_player) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{true, "death: a STATUS TICK on a creature (tick_status_effects -> apply_health_delta -> "
			                 "kill_creature) sheds the unflagged statuses and keeps both flagged ones in order"},
			death_path{false, "death: the DEBUG KILL (handle_debug_kill -> apply_health_delta -> kill_player) sheds the "
			                  "unflagged statuses and keeps both flagged ones in order"},
		};
		for (const death_path& path : paths)
		{
			client_session victim_player{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
			npc victim_creature;
			std::vector<active_status>& statuses = path.creature ? victim_creature.statuses : victim_player.statuses;
			afflict(statuses);
			const bool changed = shed_statuses_at_death(statuses, status_of);
			check(changed && holds_only_the_flagged(statuses), path.what);
		}

		// --- THE BROADCAST AFTER A DEATH CARRIES EXACTLY THE SURVIVING SET ---
		//
		// The kills announce through broadcast_status_effects, which serializes build_status_effects over the list the
		// shed left - so that is the message built and parsed back here.
		client_session fallen{hb::shared::net::connection(hb::shared::net::tcp_socket{})};
		fallen.entity.set_id(player_id);
		afflict(fallen.statuses);
		const bool fallen_changed = shed_statuses_at_death(fallen.statuses, status_of);
		const std::optional<hb::shared::net::entity_status_effects> announced =
			hb::shared::net::entity_status_effects::deserialize(
				build_status_effects(player_id, fallen.statuses, now).serialize());
		check(fallen_changed && holds_only_the_flagged(fallen.statuses) && announced.has_value() &&
		          announced->object_id == player_id && announced->statuses.size() == flagged_in_the_list &&
		          announced->statuses[0].status_effect_id == lasting_mark_status_id &&
		          announced->statuses[0].magnitude == lasting_mark_magnitude &&
		          announced->statuses[0].tick_ms == static_cast<std::uint32_t>(tick_ms) &&
		          announced->statuses[1].status_effect_id == lasting_ward_status_id &&
		          announced->statuses[1].remaining_ms == 0u,
		      "death: THE BROADCAST AFTER A DEATH CARRIES EXACTLY THE SURVIVING SET - parsed back, the two flagged "
		      "statuses and nothing else, the periodic one still stating its magnitude and tick and the indefinite one "
		      "no clock");

		std::vector<active_status> ordinary;
		ordinary.push_back(fresh_active_status(poison_status_id, poison_magnitude, now + poison_seconds,
		                                       status_tick_seconds_of(tick_ms), from_caster, now));
		ordinary.push_back(fresh_active_status(defense_shield_status_id, 0, now + shield_seconds,
		                                       status_tick_seconds_of(0), from_caster, now));
		const bool ordinary_changed = shed_statuses_at_death(ordinary, status_of);
		const std::optional<hb::shared::net::entity_status_effects> announced_empty =
			hb::shared::net::entity_status_effects::deserialize(
				build_status_effects(creature_id, ordinary, now).serialize());
		check(ordinary_changed && ordinary.empty() && announced_empty.has_value() && announced_empty->statuses.empty(),
		      "death: with nothing flagged - every row seeded today - a death empties the set and announces the empty "
		      "list, which is what a client drops every body visual on");

		std::vector<active_status> bare;
		std::vector<active_status> only_flagged;
		only_flagged.push_back(fresh_active_status(lasting_ward_status_id, 0, status_indefinite_expiry,
		                                           status_tick_seconds_of(0), from_caster, now));
		check(!shed_statuses_at_death(bare, status_of) && !shed_statuses_at_death(only_flagged, status_of) &&
		          only_flagged.size() == one_survivor,
		      "death: a death that sheds nothing reports no change - a bare body and one holding only survivors announce "
		      "nothing their observers do not already hold");

		// --- A CORPSE TAKES NO TICK FROM A SURVIVOR, AND ITS CLOCK RUNS ON ---
		fallen.dead = true;
		fallen.current_hp = 0;
		npc carcass;
		carcass.dead = true;
		check(!player_takes_status_ticks(fallen) && !creature_takes_status_ticks(carcass),
		      "death: A CORPSE TAKES NO TICK from a status that survived its death, player or creature - a tick paid at 0 "
		      "hp would read as a second kill");
		bool clock_runs = false;
		if (!fallen.statuses.empty())
		{
			active_status& mark = fallen.statuses.front();
			const double due_at = mark.next_tick_at;
			clock_runs = status_tick_comes_due(mark, due_at) && mark.next_tick_at > due_at;
		}
		check(clock_runs,
		      "death: the survivor's tick still comes due on the corpse and its clock moves on - the sweep refuses the "
		      "payment, not the schedule");

		// --- A REVIVE STARTS FROM THAT SET ---
		//
		// revive_player (the Revive button: full hp at the home spawn) and revive_player_in_place (a resurrection, where
		// the body fell) both clear the dead flag and set the pool, and neither touches the list. Neither can run without
		// a world, so the body is stood up here the way they stand it up, and the list is what is asserted.
		fallen.dead = false;
		fallen.current_hp = revived_hp;
		check(holds_only_the_flagged(fallen.statuses) && player_takes_status_ticks(fallen),
		      "death: A REVIVE STARTS FROM THAT SET - the body stands up holding exactly the survivors, and their ticks "
		      "resume (the two revives touch no status: read, not driven)");

		return check.ok();
	}

	bool world_runtime::self_test_character_presence()
	{
		hb::shared::util::self_test_checks check;

		namespace net = hb::shared::net;
		using net::character_presence;

		// the field widths the contract names, so each expected size reads as the sum of its fields
		constexpr std::size_t message_id_bytes = 2;
		constexpr std::size_t u8_bytes = 1;
		constexpr std::size_t u32_bytes = 4;
		constexpr std::size_t u64_bytes = 8;
		constexpr std::size_t request_bytes = message_id_bytes + u32_bytes + u64_bytes + u64_bytes; // 22
		constexpr std::size_t response_bytes = message_id_bytes + u32_bytes + u8_bytes;             // 7

		// values wide enough that a field read at the wrong width, or in the wrong order, cannot round-trip
		constexpr std::uint32_t query_id = 0xA1B2'C3D4;
		constexpr std::uint64_t account_id = 0x0102'0304'0506'0708;
		constexpr std::uint64_t character_id = 0x1112'1314'1516'1718;

		const net::character_presence_request request{
			.query_id = query_id, .account_id = account_id, .character_id = character_id};
		net::message request_message = request.serialize();
		check(request_message.payload.size() == request_bytes,
		      "presence wire: character_presence_request is 22 bytes (id + u32 query_id + u64 account + u64 character)");
		const std::optional<net::character_presence_request> request_back =
			net::character_presence_request::deserialize(request_message);
		check(request_back.has_value() && request_back->query_id == query_id && request_back->account_id == account_id &&
		          request_back->character_id == character_id,
		      "presence wire: character_presence_request round-trips every field in order");
		request_message.payload.pop_back();
		check(!net::character_presence_request::deserialize(request_message).has_value(),
		      "presence wire: a truncated request is refused, never read as a partial character id");

		for (const character_presence presence :
		     {character_presence::absent, character_presence::in_world, character_presence::entering})
		{
			const net::character_presence_response response{.query_id = query_id, .presence = presence};
			net::message response_message = response.serialize();
			const std::optional<net::character_presence_response> response_back =
				net::character_presence_response::deserialize(response_message);
			check(response_message.payload.size() == response_bytes && response_back.has_value() &&
			          response_back->query_id == query_id && response_back->presence == presence,
			      "presence wire: character_presence_response is 7 bytes and round-trips query id and presence");
			response_message.payload.pop_back();
			check(!net::character_presence_response::deserialize(response_message).has_value(),
			      "presence wire: a truncated response is refused - the login server then refuses the delete");
		}
		check(net::character_presence_response{}.presence == character_presence::in_world,
		      "presence wire: a default response says in_world - the value that refuses a delete");

		// THE IDS AND THE BLOCK. A preload is not a game message and neither are these; a client that sends one is
		// refused by is_interserver_message before any handler sees it, so the block's edges are what is pinned.
		constexpr std::uint16_t first_game_id_after_block = 0x0200;
		check(static_cast<int>(net::message_id::character_presence_request) == 0x0103 &&
		          static_cast<int>(net::message_id::character_presence_response) == 0x0104,
		      "presence wire: ids 0x0103 / 0x0104 hold their frozen values");
		check(net::is_interserver_message(net::message_id::preload_request) &&
		          net::is_interserver_message(net::message_id::preload_cancel) &&
		          net::is_interserver_message(net::message_id::character_presence_request) &&
		          net::is_interserver_message(net::message_id::character_presence_response),
		      "presence wire: every login <-> world message is inside the inter-server block");
		check(!net::is_interserver_message(net::message_id::spell_learn_request) &&
		          !net::is_interserver_message(net::message_id::delete_character_request) &&
		          !net::is_interserver_message(static_cast<net::message_id>(net::interserver_message_id_first - 1)) &&
		          !net::is_interserver_message(static_cast<net::message_id>(first_game_id_after_block)),
		      "presence wire: the block's edges are exclusive - 0x00FF and 0x0200 are not inter-server, and no client "
		      "message is");

		// THE VERDICT. Four rows, and the one that matters is the first: a session and a reservation can both hold
		// for the instant between a claim and the erase of its pending entry, and "in the world" must win.
		check(presence_verdict(true, true) == character_presence::in_world,
		      "presence verdict: an entered session wins over a reservation");
		check(presence_verdict(true, false) == character_presence::in_world, "presence verdict: entered -> in_world");
		check(presence_verdict(false, true) == character_presence::entering, "presence verdict: reserved -> entering");
		check(presence_verdict(false, false) == character_presence::absent,
		      "presence verdict: neither -> absent, the only answer that lets a delete through");

		// the reservation table's half of the question, on the real pending_entries
		constexpr std::int64_t reserved_character = 41;
		constexpr std::int64_t other_character = 42;
		pending_entries pending;
		pending_entry entry;
		entry.ticket = "presence";
		entry.account_id = 1;
		entry.character_id = reserved_character;
		entry.deadline_seconds = 100.0;
		pending.reserve(entry);
		check(pending.has_character(reserved_character) && !pending.has_character(other_character),
		      "presence verdict: pending_entries answers by character id, and only for the reserved one");
		pending.cancel("presence");
		check(!pending.has_character(reserved_character), "presence verdict: a cancelled reservation no longer counts");

		return check.ok();
	}

	bool world_runtime::self_test_ground_item_windows()
	{
		hb::shared::util::self_test_checks check;

		namespace unix_time = hb::shared::util;
		using std::chrono::milliseconds;
		using std::chrono::seconds;

		constexpr std::int64_t drop_second = 1'700'000'000;           // an arbitrary whole second, UTC
		constexpr milliseconds lifetime{300'000};                     // worldserver.json's 5 minutes
		constexpr milliseconds owner_protect{15'000};                 // and its 15 seconds
		constexpr milliseconds mid_second{250};                       // a drop that lands part-way through a second
		constexpr std::int64_t lifetime_seconds = 300;
		constexpr std::int64_t owner_protect_seconds = 15;
		constexpr std::int64_t stale_future_seconds = 86'400;         // a deadline a day out: config shrank / clock moved
		constexpr std::int64_t honest_remaining_seconds = 5;          // a deadline comfortably inside its window
		constexpr std::uint64_t wire_millis_per_second = 1000;
		constexpr seconds ceil_step{1}; // the most a ceil to whole seconds can ever add

		const unix_time::unix_seconds second{seconds{drop_second}};
		const unix_time::unix_millis exact = second;
		const unix_time::unix_millis inside = exact + mid_second;

		// EXACTLY ON A SECOND: nothing moves. A ceil that pushed an exact deadline a second late would be harmless,
		// but it would also say the rounding was not understood, so the identity is pinned.
		const ground_item_windows on_second = ground_windows_for(exact, lifetime, owner_protect, true);
		check(on_second.dropped_at == second && on_second.despawn_at == second + seconds{lifetime_seconds} &&
		          on_second.owner_protect_until == second + seconds{owner_protect_seconds},
		      "ground windows: a drop exactly on a second stores that second and deadlines exactly one window later");

		// PART-WAY THROUGH A SECOND: dropped_at floors, both deadlines ceil - so neither window is shorter than
		// configured when measured from the real drop instant.
		const ground_item_windows mid = ground_windows_for(inside, lifetime, owner_protect, true);
		check(mid.dropped_at == second, "ground windows: dropped_at FLOORS - a row never claims a second not yet begun");
		check(mid.despawn_at == second + seconds{lifetime_seconds} + ceil_step && mid.despawn_at >= inside + lifetime,
		      "ground windows: despawn_at CEILS - the item never despawns before its configured lifetime");
		check(mid.owner_protect_until.has_value() &&
		          *mid.owner_protect_until == second + seconds{owner_protect_seconds} + ceil_step &&
		          *mid.owner_protect_until >= inside + owner_protect,
		      "ground windows: owner_protect_until CEILS - the owner never loses the claim early");
		check(mid.owner_protect_until.has_value() && *mid.owner_protect_until - (inside + owner_protect) < ceil_step,
		      "ground windows: the ceil costs under one second, never a whole extra second");

		// AN UNOWNED ITEM HAS NO PROTECT DEADLINE AT ALL - the row's rule (NULL exactly when there is no owner)
		const ground_item_windows unowned = ground_windows_for(inside, lifetime, owner_protect, false);
		check(!unowned.owner_protect_until.has_value() && unowned.despawn_at == mid.despawn_at,
		      "ground windows: a free-for-all item stores no protect deadline, and despawns on the same clock");

		// THE LOAD-TIME CLAMP
		ground_item far;
		far.owner_character_id = 7;
		far.despawn_at = second + seconds{stale_future_seconds};
		far.owner_protect_until = second + seconds{stale_future_seconds};
		check(clamp_ground_windows(far, exact, lifetime, owner_protect) &&
		          far.despawn_at == second + seconds{lifetime_seconds} &&
		          far.owner_protect_until == second + seconds{owner_protect_seconds},
		      "ground windows: the load clamp pulls a far deadline back to now plus the configured window");

		ground_item honest;
		honest.owner_character_id = 7;
		honest.despawn_at = second + seconds{honest_remaining_seconds};
		honest.owner_protect_until = second + seconds{honest_remaining_seconds};
		check(!clamp_ground_windows(honest, exact, lifetime, owner_protect) &&
		          honest.despawn_at == second + seconds{honest_remaining_seconds} &&
		          honest.owner_protect_until == second + seconds{honest_remaining_seconds},
		      "ground windows: the load clamp leaves a deadline inside its window exactly as stored");

		ground_item expired;
		expired.despawn_at = second - seconds{honest_remaining_seconds};
		check(!clamp_ground_windows(expired, exact, lifetime, owner_protect) && !expired.owner_protect_until.has_value(),
		      "ground windows: the clamp never EXTENDS a deadline (an already-past despawn stays past) and never invents "
		      "a protect deadline for an unowned item");

		// THE WIRE EDGE
		check(unix_time::to_wire_millis(second) == static_cast<std::uint64_t>(drop_second) * wire_millis_per_second &&
		          unix_time::to_wire_millis(unix_time::unix_seconds_from_db(-1)) == 0u &&
		          unix_time::to_db(unix_time::unix_seconds_from_db(drop_second)) == drop_second,
		      "ground windows: seconds reach the wire as epoch ms, a pre-epoch value clamps to 0, and the column "
		      "round-trips");

		return check.ok();
	}
#endif

	} // namespace hb::server
